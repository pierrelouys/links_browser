/* Standalone infrastructure Wi-Fi bootstrap. */
#include <stdio.h>
#include <string.h>
#include <pspkernel.h>
#include <pspdebug.h>
#include <pspnet_apctl.h>
#include <pspnet_resolver.h>
#include <psputility_netmodules.h>
#include <psputility_netparam.h>
#include <pspsdk.h>
#include "psp_diag.h"

#define PSP_NET_INIT_LOG(...) do { psp_diag_log("NET_INIT", __VA_ARGS__); } while (0)

static int net_modules_loaded;
static int inet_initialized;
static int resolver_id = -1;
static unsigned char resolver_buffer[1024];
static int apctl_connect_requested;

static int first_saved_profile(void)
{
    int profile;
    for (profile = 1; profile < 100; ++profile) {
        if (sceUtilityCheckNetParam(profile) == 0)
            return profile;
    }
    return -1;
}

/* Returns 0 when online, 1 when the browser may continue offline. */
int psp_network_init(void)
{
    int profile;
    int result;
    int state = 0;
    unsigned int elapsed_ms = 0;
    int last_state = -1;

    result = sceUtilityLoadNetModule(PSP_NET_MODULE_COMMON);
    if (result < 0) {
        PSP_NET_INIT_LOG("Network common module unavailable (%08X).\n", result);
        return 1;
    }
    result = sceUtilityLoadNetModule(PSP_NET_MODULE_INET);
    if (result < 0) {
        PSP_NET_INIT_LOG("Network INET module unavailable (%08X).\n", result);
        sceUtilityUnloadNetModule(PSP_NET_MODULE_COMMON);
        return 1;
    }
    net_modules_loaded = 1;
    PSP_NET_INIT_LOG("common and INET modules loaded\n");

    result = pspSdkInetInit();
    if (result < 0) {
        PSP_NET_INIT_LOG("Network stack initialization failed (%08X).\n", result);
        return 1;
    }
    inet_initialized = 1;
    PSP_NET_INIT_LOG("[Links2 NET] pspSdkInetInit result=%08X\n", (unsigned int)result);

    /* Create a resolver context after initializing the PSP INET stack.
     * PSP hostname lookups use sceNetResolverStartNtoA() on this context. */
    memset(resolver_buffer, 0, sizeof(resolver_buffer));
    result = sceNetResolverCreate(&resolver_id, resolver_buffer,
                                 sizeof(resolver_buffer));
    if (result < 0) {
        PSP_NET_INIT_LOG("DNS resolver initialization failed (%08X).\n", result);
        resolver_id = -1;
        return 1;
    }
    PSP_NET_INIT_LOG("[Links2 NET] resolver created id=%d\n", resolver_id);

    profile = first_saved_profile();
    PSP_NET_INIT_LOG("saved infrastructure profile=%d\n", profile);
    if (profile < 0) {
        PSP_NET_INIT_LOG("No saved infrastructure Wi-Fi profile.\n");
        PSP_NET_INIT_LOG("Create one in PSP Settings > Network Settings.\n");
        return 1;
    }

    PSP_NET_INIT_LOG("Connecting with saved Wi-Fi profile %d...\n", profile);
    pspDebugScreenPrintf("Connecting to Wi-Fi (profile %d)...\n", profile);
    result = sceNetApctlConnect(profile);
    if (result < 0) {
        PSP_NET_INIT_LOG("Wi-Fi connect request failed (%08X).\n", result);
        return 1;
    }

    apctl_connect_requested = 1;

    while (elapsed_ms < 30000) {
        result = sceNetApctlGetState(&state);
        if (result < 0) {
            PSP_NET_INIT_LOG("Wi-Fi status failed (%08X).\n", result);
            return 1;
        }
        if (state != last_state) {
            PSP_NET_INIT_LOG("APCTL state changed state=%d elapsed_ms=%u\n",
                state, elapsed_ms);
            last_state = state;
        }
        if (state == PSP_NET_APCTL_STATE_GOT_IP) {
            PSP_NET_INIT_LOG("Wi-Fi connected.\n");
            pspDebugScreenPrintf("Wi-Fi connected.\n");
            return 0;
        }
        sceKernelDelayThread(100 * 1000);
        elapsed_ms += 100;
    }

    PSP_NET_INIT_LOG("Wi-Fi connection timed out; starting offline.\n");
    pspDebugScreenPrintf("Wi-Fi timeout; starting offline.\n");
    return 1;
}

/* Resolve a hostname through the PSP resolver context created during
 * psp_network_init().  Do not use libc gethostbyname() on PSP: the current
 * PSPSDK/newlib combination can return a non-NULL hostent whose first
 * address is 0.0.0.0 even though a resolver context is active.  Links stores
 * ip__address as the four network-order address bytes, so copy s_addr as-is.
 */
int psp_resolve_hostname(const char *hostname, unsigned int *address)
{
    struct in_addr resolved;
    const unsigned char *octets;
    int result;

    if (!hostname || !*hostname || !address) {
        PSP_NET_INIT_LOG("resolver NtoA invalid argument\n");
        return -1;
    }
    *address = 0;
    if (resolver_id < 0) {
        PSP_NET_INIT_LOG("resolver NtoA unavailable: resolver_id=%d\n",
            resolver_id);
        return -1;
    }

    memset(&resolved, 0, sizeof(resolved));
    PSP_NET_INIT_LOG("resolver NtoA begin id=%d host=%s timeout=2 retry=3\n",
        resolver_id, hostname);
    result = sceNetResolverStartNtoA(resolver_id, hostname, &resolved, 2, 3);
    if (result < 0) {
        PSP_NET_INIT_LOG("resolver NtoA failed host=%s sce_error=%08X\n",
            hostname, (unsigned int)result);
        return result;
    }

    octets = (const unsigned char *)&resolved.s_addr;
    if (resolved.s_addr == 0) {
        PSP_NET_INIT_LOG("resolver NtoA returned invalid 0.0.0.0 host=%s result=%08X\n",
            hostname, (unsigned int)result);
        return -1;
    }

    *address = resolved.s_addr;
    PSP_NET_INIT_LOG("resolver NtoA success host=%s addr=%u.%u.%u.%u raw=%08X\n",
        hostname, octets[0], octets[1], octets[2], octets[3],
        (unsigned int)resolved.s_addr);
    return 0;
}

void psp_network_shutdown(void)
{
    if (resolver_id >= 0) {
        int result = sceNetResolverDelete(resolver_id);
        PSP_NET_INIT_LOG("resolver delete id=%d result=%08X\n",
            resolver_id, (unsigned int)result);
        resolver_id = -1;
    }
    if (apctl_connect_requested) {
        int result = sceNetApctlDisconnect();
        PSP_NET_INIT_LOG("APCTL disconnect result=%08X\n",
            (unsigned int)result);
        apctl_connect_requested = 0;
    }
    if (inet_initialized) {
        PSP_NET_INIT_LOG("calling pspSdkInetTerm\n");
        pspSdkInetTerm();
        inet_initialized = 0;
    }
    if (net_modules_loaded) {
        int inet_result = sceUtilityUnloadNetModule(PSP_NET_MODULE_INET);
        int common_result = sceUtilityUnloadNetModule(PSP_NET_MODULE_COMMON);
        PSP_NET_INIT_LOG("module unload INET=%08X COMMON=%08X\n",
            (unsigned int)inet_result, (unsigned int)common_result);
        net_modules_loaded = 0;
    }
}
