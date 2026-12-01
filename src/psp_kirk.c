/* KIRK command 0x0F randomness for wolfSSL seeding.
 * Kernel helper derived from the kirk-trng sample (MIT, (c) 2026 m-c/d). */
#include <pspkernel.h>
#include <pspsdk.h>
#include <string.h>
#include "psp_kirk.h"
#include "psp_diag.h"
#include "kirk_rng.h"

#define KIRK_PRX_FILE "./kirkrng.prx"
#define KIRK_DRAW_SIZE 20

extern unsigned char kirkrng_prx[];
extern unsigned int kirkrng_prx_len;

static int kirk_loaded;
/* Must live in user memory; the kernel helper validates the address. */
static unsigned char kirk_draw[64] __attribute__((aligned(64)));

int psp_kirk_init(void)
{
    SceUID fd, mod;
    int written;

    if (kirk_loaded) return 0;
    psp_diag_log("KIRK", "init begin: writing %u byte helper PRX to %s", kirkrng_prx_len, KIRK_PRX_FILE);
    fd = sceIoOpen(KIRK_PRX_FILE, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) {
        psp_diag_log("KIRK", "init failed: sceIoOpen(%s) result=0x%08X", KIRK_PRX_FILE, (unsigned int)fd);
        return -1;
    }
    written = sceIoWrite(fd, kirkrng_prx, (int)kirkrng_prx_len);
    sceIoClose(fd);
    if (written != (int)kirkrng_prx_len) {
        psp_diag_log("KIRK", "init failed: sceIoWrite wrote %d of %u bytes", written, kirkrng_prx_len);
        return -1;
    }
    mod = pspSdkLoadStartModule(KIRK_PRX_FILE, PSP_MEMORY_PARTITION_KERNEL);
    if (mod < 0) {
        psp_diag_log("KIRK", "init failed: pspSdkLoadStartModule result=0x%08X", (unsigned int)mod);
        return -1;
    }
    kirk_loaded = 1;
    psp_diag_log("KIRK", "init ok: kirkrng module uid=%d started", (int)mod);
    return 0;
}

int psp_kirk_random(unsigned char *out, unsigned int size)
{
    unsigned int requested = size;
    unsigned int draws = 0;
    int rc;

    if (!kirk_loaded) {
        psp_diag_log("KIRK", "seed request of %u bytes refused: helper not loaded", requested);
        return -1;
    }
    if (!out && size) return -1;
    while (size) {
        unsigned int take = size < KIRK_DRAW_SIZE ? size : KIRK_DRAW_SIZE;
        rc = kirk_trng_once(kirk_draw);
        if (rc != 0) {
            psp_diag_log("KIRK", "seed failed: cmd 0x0F draw %u rc=0x%08X (%u of %u bytes done)",
                draws + 1, (unsigned int)rc, requested - size, requested);
            memset(kirk_draw, 0, sizeof(kirk_draw));
            return -1;
        }
        draws++;
        memcpy(out, kirk_draw, take);
        out += take;
        size -= take;
    }
    memset(kirk_draw, 0, sizeof(kirk_draw));
    psp_diag_log("KIRK", "seed generated: %u bytes from %u KIRK cmd 0x0F draw(s)", requested, draws);
    return 0;
}
