/*
 * venus-snap: capture live display IOSurface (1440x3200 BGRA / b3a8) on venus
 * and write either a compressed PNG (if path ends in .png, via libz) or raw PPM.
 *
 * Usage: venus-snap [--list] [--id N] [--scale 2] OUT.png|OUT.ppm
 */
#include <CoreFoundation/CoreFoundation.h>
#include <IOSurface/IOSurfaceRef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

extern IOSurfaceRef IOSurfaceLookup(uint32_t csid);

static void
put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)(v);
}

static int
write_png_chunk(FILE *fp, const char type[4], const uint8_t *data, uint32_t len)
{
	uint8_t hdr[8];
	put_be32(hdr, len);
	memcpy(hdr + 4, type, 4);
	if (fwrite(hdr, 1, 8, fp) != 8) return -1;
	if (len > 0 && fwrite(data, 1, len, fp) != len) return -1;
	uLong crc = crc32(0L, Z_NULL, 0);
	crc = crc32(crc, (const Bytef *)type, 4);
	if (len > 0) crc = crc32(crc, data, len);
	uint8_t cbuf[4];
	put_be32(cbuf, (uint32_t)crc);
	return fwrite(cbuf, 1, 4, fp) == 4 ? 0 : -1;
}

static int
write_png_rgb(FILE *fp, const uint8_t *base, size_t bpr, size_t ow, size_t oh, int scale)
{
	size_t stride = ow * 3;
	size_t raw_len = oh * (stride + 1);
	uint8_t *raw = (uint8_t *)malloc(raw_len);
	if (!raw) return -1;

	/* Filter type 1 (Sub) compresses UI screenshots much smaller & faster */
	for (size_t y = 0; y < oh; y++) {
		const uint8_t *src = base + (y * (size_t)scale) * bpr;
		uint8_t *dst = raw + y * (stride + 1);
		dst[0] = 1; /* Sub filter */
		uint8_t pr = 0, pg = 0, pb = 0;
		for (size_t x = 0; x < ow; x++) {
			const uint8_t *px = src + (x * (size_t)scale) * 4;
			uint8_t r = px[2], g = px[1], b = px[0];
			dst[1 + x * 3 + 0] = (uint8_t)(r - pr);
			dst[1 + x * 3 + 1] = (uint8_t)(g - pg);
			dst[1 + x * 3 + 2] = (uint8_t)(b - pb);
			pr = r; pg = g; pb = b;
		}
	}

	uLongf zlen = compressBound((uLong)raw_len);
	uint8_t *zbuf = (uint8_t *)malloc(zlen);
	if (!zbuf) {
		free(raw);
		return -1;
	}
	int zrc = compress2(zbuf, &zlen, raw, (uLong)raw_len, 1); /* level 1: fast & ~15-25x smaller */
	free(raw);
	if (zrc != Z_OK) {
		free(zbuf);
		return -1;
	}

	static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
	uint8_t ihdr[13];
	put_be32(ihdr + 0, (uint32_t)ow);
	put_be32(ihdr + 4, (uint32_t)oh);
	ihdr[8] = 8;  /* 8-bit */
	ihdr[9] = 2;  /* RGB */
	ihdr[10] = 0; /* deflate */
	ihdr[11] = 0; /* adaptive filter */
	ihdr[12] = 0; /* non-interlaced */

	int rc = 0;
	if (fwrite(sig, 1, 8, fp) != 8) rc = -1;
	if (rc == 0) rc = write_png_chunk(fp, "IHDR", ihdr, 13);
	if (rc == 0) rc = write_png_chunk(fp, "IDAT", zbuf, (uint32_t)zlen);
	if (rc == 0) rc = write_png_chunk(fp, "IEND", NULL, 0);
	free(zbuf);
	return rc;
}

static uint32_t
pick_display_surface(int list_only, uint32_t forced_id)
{
	uint32_t best_id = 0;
	uint32_t best_seed = 0;
	int found_best = 0;

	uint32_t start = forced_id ? forced_id : 1;
	uint32_t end = forced_id ? forced_id : 256;
	for (uint32_t id = start; id <= end; id++) {
		IOSurfaceRef s = IOSurfaceLookup(id);
		if (!s) continue;
		size_t w = IOSurfaceGetWidth(s);
		size_t h = IOSurfaceGetHeight(s);
		OSType fmt = IOSurfaceGetPixelFormat(s);
		size_t planes = IOSurfaceGetPlaneCount(s);
		size_t bpr = planes > 0 ? IOSurfaceGetBytesPerRowOfPlane(s, 0) : IOSurfaceGetBytesPerRow(s);
		uint32_t seed = IOSurfaceGetSeed(s);
		if (list_only && w >= 400 && h >= 400) {
			printf("id=%u %zux%zu fmt=0x%08x planes=%zu bpr=%zu seed=%u\n",
			    id, w, h, (unsigned)fmt, planes, bpr, seed);
		}
		if (forced_id == id || (w == 1440 && h == 3200 && (fmt == 0x42475241u || fmt == 0x62336138u))) {
			if (!found_best || seed >= best_seed) {
				best_id = id;
				best_seed = seed;
				found_best = 1;
			}
		}
		CFRelease(s);
	}
	return best_id;
}

int
main(int argc, char **argv)
{
	int list_only = 0;
	uint32_t forced_id = 0;
	int scale = 2;
	const char *out_path = NULL;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--list") == 0) {
			list_only = 1;
		} else if (strcmp(argv[i], "--id") == 0 && i + 1 < argc) {
			forced_id = (uint32_t)strtoul(argv[++i], NULL, 10);
		} else if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
			scale = atoi(argv[++i]);
			if (scale < 1) scale = 1;
			if (scale > 8) scale = 8;
		} else {
			out_path = argv[i];
		}
	}

	uint32_t id = pick_display_surface(list_only, forced_id);
	if (list_only) {
		printf("best_id=%u\n", id);
		return 0;
	}
	if (!out_path) {
		fprintf(stderr, "usage: venus-snap [--list] [--id N] [--scale 2] OUT.png|OUT.ppm\n");
		return 1;
	}
	if (id == 0) {
		fprintf(stderr, "no 1440x3200 display IOSurface found\n");
		return 2;
	}

	IOSurfaceRef s = IOSurfaceLookup(id);
	if (!s) {
		fprintf(stderr, "IOSurfaceLookup(%u) failed\n", id);
		return 3;
	}
	if (IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL) != 0) {
		CFRelease(s);
		fprintf(stderr, "IOSurfaceLock(%u) failed\n", id);
		return 4;
	}

	size_t w = IOSurfaceGetWidth(s);
	size_t h = IOSurfaceGetHeight(s);
	size_t planes = IOSurfaceGetPlaneCount(s);
	size_t bpr = planes > 0 ? IOSurfaceGetBytesPerRowOfPlane(s, 0) : IOSurfaceGetBytesPerRow(s);
	const uint8_t *base = (const uint8_t *)(planes > 0 ? IOSurfaceGetBaseAddressOfPlane(s, 0) : IOSurfaceGetBaseAddress(s));
	uint32_t seed = IOSurfaceGetSeed(s);

	if (!base || w == 0 || h == 0 || bpr < w * 4) {
		IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL);
		CFRelease(s);
		fprintf(stderr, "invalid surface base/geometry (%zux%zu bpr=%zu)\n", w, h, bpr);
		return 5;
	}

	size_t ow = w / (size_t)scale;
	size_t oh = h / (size_t)scale;
	FILE *fp = fopen(out_path, "wb");
	if (!fp) {
		IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL);
		CFRelease(s);
		perror("fopen");
		return 6;
	}

	size_t plen = strlen(out_path);
	int want_png = (plen >= 4 && strcasecmp(out_path + plen - 4, ".png") == 0);
	int rc = 0;
	if (want_png) {
		rc = write_png_rgb(fp, base, bpr, ow, oh, scale);
	} else {
		fprintf(fp, "P6\n%zu %zu\n255\n", ow, oh);
		uint8_t *rowbuf = (uint8_t *)malloc(ow * 3);
		if (!rowbuf) {
			rc = -1;
		} else {
			for (size_t y = 0; y < oh; y++) {
				const uint8_t *src = base + (y * (size_t)scale) * bpr;
				for (size_t x = 0; x < ow; x++) {
					const uint8_t *px = src + (x * (size_t)scale) * 4;
					rowbuf[x * 3 + 0] = px[2];
					rowbuf[x * 3 + 1] = px[1];
					rowbuf[x * 3 + 2] = px[0];
				}
				fwrite(rowbuf, 1, ow * 3, fp);
			}
			free(rowbuf);
		}
	}
	long fbytes = ftell(fp);
	fclose(fp);
	IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL);
	CFRelease(s);
	if (rc != 0) {
		fprintf(stderr, "write failed\n");
		return 7;
	}
	printf("captured id=%u seed=%u %zux%zu -> %zux%zu (%ld bytes %s)\n",
	    id, seed, w, h, ow, oh, fbytes, out_path);
	return 0;
}
