#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <string.h>
#include <mach/mach.h>
#include <mach-o/dyld_images.h>
#include <dlfcn.h>

static struct dyld_image_info *g_imgs = NULL;
static uint32_t g_nimgs = 0;
static task_t g_task = MACH_PORT_NULL;

static void load_images(task_t task) {
	struct task_dyld_info dyld_info;
	mach_msg_type_number_t count = TASK_DYLD_INFO_COUNT;
	if (task_info(task, TASK_DYLD_INFO, (task_info_t)&dyld_info, &count) != KERN_SUCCESS) return;
	struct dyld_all_image_infos infos;
	vm_size_t outsz = sizeof(infos);
	if (vm_read_overwrite(task, dyld_info.all_image_info_addr, sizeof(infos),
	    (vm_address_t)&infos, &outsz) != KERN_SUCCESS) return;
	g_nimgs = infos.infoArrayCount > 1024 ? 1024 : infos.infoArrayCount;
	g_imgs = calloc(g_nimgs, sizeof(*g_imgs));
	outsz = g_nimgs * sizeof(*g_imgs);
	if (vm_read_overwrite(task, (vm_address_t)infos.infoArray, outsz,
	    (vm_address_t)g_imgs, &outsz) != KERN_SUCCESS) {
		free(g_imgs); g_imgs = NULL; g_nimgs = 0;
	}
	printf("images=%u sharedCacheBase=0x%llx slide=0x%llx\n", g_nimgs,
	    (unsigned long long)infos.sharedCacheBaseAddress,
	    (unsigned long long)infos.sharedCacheSlide);
}

static void fmt_addr(uint64_t addr, char *buf, size_t bufsz) {
	addr &= 0x0000ffffffffffffULL;
	Dl_info dli = {0};
	if (dladdr((void *)(uintptr_t)addr, &dli) && dli.dli_fname) {
		const char *base = strrchr(dli.dli_fname, '/');
		base = base ? base + 1 : dli.dli_fname;
		snprintf(buf, bufsz, "0x%llx %s`%s+0x%llx", (unsigned long long)addr, base,
		    dli.dli_sname ? dli.dli_sname : "?",
		    dli.dli_saddr ? (unsigned long long)(addr - (uint64_t)dli.dli_saddr) : (unsigned long long)(addr - (uint64_t)dli.dli_fbase));
		return;
	}
	uint64_t best_base = 0;
	char name[256] = {0};
	for (uint32_t i = 0; i < g_nimgs; i++) {
		uint64_t b = (uint64_t)g_imgs[i].imageLoadAddress;
		if (b <= addr && b > best_base && (addr - b) < 0x10000000ULL) {
			best_base = b;
			vm_size_t nsz = sizeof(name) - 1;
			memset(name, 0, sizeof(name));
			vm_read_overwrite(g_task, (vm_address_t)g_imgs[i].imageFilePath, nsz, (vm_address_t)name, &nsz);
		}
	}
	if (best_base) {
		const char *base = strrchr(name, '/');
		base = base ? base + 1 : name;
		snprintf(buf, bufsz, "0x%llx %s+0x%llx", (unsigned long long)addr, base, (unsigned long long)(addr - best_base));
	} else {
		snprintf(buf, bufsz, "0x%llx (unknown)", (unsigned long long)addr);
	}
}

int main(int argc, char **argv) {
	if (argc < 2) return 1;
	int pid = atoi(argv[1]);
	int samples = (argc >= 3) ? atoi(argv[2]) : 5;
	if (task_for_pid(mach_task_self(), pid, &g_task) != KERN_SUCCESS) {
		fprintf(stderr, "task_for_pid failed\n"); return 1;
	}
	load_images(g_task);
	for (int s = 0; s < samples; s++) {
		thread_act_array_t threads = NULL;
		mach_msg_type_number_t tcount = 0;
		if (task_threads(g_task, &threads, &tcount) != KERN_SUCCESS) break;
		for (mach_msg_type_number_t i = 0; i < tcount; i++) {
			thread_basic_info_data_t bi;
			mach_msg_type_number_t bic = THREAD_BASIC_INFO_COUNT;
			if (thread_info(threads[i], THREAD_BASIC_INFO, (thread_info_t)&bi, &bic) != KERN_SUCCESS) continue;
			if (bi.cpu_usage < 50 && bi.run_state != TH_STATE_RUNNING) {
				mach_port_deallocate(mach_task_self(), threads[i]);
				continue;
			}
			thread_suspend(threads[i]);
			arm_thread_state64_t st;
			mach_msg_type_number_t stc = ARM_THREAD_STATE64_COUNT;
			if (thread_get_state(threads[i], ARM_THREAD_STATE64, (thread_state_t)&st, &stc) == KERN_SUCCESS) {
				uint64_t pc = __darwin_arm_thread_state64_get_pc(st);
				uint64_t lr = __darwin_arm_thread_state64_get_lr(st);
				uint64_t fp = __darwin_arm_thread_state64_get_fp(st);
				char b1[256], b2[256];
				fmt_addr(pc, b1, sizeof(b1));
				fmt_addr(lr, b2, sizeof(b2));
				printf("[s=%02d t=%02u] cpu=%d user=%d.%03ds sys=%d.%03ds\n  PC: %s\n  LR: %s\n",
				    s, i, bi.cpu_usage,
				    bi.user_time.seconds, bi.user_time.microseconds / 1000,
				    bi.system_time.seconds, bi.system_time.microseconds / 1000,
				    b1, b2);
				uint64_t cur_fp = fp;
				for (int f = 0; f < 24 && cur_fp > 0x100000000ULL && (cur_fp & 7) == 0; f++) {
					uint64_t pair[2] = {0, 0};
					vm_size_t sz = sizeof(pair);
					if (vm_read_overwrite(g_task, cur_fp, sz, (vm_address_t)pair, &sz) != KERN_SUCCESS) break;
					char bf[256];
					fmt_addr(pair[1], bf, sizeof(bf));
					printf("  #%02d %s\n", f, bf);
					if (pair[0] <= cur_fp || (pair[0] - cur_fp) > 0x100000) break;
					cur_fp = pair[0];
				}
			}
			thread_resume(threads[i]);
			mach_port_deallocate(mach_task_self(), threads[i]);
		}
		vm_deallocate(mach_task_self(), (vm_address_t)threads, tcount * sizeof(thread_act_t));
		usleep(80000);
	}
	return 0;
}
