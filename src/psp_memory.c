/* PSP free-memory measurement using the malloc probing method from
 * psp_free_memory.  The measurement runs on its own PSP thread; the browser
 * only reads the last completed result. */
#include <stdint.h>
#include <stdlib.h>
#include <pspkernel.h>

#include "psp_memory.h"
#include "psp_diag.h"

#define MIB (1024U * 1024U)
#define POINTER_BATCH 10U
#define MEASUREMENT_INTERVAL_US (3U * 1000U * 1000U)
#define SHUTDOWN_POLL_US (250U * 1000U)
#define INITIAL_DELAY_US (2U * 1000U * 1000U)

static volatile unsigned int g_available_bytes;
static volatile unsigned int g_measurement_ready;
static volatile unsigned int g_measurement_generation;
static volatile unsigned int g_shutdown_requested;
static SceUID g_memory_thread = -1;

/* Find the largest single allocation accepted by malloc(). */
static uint32_t find_largest_block(void)
{
    uint32_t accepted = 0, step = MIB;
    while (step) {
        uint32_t candidate = accepted + step;
        void *block = malloc((size_t)candidate);
        if (block) {
            accepted = candidate;
            free(block);
        } else {
            step >>= 1;
        }
    }
    return accepted;
}

/* Hold each largest block while measuring the remaining allocatable memory.
 * The pointer-table storage is included in the reported total, matching the
 * attached diagnostic implementation. */
static uint32_t measure_total_available(void)
{
    void **blocks = NULL;
    uint32_t count = 0, capacity = 0, total = 0;

    for (;;) {
        if (count == capacity) {
            uint32_t next = capacity + POINTER_BATCH;
            void **grown = (void **)realloc(blocks,
                (size_t)next * sizeof(*blocks));
            if (!grown) break;
            total += (next - capacity) * (uint32_t)sizeof(*blocks);
            blocks = grown;
            capacity = next;
        }
        {
            uint32_t largest = find_largest_block();
            void *block;
            if (!largest) break;
            block = malloc((size_t)largest);
            if (!block) break;
            blocks[count++] = block;
            total += largest;
        }
    }

    while (count) free(blocks[--count]);
    free(blocks);
    return total;
}

static int delay_unless_stopping(unsigned int delay_us)
{
    while (delay_us && !g_shutdown_requested) {
        unsigned int slice = delay_us > SHUTDOWN_POLL_US ?
            SHUTDOWN_POLL_US : delay_us;
        sceKernelDelayThread(slice);
        delay_us -= slice;
    }
    return !g_shutdown_requested;
}

static int measurement_thread(SceSize args, void *argp)
{
    (void)args;
    (void)argp;

    if (!delay_unless_stopping(INITIAL_DELAY_US)) return 0;
    while (!g_shutdown_requested) {
        unsigned int started = sceKernelGetSystemTimeLow();
        unsigned int available = measure_total_available();
        unsigned int elapsed = sceKernelGetSystemTimeLow() - started;
        unsigned int tenths = (available * 10U + MIB / 2U) / MIB;

        g_available_bytes = available;
        g_measurement_ready = 1;
        g_measurement_generation++;
        psp_diag_log("MEMORY",
            "total_available=%u.%u MB bytes=%u probe_ms=%u sample=%u",
            tenths / 10U, tenths % 10U, available,
            elapsed / 1000U, g_measurement_generation);

        /* Keep samples three seconds apart by start time. If probing itself
         * takes longer than the interval, begin the next sample immediately. */
        if (elapsed < MEASUREMENT_INTERVAL_US &&
            !delay_unless_stopping(MEASUREMENT_INTERVAL_US - elapsed))
            break;
    }
    return 0;
}

void psp_memory_init(void)
{
    int result;

    if (g_memory_thread >= 0) return;
    g_shutdown_requested = 0;
    g_memory_thread = sceKernelCreateThread("links2_ram_meter", measurement_thread,
        32, 0x4000, PSP_THREAD_ATTR_USER, NULL);
    if (g_memory_thread < 0) {
        psp_diag_log("MEMORY", "sampler thread creation failed result=%d",
            g_memory_thread);
        return;
    }

    psp_diag_log("MEMORY", "sampler started refresh_ms=%u initial_delay_ms=%u method=malloc-probe",
        MEASUREMENT_INTERVAL_US / 1000U, INITIAL_DELAY_US / 1000U);
    result = sceKernelStartThread(g_memory_thread, 0, NULL);
    if (result < 0) {
        psp_diag_log("MEMORY", "sampler thread start failed result=%d", result);
        sceKernelDeleteThread(g_memory_thread);
        g_memory_thread = -1;
    }
}

void psp_memory_shutdown(void)
{
    if (g_memory_thread < 0) return;
    g_shutdown_requested = 1;
    sceKernelWaitThreadEnd(g_memory_thread, NULL);
    sceKernelDeleteThread(g_memory_thread);
    g_memory_thread = -1;
    psp_diag_log("MEMORY", "sampler stopped samples=%u",
        g_measurement_generation);
}

int psp_memory_get_available(unsigned int *bytes)
{
    if (!g_measurement_ready || !bytes) return 0;
    *bytes = g_available_bytes;
    return 1;
}

unsigned int psp_memory_generation(void)
{
    return g_measurement_generation;
}
