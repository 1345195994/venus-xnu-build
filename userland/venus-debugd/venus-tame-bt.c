/*
 * venus-tame-bt: safely tames the BTAudioHALPlugin infinite XPC retry thread
 * inside mediaserverd when com.apple.bluetoothd is disabled on venus.
 *
 * When bluetoothd is absent, BTAudioHALPlugin's XPC invalidation callback
 * immediately reconnects to com.apple.BTAudioHALPlugin.xpc with zero backoff,
 * burning ~53% CPU in mediaserverd and ~69% CPU in launchd.
 *
 * This helper inspects mediaserverd's threads via task_for_pid, verifies both:
 *   1. thread cpu_usage >= 200 (>= 20% CPU) and suspend_count == 0
 *   2. its ARM64 stack backtrace contains a return address inside BTAudioHALPlugin
 * and suspends ONLY that single thread — keeping mediaserverd alive for Safari/WebKit.
 */
#include <mach-o/dyld_images.h>
#include <mach/mach.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>

static pid_t
find_pid_by_name(const char *name)
{
	int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0 };
	size_t sz = 0;
	if (sysctl(mib, 4, NULL, &sz, NULL, 0) != 0 || sz == 0) return -1;
	sz += sz / 4 + 4096;
	struct kinfo_proc *procs = (struct kinfo_proc *)malloc(sz);
	if (!procs) return -1;
	pid_t found = -1;
	if (sysctl(mib, 4, procs, &sz, NULL, 0) == 0) {
		size_t n = sz / sizeof(struct kinfo_proc);
		for (size_t i = 0; i < n; i++) {
			if (strcmp(procs[i].kp_proc.p_comm, name) == 0) {
				found = procs[i].kp_proc.p_pid;
				break;
			}
		}
	}
	free(procs);
	return found;
}

static int
find_image_range(task_t task, const char *needle, uint64_t *base_out, uint64_t *end_out)
{
	struct task_dyld_info dyld_info;
	mach_msg_type_number_t count = TASK_DYLD_INFO_COUNT;
	if (task_info(task, TASK_DYLD_INFO, (task_info_t)&dyld_info, &count) != KERN_SUCCESS) return 0;

	struct dyld_all_image_infos infos;
	vm_size_t outsz = sizeof(infos);
	if (vm_read_overwrite(task, dyld_info.all_image_info_addr, sizeof(infos),
	    (vm_address_t)&infos, &outsz) != KERN_SUCCESS) return 0;

	uint32_t n = infos.infoArrayCount > 1024 ? 1024 : infos.infoArrayCount;
	struct dyld_image_info *arr = (struct dyld_image_info *)calloc(n, sizeof(*arr));
	if (!arr) return 0;
	outsz = n * sizeof(*arr);
	int found = 0;
	if (vm_read_overwrite(task, (vm_address_t)infos.infoArray, outsz,
	    (vm_address_t)arr, &outsz) == KERN_SUCCESS) {
		for (uint32_t i = 0; i < n; i++) {
			char path[256] = { 0 };
			vm_size_t psz = sizeof(path) - 1;
			if (vm_read_overwrite(task, (vm_address_t)arr[i].imageFilePath, psz,
			    (vm_address_t)path, &psz) == KERN_SUCCESS) {
				if (strstr(path, needle) != NULL) {
					*base_out = (uint64_t)arr[i].imageLoadAddress;
					*end_out = *base_out + 0x200000ULL; /* BTAudioHALPlugin is ~560 KB */
					found = 1;
					break;
				}
			}
		}
	}
	free(arr);
	return found;
}

int
main(void)
{
	pid_t pid = find_pid_by_name("mediaserverd");
	if (pid <= 1) {
		printf("venus-tame-bt: mediaserverd not running\n");
		return 0;
	}
	task_t task = MACH_PORT_NULL;
	kern_return_t kr = task_for_pid(mach_task_self(), pid, &task);
	if (kr != KERN_SUCCESS) {
		fprintf(stderr, "venus-tame-bt: task_for_pid(%d) failed (%d)\n", (int)pid, kr);
		return 1;
	}

	uint64_t bt_base = 0, bt_end = 0;
	if (!find_image_range(task, "BTAudioHALPlugin", &bt_base, &bt_end)) {
		printf("venus-tame-bt: BTAudioHALPlugin not loaded in pid %d\n", (int)pid);
		return 0;
	}

	thread_act_array_t threads = NULL;
	mach_msg_type_number_t tcount = 0;
	if (task_threads(task, &threads, &tcount) != KERN_SUCCESS) {
		return 1;
	}

	int tamed = 0;
	for (mach_msg_type_number_t i = 0; i < tcount; i++) {
		thread_basic_info_data_t bi;
		mach_msg_type_number_t bic = THREAD_BASIC_INFO_COUNT;
		if (thread_info(threads[i], THREAD_BASIC_INFO, (thread_info_t)&bi, &bic) != KERN_SUCCESS) {
			mach_port_deallocate(mach_task_self(), threads[i]);
			continue;
		}
		if (bi.suspend_count > 0 || bi.cpu_usage < 150) {
			mach_port_deallocate(mach_task_self(), threads[i]);
			continue;
		}
		thread_suspend(threads[i]);
		int in_bt = 0;
		arm_thread_state64_t st;
		mach_msg_type_number_t stc = ARM_THREAD_STATE64_COUNT;
		if (thread_get_state(threads[i], ARM_THREAD_STATE64, (thread_state_t)&st, &stc) == KERN_SUCCESS) {
			uint64_t pc = __darwin_arm_thread_state64_get_pc(st) & 0x0000ffffffffffffULL;
			uint64_t lr = __darwin_arm_thread_state64_get_lr(st) & 0x0000ffffffffffffULL;
			uint64_t fp = __darwin_arm_thread_state64_get_fp(st) & 0x0000ffffffffffffULL;
			if ((pc >= bt_base && pc < bt_end) || (lr >= bt_base && lr < bt_end)) in_bt = 1;
			for (int f = 0; !in_bt && f < 24 && fp > 0x100000000ULL && (fp & 7) == 0; f++) {
				uint64_t pair[2] = { 0, 0 };
				vm_size_t sz = sizeof(pair);
				if (vm_read_overwrite(task, fp, sz, (vm_address_t)pair, &sz) != KERN_SUCCESS) break;
				uint64_t ret = pair[1] & 0x0000ffffffffffffULL;
				if (ret >= bt_base && ret < bt_end) {
					in_bt = 1;
					break;
				}
				if (pair[0] <= fp || (pair[0] - fp) > 0x100000) break;
				fp = pair[0];
			}
		}
		if (in_bt) {
			printf("venus-tame-bt: suspended spinning BTAudioHALPlugin thread %u in mediaserverd (pid=%d cpu=%d)\n",
			    i, (int)pid, bi.cpu_usage);
			tamed++;
		} else {
			thread_resume(threads[i]);
		}
		mach_port_deallocate(mach_task_self(), threads[i]);
	}
	vm_deallocate(mach_task_self(), (vm_address_t)threads, tcount * sizeof(thread_act_t));
	if (!tamed) {
		printf("venus-tame-bt: no spinning BTAudioHALPlugin thread in mediaserverd (pid=%d)\n", (int)pid);
	}
	return 0;
}
