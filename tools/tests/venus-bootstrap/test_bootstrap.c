#include <assert.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "v174_test_shim.h"

static uint32_t arg_venus, arg_usb, arg_fb;
static PE_Video fixture;
static int console_status;
static unsigned console_reads, cases;
static char output[4096];
static size_t output_size;

bool PE_parse_boot_argn(const char *name, void *out, int size)
{
    assert(size == sizeof(uint32_t));
    uint32_t value;
    if (!strcmp(name, "venus")) value = arg_venus;
    else if (!strcmp(name, "venususb")) value = arg_usb;
    else if (!strcmp(name, "venusfb")) value = arg_fb;
    else { assert(!"unexpected bootarg changes existing driver policy"); return false; }
    if (!value) return false; /* Missing arguments leave zero defaults intact. */
    memcpy(out, &value, sizeof(value));
    return true;
}

int PE_current_console(PE_Video *video)
{
    ++console_reads;
    *video = fixture;
    return console_status;
}

int v174_test_printf(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(output + output_size, sizeof(output) - output_size, format, ap);
    va_end(ap);
    assert(n >= 0 && (size_t)n < sizeof(output) - output_size);
    output_size += (size_t)n;
    return n;
}

static void run(uint32_t venus, uint32_t usb, uint32_t fb)
{
    arg_venus = venus; arg_usb = usb; arg_fb = fb;
    console_reads = 0; output_size = 0; output[0] = 0;
    venus_bootstrap_init();
    ++cases;
}

static PE_Video valid_video(void)
{
    /* An unmapped address proves metadata inspection never dereferences it. */
    return (PE_Video){.v_baseAddr = 0xe2a00000ul, .v_width = 1440,
        .v_height = 3200, .v_rowBytes = 5760, .v_depth = 32};
}

static void invalid_video(PE_Video video)
{
    fixture = video;
    run(1, 0, 1);
    assert(console_reads == 1 && strstr(output, "layout=invalid metadata-only=1"));
}

int main(void)
{
    const uint32_t values[] = {0, 1, 2, 3, UINT32_MAX, 0x80000000u};
    fixture = valid_video();
    for (unsigned v = 0; v < 6; ++v)
        for (unsigned u = 0; u < 6; ++u)
            for (unsigned f = 0; f < 6; ++f) {
                run(values[v], values[u], values[f]);
                assert(console_reads == (unsigned)(values[v] && values[f] == 1));
                if (!values[v] || (!values[u] && !values[f])) assert(!output_size);
                else assert(strstr(output, "stage=ufs-ready metadata-only=1"));
                if (values[v] && values[u])
                    assert(strstr(output, "unavailable=native-clock-phy-owner mmio=0 gadget=0"));
                if (values[v] && values[f] == 1)
                    assert(strstr(output, "width=1440 height=3200 stride=5760 depth=32 layout=valid"));
            }

    PE_Video video = valid_video(); video.v_baseAddr = 0; invalid_video(video);
    video = valid_video(); video.v_width = 0; invalid_video(video);
    video = valid_video(); video.v_height = 0; invalid_video(video);
    video = valid_video(); video.v_depth = 24; invalid_video(video);
    video = valid_video(); video.v_rowBytes = 5756; invalid_video(video);
    video = valid_video(); video.v_rowBytes = 5761; invalid_video(video);
    video = valid_video(); video.v_width = ULONG_MAX; invalid_video(video);
    video = valid_video(); video.v_height = ULONG_MAX; invalid_video(video);
    video = valid_video(); video.v_baseAddr = ULONG_MAX - 16; invalid_video(video);
    video = valid_video(); video.v_rowBytes = 0; invalid_video(video);

    fixture = valid_video(); console_status = -1;
    run(1, 1, 1);
    assert(console_reads == 1 && strstr(output, "boot-console-status=-1"));
    assert(!strstr(output, "layout=valid"));
    console_status = 0;
    fixture.v_width = 1080; fixture.v_height = 2400; fixture.v_rowBytes = 4352;
    run(1, 0, 1);
    assert(strstr(output, "width=1080 height=2400 stride=4352 depth=32 layout=valid"));
    fprintf(stdout, "bootstrap metadata: %u cases passed (no hardware access)\n", cases);
    return 0;
}
