/*
 * Milestone 4: act as iBoot for xnu.
 *
 * mkpayload.py already resolved the kernel's chained fixups and built the
 * ADT, so this only has to: find the payload in the ABL ramdisk, copy the
 * segments to phys_base + (vmaddr - virt_base), place the ADT and
 * boot_args behind the kernel, and jump to the entry point with the MMU
 * and caches off, x0 = boot_args (physical).
 */
#include <stdint.h>
#include "console.h"
#include "fdt.h"
#include "loader.h"
#include "tinf.h"

#define BOOT_LINE_LENGTH	608
#define PAGE_16K		0x4000UL

struct payload_seg {
	uint64_t vmaddr, vmsize, file_off, file_size;
};

struct payload {
	char magic[8];
	uint32_t version, nsegs;
	uint64_t virt_base, entry_va, adt_off, adt_size, kernel_end;
	uint64_t phys_base, mem_size;
	char cmdline[BOOT_LINE_LENGTH];
	struct payload_seg segs[];
};

/* pexpert/pexpert/arm64/boot.h, Revision/Version 2 */
struct boot_video {
	uint64_t v_baseAddr, v_display, v_rowBytes, v_width, v_height, v_depth;
};

struct boot_args {
	uint16_t Revision, Version;
	uint64_t virtBase, physBase, memSize, topOfKernelData;
	struct boot_video Video;
	uint32_t machineType;
	uint64_t deviceTreeP;
	uint32_t deviceTreeLength;
	char CommandLine[BOOT_LINE_LENGTH];
	uint64_t bootFlags, memSizeActual;
};

_Static_assert(__builtin_offsetof(struct payload, segs) == 0x2a8, "payload header layout");
_Static_assert(__builtin_offsetof(struct boot_args, Video) == 40, "boot_args layout");
_Static_assert(__builtin_offsetof(struct boot_args, CommandLine) == 108, "boot_args layout");
_Static_assert(sizeof(struct boot_args) == 736, "boot_args layout");

/* MMU off: everything is Device memory, so copy in aligned 8-byte words. */
static void copy64(uintptr_t dst, uintptr_t src, uint64_t n)
{
	volatile uint64_t *d = (volatile uint64_t *)dst;
	volatile const uint64_t *s = (volatile const uint64_t *)src;
	for (uint64_t i = 0; i < (n + 7) / 8; i++)
		d[i] = s[i];
}

static void zero64(uintptr_t dst, uint64_t n)
{
	volatile uint64_t *d = (volatile uint64_t *)dst;
	for (uint64_t i = 0; i < n / 8; i++)
		d[i] = 0;
}

static int magic_ok(const char *m)
{
	static const char want[] = "SWEETXNU";
	for (int i = 0; i < 8; i++)
		if (m[i] != want[i])
			return 0;
	return 1;
}

static const struct payload *find_payload(uint64_t lo, uint64_t hi)
{
	/* ABL may publish a whole compressed vendor ramdisk, not the payload start. */
	if (hi < lo || hi - lo < sizeof(struct payload))
		return 0;
	uintptr_t p = (lo + 7) & ~7UL;
	uintptr_t end = hi - sizeof(struct payload) + 1;
	for (; p <= end; p += 8) {
		const struct payload *candidate = (const struct payload *)p;
		if (magic_ok(candidate->magic))
			return candidate;
	}
	return 0;
}

/*
 * Android v3 publishes the vendor ramdisk as a gzip stream.  The payload is
 * a member of the decompressed cpio, so scanning the compressed bytes cannot
 * find it reliably.  Keep the inflater deliberately small and put its output
 * immediately below the compressed initrd; Venus's kernel-managed RAM starts
 * at 0xc0000000, while ABL places this initrd below that boundary.
 */
static int inflate_gzip_member(uint64_t src, uint64_t src_end, uint64_t *out_lo,
                               uint64_t *out_hi)
{
	const uint8_t *in = (const uint8_t *)(uintptr_t)src;
	if (src_end <= src || src_end - src < 18 || in[0] != 0x1f ||
	    in[1] != 0x8b || in[2] != 8)
		return 0;
	uint8_t flags = in[3];
	uint64_t pos = 10;
	if (flags & 4) {
		if (pos + 2 > src_end - src)
			return 0;
		uint16_t extra = (uint16_t)in[pos] | ((uint16_t)in[pos + 1] << 8);
		pos += 2 + extra;
	}
	if (flags & 8) {
		while (pos < src_end - src && in[pos++]) {}
	}
	if (flags & 16) {
		while (pos < src_end - src && in[pos++]) {}
	}
	if (flags & 2)
		pos += 2;
	if (pos >= src_end - src)
		return 0;
	/* 64 MiB is above the complete Venus vendor cpio used here. */
	const uint64_t out_size = 0x04000000ULL;
	if (src < out_size + 0x1000 || src_end - src - pos > 0xffffffffULL)
		return 0;
	uint64_t dst = (src - out_size - 0x1000) & ~0xfffULL;
	unsigned int got = (unsigned int)out_size;
	/* tinf stops at the DEFLATE final block, so concatenated gzip members and
	 * ABL's alignment padding may remain after this member. */
	if (tinf_uncompress((uint8_t *)(uintptr_t)dst, &got, in + pos,
	                    (unsigned int)(src_end - src - pos)) != TINF_OK ||
	    got == 0)
		return 0;
	*out_lo = dst;
	*out_hi = dst + (uint64_t)got;
	con_hex2("GZIP", "lo=", dst, "hi=", dst + (uint64_t)got);
	return 1;
}

static const struct payload *find_gzip_payload(uint64_t lo, uint64_t hi,
                                               uint64_t *raw_lo,
                                               uint64_t *raw_hi)
{
	/* v3 ABL concatenates the boot ramdisk and vendor ramdisk on page
	 * boundaries.  The boot image we use has a 0x16c000-byte ramdisk; try
	 * that boundary first, then a small page-aligned window for firmware that
	 * adds a descriptor or padding page. */
	uint64_t window = lo + 0x16c000ULL;
	for (unsigned int ci = 0; ci < 0x400000U; ci++) {
		uint64_t q = ci == 0 ? lo : window + (uint64_t)(ci - 1);
		if (q + 3 >= hi)
			continue;
		const uint8_t *b = (const uint8_t *)(uintptr_t)q;
		if (b[0] != 0x1f || b[1] != 0x8b || b[2] != 8)
			continue;
		con_hex("GZIP", q);
		uint64_t out_lo, out_hi;
		if (!inflate_gzip_member(q, hi, &out_lo, &out_hi))
			continue;
		const struct payload *p = find_payload(out_lo, out_hi);
		if (p) {
			*raw_lo = out_lo;
			*raw_hi = out_hi;
			return p;
		}
	}
	return 0;
}

static uint64_t rd_cel(void)
{
	uint64_t v;
	__asm__ volatile("mrs %0, CurrentEL" : "=r"(v));
	return v;
}

static uint64_t probe_now(void)
{
	uint64_t v;
	__asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
	return v;
}

static void probe_delay_ms(unsigned ms)
{
	uint64_t f;
	__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
	uint64_t end = probe_now() + f / 1000 * ms;
	while (probe_now() < end)
		;
}

/* Survive a stage for a fixed wall time, so the crash point can be timed. */
static void stage_hold(const char *label)
{
	con_str("STEP", label);
	probe_delay_ms(30000);
}

/*
 * Staged probe of the exception level and the timer registers the kernel
 * touches.  Each risky access is preceded by a visible marker and a 30 s hold,
 * so the time at which the phone drops back to Fastboot pinpoints the fault.
 */
void el_probe(void)
{
	uint64_t cel;
	uint64_t hcr = 0, cnth = 0, cptr = 0, sre = 0;
	uint64_t p0 = 0, p1 = 0, v0 = 0;

	stage_hold("0 boot");
	cel = rd_cel() >> 2;
	con_hex("CUREL", cel);
	stage_hold("1 curel");
	if (cel == 2) {
		__asm__ volatile("mrs %0, hcr_el2" : "=r"(hcr));
		__asm__ volatile("mrs %0, cnthctl_el2" : "=r"(cnth));
		__asm__ volatile("mrs %0, cptr_el2" : "=r"(cptr));
		con_hex2("EL2", "hcr=", (uint32_t)hcr, "cnthctl=", (uint32_t)cnth);
		con_hex2("EL2b", "cptr=", (uint32_t)cptr, "res=", 0);
	} else {
		__asm__ volatile("mrs %0, icc_sre_el1" : "=r"(sre));
		con_hex2("EL1", "sre=", (uint32_t)sre, "res=", 0);
	}
	stage_hold("2 ctrl");
	__asm__ volatile("mrs %0, cntp_ctl_el0" : "=r"(p0));
	con_hex("CNTPo", p0);
	stage_hold("3 rd");
	__asm__ volatile("msr cntp_ctl_el0, %0" : : "r"((uint64_t)2));
	__asm__ volatile("isb" ::: "memory");
	__asm__ volatile("mrs %0, cntp_ctl_el0" : "=r"(p1));
	con_hex("CNTPw", p1);
	stage_hold("4 wr");
	__asm__ volatile("mrs %0, cntv_ctl_el0" : "=r"(v0));
	con_hex("CNTVo", v0);
	__asm__ volatile("msr cntv_ctl_el0, %0" : : "r"(v0));
	__asm__ volatile("msr cntp_ctl_el0, %0" : : "r"(p0));
	__asm__ volatile("isb" ::: "memory");
	stage_hold("5 cntv");
}

const char *loader_boot(uintptr_t dtb)
{
	uint64_t rd_start, rd_end;

	if (!fdt_chosen_u64(dtb, "linux,initrd-start", &rd_start) ||
	    !fdt_chosen_u64(dtb, "linux,initrd-end", &rd_end))
		return "no initrd in /chosen";
	if (rd_end <= rd_start)
		return "bad initrd range";
	con_hex2("INITRD", "lo=", rd_start, "hi=", rd_end);

	con_hex2("SCAN", "lo=", rd_start, "hi=", rd_end);
	/* A v3 vendor ramdisk is a gzip stream; a stored-DEFLATE stream also
	 * contains the literal payload bytes, and taking those would corrupt
	 * the segment data, so prefer the inflate path when the range starts
	 * with the gzip magic. */
	int gzip_first = rd_end - rd_start > 3 &&
			 ((const uint8_t *)(uintptr_t)rd_start)[0] == 0x1f &&
			 ((const uint8_t *)(uintptr_t)rd_start)[1] == 0x8b;
	const struct payload *p = gzip_first ? 0 : find_payload(rd_start, rd_end);
	if (!p) {
		uint64_t raw_start, raw_end;
		p = find_gzip_payload(rd_start, rd_end, &raw_start, &raw_end);
		if (p) {
			rd_start = raw_start;
			rd_end = raw_end;
			con_hex2("SCAN", "lo=", rd_start, "hi=", rd_end);
		}
	}
	if (!p && gzip_first)
		p = find_payload(rd_start, rd_end);
	if (!p)
		return "no SWEETXNU payload";
	con_hex("FOUND", (uintptr_t)p);
	uint64_t payload_size = rd_end - (uintptr_t)p;
	if (payload_size < sizeof(*p) ||
	    p->version != 1 || p->nsegs == 0 || p->nsegs > 64 ||
	    p->nsegs > (payload_size - sizeof(*p)) / sizeof(struct payload_seg) ||
	    (p->adt_off & 7) || p->adt_size == 0 ||
	    p->adt_off > payload_size ||
	    p->adt_size > payload_size - p->adt_off)
		return "bad payload header";

	uint64_t pa_of_va_base = p->phys_base - p->virt_base;	/* pa = va + this */
	con_hex2("PHYS", "base=", p->phys_base, "size=", p->mem_size);
	con_hex("VIRT", p->virt_base);
	con_hex("ENTRY", p->entry_va);

	/* The payload must not overlap where the kernel goes. */
	if (rd_end > p->phys_base && rd_start < p->phys_base + p->mem_size)
		return "ramdisk overlaps kernel memory";

	if (p->phys_base + p->mem_size < p->phys_base ||
	    p->virt_base + p->mem_size < p->virt_base ||
	    p->kernel_end < p->virt_base ||
	    p->kernel_end > p->virt_base + p->mem_size)
		return "bad payload memory";

	/* Validate every descriptor before the first destination write. copy64
	 * rounds up to a word; both its source padding and destination must fit. */
	for (uint32_t i = 0; i < p->nsegs; i++) {
		const struct payload_seg *s = &p->segs[i];
		uint64_t copy_size = (s->file_size + 7) & ~7ULL;
		if (((s->vmaddr | s->vmsize | s->file_off |
		    (s->vmaddr + pa_of_va_base)) & 7) ||
		    s->file_size > UINT64_MAX - 7 ||
		    s->vmaddr < p->virt_base ||
		    copy_size > s->vmsize ||
		    s->file_off > payload_size ||
		    copy_size > payload_size - s->file_off ||
		    s->vmaddr + s->vmsize < s->vmaddr ||
		    s->vmaddr + s->vmsize > p->virt_base + p->mem_size)
		{
			con_hex2("BADSEG", "i=", i, "vw=", (uint32_t)s->vmaddr);
			con_hex2("BADSEG2", "vsz=", (uint32_t)s->vmsize, "fsz=", (uint32_t)s->file_size);
			con_hex2("BADSEG3", "foff=", (uint32_t)s->file_off, "psz=", (uint32_t)payload_size);
			con_hex2("BADSEG4", "vbase=", (uint32_t)p->virt_base, "msz=", (uint32_t)p->mem_size);
			return "bad payload segment";
		}
	}
	for (uint32_t i = 0; i < p->nsegs; i++) {
		const struct payload_seg *s = &p->segs[i];
		uintptr_t dst = s->vmaddr + pa_of_va_base;
		copy64(dst, (uintptr_t)p + s->file_off, s->file_size);
		if (s->vmsize > s->file_size)
			zero64(dst + ((s->file_size + 7) & ~7UL), s->vmsize - ((s->file_size + 7) & ~7UL));
	}
	con_hex2("SEGS", "n=", p->nsegs, "end=", p->kernel_end + pa_of_va_base);

	/* ADT, then boot_args, behind the kernel; everything below topOfKernelData is ours. */
	uintptr_t adt_pa = p->kernel_end + pa_of_va_base;
	copy64(adt_pa, (uintptr_t)p + p->adt_off, p->adt_size);
	uintptr_t ba_pa = (adt_pa + p->adt_size + PAGE_16K - 1) & ~(PAGE_16K - 1);
	uintptr_t top = ba_pa + PAGE_16K;

	zero64(ba_pa, PAGE_16K);
	volatile struct boot_args *ba = (volatile struct boot_args *)ba_pa;
	ba->Revision = 2;
	ba->Version = 2;
	ba->virtBase = p->virt_base;
	ba->physBase = p->phys_base;
	ba->memSize = p->mem_size;
	ba->topOfKernelData = top;
	ba->Video.v_baseAddr = FB_BASE;
	ba->Video.v_display = 1;
	ba->Video.v_rowBytes = FB_STRIDE;
	ba->Video.v_width = FB_W;
	ba->Video.v_height = FB_H;
	ba->Video.v_depth = 32;
	ba->deviceTreeP = adt_pa - pa_of_va_base;	/* xnu reads it with the MMU on: a VA */
	ba->deviceTreeLength = (uint32_t)p->adt_size;
	for (int i = 0; i < BOOT_LINE_LENGTH; i++)
		ba->CommandLine[i] = p->cmdline[i];
	ba->memSizeActual = p->mem_size;
	con_hex2("BOOTARG", "pa=", ba_pa, "top=", top);

	uintptr_t entry_pa = p->entry_va + pa_of_va_base;
	con_hex("JUMP", entry_pa);
	con_str("XNU", "jumping (fbcon clears screen)");

	/* Everything was written with the MMU and caches off; drop any stale I-cache lines too. */
	__asm__ volatile("dsb sy; ic iallu; dsb sy; isb" ::: "memory");
	xnu_enter(ba_pa, entry_pa);
	__builtin_unreachable();
}
