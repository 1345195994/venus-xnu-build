/*
 * venus-tap: inject touch tap, swipe, or home-edge gesture into iOS HID over
 * Wi-Fi via IOHIDEventSystemClientDispatchEvent (dlopen IOKit).
 *
 * Dynamically resolves SweetHIDTouch's IORegistryEntryID so senderID matches
 * across reboots. Sets kIOHIDDigitizerEventFromEdgeTip automatically when the
 * initial contact starts within 64 px of a display edge (for Home / switcher).
 *
 * Usage:
 *   venus-tap X Y [duration_ms]
 *   venus-tap --swipe X1 Y1 X2 Y2 [duration_ms]
 *   venus-tap --home
 */
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <mach/mach_time.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef void *IOHIDEventRef;
typedef void *IOHIDEventSystemClientRef;
typedef uint32_t io_service_t;
typedef uint32_t io_registry_entry_t;

typedef IOHIDEventSystemClientRef (*fn_client_create)(CFAllocatorRef);
typedef void (*fn_client_dispatch)(IOHIDEventSystemClientRef, IOHIDEventRef);
typedef IOHIDEventRef (*fn_create_dig)(CFAllocatorRef, uint64_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
    double, double, double, double, double, int, int, uint32_t);
typedef IOHIDEventRef (*fn_create_finger)(CFAllocatorRef, uint64_t, uint32_t, uint32_t, uint32_t,
    double, double, double, double, double, int, int, uint32_t);
typedef void (*fn_append)(IOHIDEventRef, IOHIDEventRef, uint32_t);
typedef void (*fn_set_int)(IOHIDEventRef, uint32_t, CFIndex);
typedef void (*fn_set_float)(IOHIDEventRef, uint32_t, double);
typedef void (*fn_set_sender)(IOHIDEventRef, uint64_t);
typedef CFMutableDictionaryRef (*fn_io_matching)(const char *);
typedef io_service_t (*fn_io_get_service)(uint32_t, CFDictionaryRef);
typedef int (*fn_io_get_reg_id)(io_registry_entry_t, uint64_t *);
typedef int (*fn_io_release)(uint32_t);

#define kIOHIDDigitizerTransducerTypeHand           3
#define kIOHIDDigitizerEventRange                   0x00000001u
#define kIOHIDDigitizerEventTouch                   0x00000002u
#define kIOHIDDigitizerEventPosition                0x00000004u
#define kIOHIDDigitizerEventIdentity                0x00000020u
#define kIOHIDDigitizerEventFromEdgeTip             (1u << 11)
#define kIOHIDEventFieldDigitizerCollection         0x000B000Au
#define kIOHIDEventFieldDigitizerMajorRadius        0x000B0014u
#define kIOHIDEventFieldDigitizerMinorRadius        0x000B0015u
#define kIOHIDEventFieldDigitizerIsDisplayIntegrated 0x000B0019u

#define PANEL_W 1440.0
#define PANEL_H 3200.0
#define EDGE_PX 64.0

static fn_create_dig p_create_dig;
static fn_create_finger p_create_finger;
static fn_append p_append;
static fn_set_int p_set_int;
static fn_set_float p_set_float;
static fn_set_sender p_set_sender;
static fn_client_dispatch p_dispatch;
static uint64_t g_sender_id;

static uint64_t
find_sweet_touch_sender_id(void *iokit)
{
	fn_io_matching p_match = (fn_io_matching)dlsym(iokit, "IOServiceMatching");
	fn_io_get_service p_get = (fn_io_get_service)dlsym(iokit, "IOServiceGetMatchingService");
	fn_io_get_reg_id p_id = (fn_io_get_reg_id)dlsym(iokit, "IORegistryEntryGetRegistryEntryID");
	fn_io_release p_rel = (fn_io_release)dlsym(iokit, "IOObjectRelease");
	if (!p_match || !p_get || !p_id || !p_rel) {
		return 0x10000012cULL;
	}
	io_service_t svc = p_get(0, p_match("SweetHIDTouch"));
	if (!svc) {
		return 0x10000012cULL;
	}
	uint64_t rid = 0;
	if (p_id(svc, &rid) != 0 || rid == 0) {
		rid = 0x10000012cULL;
	}
	p_rel(svc);
	return rid;
}

static void
send_touch(IOHIDEventSystemClientRef client, int down, int was, int from_edge, double nx, double ny)
{
	uint64_t now = mach_absolute_time();
	uint32_t mask = from_edge ? kIOHIDDigitizerEventFromEdgeTip : 0u;
	if (was != down) mask |= kIOHIDDigitizerEventTouch | kIOHIDDigitizerEventRange;
	if (!was && down) mask |= kIOHIDDigitizerEventIdentity;
	if (was && down) mask |= kIOHIDDigitizerEventPosition;

	IOHIDEventRef parent = p_create_dig(kCFAllocatorDefault, now, kIOHIDDigitizerTransducerTypeHand,
	    0, 0, mask, down ? 1 : 0, nx, ny, 0.0, 0.0, 0.0, down ? 1 : 0, down ? 1 : 0, 0);
	IOHIDEventRef child = p_create_finger(kCFAllocatorDefault, now, 0, 2, mask,
	    nx, ny, 0.0, down ? 1.0 : 0.0, 0.0, down ? 1 : 0, down ? 1 : 0, 0);
	if (parent && child) {
		if (p_set_int) {
			p_set_int(parent, kIOHIDEventFieldDigitizerCollection, 1);
			p_set_int(parent, kIOHIDEventFieldDigitizerIsDisplayIntegrated, 1);
			p_set_int(child, kIOHIDEventFieldDigitizerIsDisplayIntegrated, 1);
		}
		if (p_set_float) {
			p_set_float(child, kIOHIDEventFieldDigitizerMajorRadius, 5.0);
			p_set_float(child, kIOHIDEventFieldDigitizerMinorRadius, 5.0);
		}
		if (p_set_sender) {
			p_set_sender(parent, g_sender_id);
			p_set_sender(child, g_sender_id);
		}
		p_append(parent, child, 0);
		p_dispatch(client, parent);
	}
	if (child) CFRelease(child);
	if (parent) CFRelease(parent);
}

static void
do_swipe(IOHIDEventSystemClientRef client, double x1, double y1, double x2, double y2, int dur_ms, int force_edge)
{
	int edge = force_edge || (x1 < EDGE_PX || x1 > PANEL_W - EDGE_PX || y1 < EDGE_PX || y1 > PANEL_H - EDGE_PX);
	int steps = dur_ms / 16;
	if (steps < 4) steps = 4;
	send_touch(client, 1, 0, edge, x1 / PANEL_W, y1 / PANEL_H);
	for (int i = 1; i <= steps; i++) {
		usleep(16000);
		double t = (double)i / (double)steps;
		double cx = x1 + (x2 - x1) * t;
		double cy = y1 + (y2 - y1) * t;
		send_touch(client, 1, 1, edge, cx / PANEL_W, cy / PANEL_H);
	}
	usleep(16000);
	send_touch(client, 0, 1, edge, x2 / PANEL_W, y2 / PANEL_H);
}

int
main(int argc, char **argv)
{
	void *iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW);
	if (!iokit) {
		fprintf(stderr, "dlopen IOKit failed: %s\n", dlerror());
		return 1;
	}
	fn_client_create p_create_client = (fn_client_create)dlsym(iokit, "IOHIDEventSystemClientCreate");
	p_dispatch = (fn_client_dispatch)dlsym(iokit, "IOHIDEventSystemClientDispatchEvent");
	p_create_dig = (fn_create_dig)dlsym(iokit, "IOHIDEventCreateDigitizerEvent");
	p_create_finger = (fn_create_finger)dlsym(iokit, "IOHIDEventCreateDigitizerFingerEvent");
	p_append = (fn_append)dlsym(iokit, "IOHIDEventAppendEvent");
	p_set_int = (fn_set_int)dlsym(iokit, "IOHIDEventSetIntegerValue");
	p_set_float = (fn_set_float)dlsym(iokit, "IOHIDEventSetFloatValue");
	p_set_sender = (fn_set_sender)dlsym(iokit, "IOHIDEventSetSenderID");

	if (!p_create_client || !p_dispatch || !p_create_dig || !p_create_finger || !p_append) {
		fprintf(stderr, "missing IOHID symbols\n");
		return 2;
	}
	g_sender_id = find_sweet_touch_sender_id(iokit);
	IOHIDEventSystemClientRef client = p_create_client(kCFAllocatorDefault);
	if (!client) {
		fprintf(stderr, "IOHIDEventSystemClientCreate returned NULL\n");
		return 3;
	}

	if (argc >= 2 && strcmp(argv[1], "--home") == 0) {
		do_swipe(client, 720.0, 3190.0, 720.0, 1800.0, 200, 1);
		printf("home swipe sent (sender=0x%llx)\n", (unsigned long long)g_sender_id);
	} else if (argc >= 6 && strcmp(argv[1], "--swipe") == 0) {
		double x1 = atof(argv[2]), y1 = atof(argv[3]);
		double x2 = atof(argv[4]), y2 = atof(argv[5]);
		int dur = argc >= 7 ? atoi(argv[6]) : 250;
		do_swipe(client, x1, y1, x2, y2, dur, 0);
		printf("swiped (%.0f,%.0f)->(%.0f,%.0f) (sender=0x%llx)\n", x1, y1, x2, y2, (unsigned long long)g_sender_id);
	} else if (argc >= 3) {
		double x = atof(argv[1]), y = atof(argv[2]);
		int dur = argc >= 4 ? atoi(argv[3]) : 60;
		int edge = (x < EDGE_PX || x > PANEL_W - EDGE_PX || y < EDGE_PX || y > PANEL_H - EDGE_PX);
		send_touch(client, 1, 0, edge, x / PANEL_W, y / PANEL_H);
		usleep((useconds_t)dur * 1000u);
		send_touch(client, 0, 1, edge, x / PANEL_W, y / PANEL_H);
		printf("tapped (%.0f,%.0f) for %d ms (edge=%d sender=0x%llx)\n",
		    x, y, dur, edge, (unsigned long long)g_sender_id);
	} else {
		fprintf(stderr, "usage: venus-tap X Y [ms] | --swipe X1 Y1 X2 Y2 [ms] | --home\n");
		return 1;
	}
	usleep(50000);
	CFRelease(client);
	return 0;
}
