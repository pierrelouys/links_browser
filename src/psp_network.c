/* Standalone infrastructure Wi-Fi bootstrap. */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <pspkernel.h>
#include <pspdebug.h>
#include <pspnet.h>
#include <pspnet_inet.h>
#include <pspnet_apctl.h>
#include <pspnet_resolver.h>
#include <psputility_netmodules.h>
#include <pspsdk.h>
#include "psp_diag.h"
#include "psp_utility.h"

#define PSP_NET_INIT_LOG(...) do { psp_diag_log("NET_INIT", __VA_ARGS__); } while (0)

static int net_modules_loaded;
static int inet_initialized;
static int resolver_id = -1;
static unsigned char resolver_buffer[1024];
static int apctl_connect_requested;
static int apctl_handler_id = -1;
#define PSP_NET_DNS_HOST_CAP 128
#define PSP_NET_DNS_ABORT_US 10000000UL

/* Network stack sizing taken from the PSPSDK netdialog sample.  The stock
 * pspSdkInetInit() starts the APCTL thread with a 0x1600-byte stack at
 * priority 0x42, which is too small for the firmware connection manager's
 * callbacks and for any user handler that formats text or performs file I/O. */
#define PSP_NET_POOL_SIZE          (128 * 1024)
#define PSP_NET_CALLOUT_PRIORITY   42
#define PSP_NET_CALLOUT_STACK      (4 * 1024)
#define PSP_NET_INTR_PRIORITY      42
#define PSP_NET_INTR_STACK         (4 * 1024)
#define PSP_NET_APCTL_STACK        0x8000
#define PSP_NET_APCTL_PRIORITY     48

#define PSP_APCTL_EVENT_RING       16
struct psp_apctl_event_record {
    int old_state;
    int new_state;
    int event;
    int error;
};
static volatile struct psp_apctl_event_record apctl_event_ring[PSP_APCTL_EVENT_RING];
static volatile unsigned int apctl_event_head;
static volatile unsigned int apctl_event_tail;
static volatile unsigned int apctl_event_dropped;
#define PSP_NET_DIAG_SOCKET_SLOTS 32

static volatile int netdiag_watchdog_running;
static SceUID netdiag_watchdog_thread = -1;
static volatile int netdiag_dns_inflight;
static volatile unsigned int netdiag_dns_sequence;
static volatile unsigned long netdiag_dns_started_us;
static volatile int netdiag_dns_caller_thread;
static char netdiag_dns_hostname[PSP_NET_DNS_HOST_CAP];
static volatile unsigned long netdiag_dns_last_notice_us;
static volatile unsigned int netdiag_socket_enotconn_total;

struct psp_netdiag_socket_slot {
    int fd;
    unsigned long opened_us;
    unsigned int target_address;
    int target_port;
    char url[256];
    unsigned int enotconn_count;
    unsigned long first_enotconn_us;
    unsigned long last_enotconn_us;
};
static struct psp_netdiag_socket_slot netdiag_sockets[PSP_NET_DIAG_SOCKET_SLOTS];

static const char *psp_net_errno_name(int error)
{
    switch (error) {
        case 0: return "OK";
        case 4: return "EINTR";
        case 9: return "EBADF";
        case 11: return "EAGAIN";
        case 32: return "EPIPE";
        case 104: return "ECONNRESET";
        case 105: return "ENOBUFS";
        case 111: return "ECONNREFUSED";
        case 118: return "EHOSTUNREACH";
        case 119: return "EINPROGRESS";
        case 120: return "EALREADY";
        case 127: return "EISCONN";
        case 128: return "ENOTCONN";
        default: return "other";
    }
}

static struct psp_netdiag_socket_slot *psp_netdiag_socket_slot(int fd)
{
    int i;
    struct psp_netdiag_socket_slot *free_slot = NULL;
    for (i = 0; i < PSP_NET_DIAG_SOCKET_SLOTS; i++) {
        if (netdiag_sockets[i].fd == fd) return &netdiag_sockets[i];
        if (netdiag_sockets[i].fd < 0 && !free_slot) free_slot = &netdiag_sockets[i];
    }
    if (!free_slot) free_slot = &netdiag_sockets[(unsigned int)fd % PSP_NET_DIAG_SOCKET_SLOTS];
    memset(free_slot, 0, sizeof(*free_slot));
    free_slot->fd = fd;
    return free_slot;
}

void psp_network_diag_socket_open(int fd, const char *url)
{
    struct psp_netdiag_socket_slot *slot;
    if (fd < 0) return;
    slot = psp_netdiag_socket_slot(fd);
    slot->opened_us = psp_diag_time_us();
    slot->target_address = 0;
    slot->target_port = 0;
    snprintf(slot->url, sizeof(slot->url), "%s", url ? url : "(null)");
    slot->enotconn_count = 0;
    slot->first_enotconn_us = 0;
    slot->last_enotconn_us = 0;
    psp_diag_log("NETSOCK", "socket-open fd=%d opened_us=%lu url=%s", fd,
        slot->opened_us, slot->url);
}

static void psp_netdiag_format_endpoint(char *out, unsigned int capacity,
    const struct sockaddr_in *address, int result)
{
    const unsigned char *ip;
    if (!capacity) return;
    if (result < 0) {
        snprintf(out, capacity, "?");
        return;
    }
    ip = (const unsigned char *)&address->sin_addr.s_addr;
    snprintf(out, capacity, "%u.%u.%u.%u:%u",
        ip[0], ip[1], ip[2], ip[3], (unsigned int)ntohs(address->sin_port));
}

void psp_network_diag_socket_target(int fd, unsigned int address, int port, const char *url)
{
    const unsigned char *ip = (const unsigned char *)&address;
    struct psp_netdiag_socket_slot *slot = psp_netdiag_socket_slot(fd);
    slot->target_address = address;
    slot->target_port = port;
    if (url) snprintf(slot->url, sizeof(slot->url), "%s", url);
    psp_diag_log("NETSOCK_TARGET",
        "fd=%d resolved_peer=%u.%u.%u.%u:%d url=%s",
        fd, ip[0], ip[1], ip[2], ip[3], port,
        slot->url[0] ? slot->url : "(null)");
}

void psp_network_diag_socket_close(int fd)
{
    int i;
    for (i = 0; i < PSP_NET_DIAG_SOCKET_SLOTS; i++) {
        if (netdiag_sockets[i].fd == fd) {
            const unsigned char *ip = (const unsigned char *)&netdiag_sockets[i].target_address;
            psp_diag_log("NETSOCK", "socket-close fd=%d target=%u.%u.%u.%u:%d url=%s enotconn_count=%u",
                fd, ip[0], ip[1], ip[2], ip[3], netdiag_sockets[i].target_port,
                netdiag_sockets[i].url, netdiag_sockets[i].enotconn_count);
            memset(&netdiag_sockets[i], 0, sizeof(netdiag_sockets[i]));
            netdiag_sockets[i].fd = -1;
            return;
        }
    }
    psp_diag_log("NETSOCK", "socket-close fd=%d target=unknown", fd);
}

void psp_network_diag_socket_probe(const char *operation, int fd, const char *url)
{
    struct sockaddr_in peer;
    struct sockaddr_in local;
    socklen_t peer_len = sizeof(peer);
    socklen_t local_len = sizeof(local);
    int peer_result;
    int local_result;
    int peer_errno;
    int local_errno;
    char peer_text[40];
    char local_text[40];
    char target_text[40];
    struct psp_netdiag_socket_slot *slot = psp_netdiag_socket_slot(fd);
    const unsigned char *target_ip = (const unsigned char *)&slot->target_address;
    snprintf(target_text, sizeof(target_text), "%u.%u.%u.%u:%d",
        target_ip[0], target_ip[1], target_ip[2], target_ip[3], slot->target_port);

    memset(&peer, 0, sizeof(peer));
    memset(&local, 0, sizeof(local));
    errno = 0;
    peer_result = getpeername(fd, (struct sockaddr *)&peer, &peer_len);
    peer_errno = peer_result < 0 ? errno : 0;
    errno = 0;
    local_result = getsockname(fd, (struct sockaddr *)&local, &local_len);
    local_errno = local_result < 0 ? errno : 0;
    psp_netdiag_format_endpoint(peer_text, sizeof(peer_text), &peer, peer_result);
    psp_netdiag_format_endpoint(local_text, sizeof(local_text), &local, local_result);
    psp_diag_log("NETSOCK_PROBE",
        "operation=%s fd=%d target=%s peer_rc=%d peer_errno=%d(%s) peer=%s local_rc=%d local_errno=%d(%s) local=%s url=%s",
        operation ? operation : "probe", fd, target_text,
        peer_result, peer_errno, psp_net_errno_name(peer_errno), peer_text,
        local_result, local_errno, psp_net_errno_name(local_errno), local_text,
        url ? url : slot->url);
}

void psp_network_diag_socket_error(const char *operation, int fd,
    int io_result, int error, int stack_error, int requested, const char *url)
{
    struct sockaddr_in peer;
    struct sockaddr_in local;
    socklen_t peer_len = sizeof(peer);
    socklen_t local_len = sizeof(local);
    int peer_result;
    int local_result;
    int peer_errno;
    int local_errno;
    char peer_text[40];
    char local_text[40];
    char target_text[40];
    const unsigned char *target_ip;
    const char *effective_url;
    unsigned long now = psp_diag_time_us();
    struct psp_netdiag_socket_slot *slot = psp_netdiag_socket_slot(fd);
    unsigned long socket_age_us = slot->opened_us ? now - slot->opened_us : 0;
    target_ip = (const unsigned char *)&slot->target_address;
    snprintf(target_text, sizeof(target_text), "%u.%u.%u.%u:%d",
        target_ip[0], target_ip[1], target_ip[2], target_ip[3], slot->target_port);
    effective_url = url ? url : slot->url;

    memset(&peer, 0, sizeof(peer));
    memset(&local, 0, sizeof(local));
    errno = 0;
    peer_result = getpeername(fd, (struct sockaddr *)&peer, &peer_len);
    peer_errno = peer_result < 0 ? errno : 0;
    errno = 0;
    local_result = getsockname(fd, (struct sockaddr *)&local, &local_len);
    local_errno = local_result < 0 ? errno : 0;
    psp_netdiag_format_endpoint(peer_text, sizeof(peer_text), &peer, peer_result);
    psp_netdiag_format_endpoint(local_text, sizeof(local_text), &local, local_result);
    psp_diag_log("NETSOCK",
        "operation=%s fd=%d socket_age_us=%lu target=%s io_result=%d requested=%d errno=%d(%s) stack_errno=%d(%s) peer_rc=%d peer_errno=%d(%s) peer=%s local_rc=%d local_errno=%d(%s) local=%s url=%s",
        operation ? operation : "socket-io", fd, socket_age_us, target_text, io_result, requested,
        error, psp_net_errno_name(error), stack_error,
        psp_net_errno_name(stack_error), peer_result, peer_errno,
        psp_net_errno_name(peer_errno), peer_text, local_result, local_errno,
        psp_net_errno_name(local_errno), local_text,
        effective_url ? effective_url : "(null)");

    if (error == 128 || stack_error == 128) {
        slot->enotconn_count++;
        if (!slot->first_enotconn_us) slot->first_enotconn_us = now;
        slot->last_enotconn_us = now;
        netdiag_socket_enotconn_total++;
        psp_diag_log("NETDIAG",
            "socket-unconnected total=%u fd=%d socket_age_us=%lu fd_streak=%u operation=%s error_streak_age_us=%lu peer_rc=%d peer_errno=%d url=%s",
            (unsigned int)netdiag_socket_enotconn_total, fd, socket_age_us,
            slot->enotconn_count, operation ? operation : "socket-io",
            now - slot->first_enotconn_us, peer_result, peer_errno,
            effective_url ? effective_url : "(null)");
        psp_network_log_state("socket-enotconn");
    }
}

void psp_network_diag_socket_success(const char *operation, int fd, int bytes)
{
    struct psp_netdiag_socket_slot *slot;
    if (fd < 0) return;
    slot = psp_netdiag_socket_slot(fd);
    if (slot->enotconn_count) {
        psp_diag_log("NETDIAG",
            "socket-progress-after-enotconn fd=%d operation=%s bytes=%d prior_enotconn=%u recovery_elapsed_us=%lu url=%s",
            fd, operation ? operation : "socket-io", bytes,
            slot->enotconn_count,
            psp_diag_time_us() - slot->first_enotconn_us, slot->url);
        slot->enotconn_count = 0;
        slot->first_enotconn_us = 0;
        slot->last_enotconn_us = 0;
    }
}


static const char *psp_net_apctl_state_name(int state)
{
    switch (state) {
        case PSP_NET_APCTL_STATE_DISCONNECTED: return "DISCONNECTED";
        case PSP_NET_APCTL_STATE_SCANNING: return "SCANNING";
        case PSP_NET_APCTL_STATE_JOINING: return "JOINING";
        case PSP_NET_APCTL_STATE_GETTING_IP: return "GETTING_IP";
        case PSP_NET_APCTL_STATE_GOT_IP: return "GOT_IP";
        case PSP_NET_APCTL_STATE_EAP_AUTH: return "EAP_AUTH";
        case PSP_NET_APCTL_STATE_KEY_EXCHANGE: return "KEY_EXCHANGE";
        default: return "UNKNOWN";
    }
}

static const char *psp_net_apctl_event_name(int event)
{
    switch (event) {
        case PSP_NET_APCTL_EVENT_CONNECT_REQUEST: return "CONNECT_REQUEST";
        case PSP_NET_APCTL_EVENT_SCAN_REQUEST: return "SCAN_REQUEST";
        case PSP_NET_APCTL_EVENT_SCAN_COMPLETE: return "SCAN_COMPLETE";
        case PSP_NET_APCTL_EVENT_ESTABLISHED: return "ESTABLISHED";
        case PSP_NET_APCTL_EVENT_GET_IP: return "GET_IP";
        case PSP_NET_APCTL_EVENT_DISCONNECT_REQUEST: return "DISCONNECT_REQUEST";
        case PSP_NET_APCTL_EVENT_ERROR: return "ERROR";
        case PSP_NET_APCTL_EVENT_INFO: return "INFO";
        case PSP_NET_APCTL_EVENT_EAP_AUTH: return "EAP_AUTH";
        case PSP_NET_APCTL_EVENT_KEY_EXCHANGE: return "KEY_EXCHANGE";
        case PSP_NET_APCTL_EVENT_RECONNECT: return "RECONNECT";
        default: return "UNKNOWN";
    }
}

static const char *psp_net_apctl_error_name(int error)
{
    switch ((unsigned int)error) {
        case 0x80410A01U: return "APCTL_ALREADY_INITIALIZED";
        case 0x80410A04U: return "APCTL_NOT_DISCONNECTED";
        case 0x80410A05U: return "APCTL_NOT_IN_BSS";
        case 0x80410A06U: return "WLAN_SWITCH_OFF";
        case 0x80410A07U: return "WLAN_BEACON_LOST";
        case 0x80410A08U: return "WLAN_DISASSOCIATION";
        case 0x80410A09U: return "APCTL_INVALID_ID";
        case 0x80410A0AU: return "WLAN_SUSPENDED";
        case 0x80410A0BU: return "APCTL_TIMEOUT";
        case 0x80410A80U: return "APCTL_BUSY";
        case 0x80110601U: return "NETPARAM_BAD_PROFILE";
        case 0x80110602U: return "NETPARAM_INVALID_PROFILE";
        default: return "UNKNOWN";
    }
}

/* Runs on the firmware's APCTL thread: only record the event here.  Text
 * formatting and file I/O are done later from an ordinary thread. */
static void psp_network_apctl_event(int old_state, int new_state,
    int event, int error, void *argument)
{
    unsigned int head = apctl_event_head;
    unsigned int next = (head + 1) % PSP_APCTL_EVENT_RING;
    (void)argument;
    if (next == apctl_event_tail) {
        apctl_event_dropped++;
        return;
    }
    apctl_event_ring[head].old_state = old_state;
    apctl_event_ring[head].new_state = new_state;
    apctl_event_ring[head].event = event;
    apctl_event_ring[head].error = error;
    apctl_event_head = next;
}

static void psp_network_apctl_drain(void)
{
    while (apctl_event_tail != apctl_event_head) {
        unsigned int tail = apctl_event_tail;
        struct psp_apctl_event_record record;
        record.old_state = apctl_event_ring[tail].old_state;
        record.new_state = apctl_event_ring[tail].new_state;
        record.event = apctl_event_ring[tail].event;
        record.error = apctl_event_ring[tail].error;
        apctl_event_tail = (tail + 1) % PSP_APCTL_EVENT_RING;
        psp_diag_log("APCTL_EVENT",
            "old_state=%d(%s) new_state=%d(%s) event=%d(%s) error=%08X(%s)",
            record.old_state, psp_net_apctl_state_name(record.old_state),
            record.new_state, psp_net_apctl_state_name(record.new_state),
            record.event, psp_net_apctl_event_name(record.event),
            (unsigned int)record.error, psp_net_apctl_error_name(record.error));
    }
    if (apctl_event_dropped) {
        psp_diag_log("APCTL_EVENT", "dropped=%u", apctl_event_dropped);
        apctl_event_dropped = 0;
    }
}

/* Same sequence as pspSdkInetInit(), but with the stack sizes and thread
 * priorities used by the SDK's working netdialog sample. */
static int psp_network_stack_init(void)
{
    int result;

    result = sceNetInit(PSP_NET_POOL_SIZE,
        PSP_NET_CALLOUT_PRIORITY, PSP_NET_CALLOUT_STACK,
        PSP_NET_INTR_PRIORITY, PSP_NET_INTR_STACK);
    if (result < 0) return result;
    result = sceNetInetInit();
    if (result < 0) { sceNetTerm(); return result; }
    result = sceNetResolverInit();
    if (result < 0) { sceNetInetTerm(); sceNetTerm(); return result; }
    result = sceNetApctlInit(PSP_NET_APCTL_STACK, PSP_NET_APCTL_PRIORITY);
    if (result < 0) {
        sceNetResolverTerm(); sceNetInetTerm(); sceNetTerm();
        return result;
    }
    return 0;
}

/* Returns 0 when online, 1 when the browser may continue offline. */
int psp_network_init(void)
{
    int result;
    int state = PSP_NET_APCTL_STATE_DISCONNECTED;

    result = sceUtilityLoadNetModule(PSP_NET_MODULE_COMMON);
    if (result < 0) {
        PSP_NET_INIT_LOG("Network common module unavailable (%08X)", (unsigned int)result);
        return 1;
    }
    result = sceUtilityLoadNetModule(PSP_NET_MODULE_INET);
    if (result < 0) {
        PSP_NET_INIT_LOG("Network INET module unavailable (%08X)", (unsigned int)result);
        sceUtilityUnloadNetModule(PSP_NET_MODULE_COMMON);
        return 1;
    }
    net_modules_loaded = 1;
    PSP_NET_INIT_LOG("common and INET modules loaded");

    result = psp_network_stack_init();
    if (result < 0) {
        PSP_NET_INIT_LOG("Network stack initialization failed (%08X)", (unsigned int)result);
        return 1;
    }
    inet_initialized = 1;
    PSP_NET_INIT_LOG("network stack init result=%08X apctl_stack=0x%X apctl_priority=%d",
        (unsigned int)result, PSP_NET_APCTL_STACK, PSP_NET_APCTL_PRIORITY);

    {
        int i;
        for (i = 0; i < PSP_NET_DIAG_SOCKET_SLOTS; i++) {
            memset(&netdiag_sockets[i], 0, sizeof(netdiag_sockets[i]));
            netdiag_sockets[i].fd = -1;
        }
        netdiag_socket_enotconn_total = 0;
        netdiag_dns_inflight = 0;
        netdiag_dns_sequence = 0;
        netdiag_dns_last_notice_us = 0;
    }
    apctl_handler_id = sceNetApctlAddHandler(psp_network_apctl_event, NULL);
    PSP_NET_INIT_LOG("diagnostic APCTL handler id=%d", apctl_handler_id);

    /* Let the firmware's own connection manager select and connect the
     * infrastructure profile.  The GU worker services its official modal UI. */
    result = psp_utility_netconf_show();
    PSP_NET_INIT_LOG("official network manager result=%08X", (unsigned int)result);
    psp_network_apctl_drain();

    result = sceNetApctlGetState(&state);
    if (result < 0) {
        PSP_NET_INIT_LOG("APCTL state query failed result=%08X", (unsigned int)result);
        return 1;
    }
    PSP_NET_INIT_LOG("APCTL state after network manager=%d", state);
    if (state == PSP_NET_APCTL_STATE_GOT_IP) {
        apctl_connect_requested = 1;
        PSP_NET_INIT_LOG("Wi-Fi connected through system connection manager");
    } else {
        PSP_NET_INIT_LOG("No active Wi-Fi connection after system manager; continuing offline");
        return 1;
    }

    /* Create Links2's resolver context after the firmware has connected. */
    memset(resolver_buffer, 0, sizeof(resolver_buffer));
    result = sceNetResolverCreate(&resolver_id, resolver_buffer,
                                  sizeof(resolver_buffer));
    if (result < 0) {
        PSP_NET_INIT_LOG("DNS resolver initialization failed (%08X)", (unsigned int)result);
        resolver_id = -1;
        return 1;
    }
    PSP_NET_INIT_LOG("resolver created id=%d", resolver_id);
    psp_network_log_state("startup-connected");
    return 0;
}

void psp_network_log_state(const char *reason)
{
    int state = -1;
    int state_result;
    int ip_result = -1;
    int gateway_result = -1;
    int dns_result = -1;
    int strength_result = -1;
    int profile_result = -1;
    char ip[16] = "?";
    char gateway[16] = "?";
    char primary_dns[16] = "?";
    char profile[64] = "?";
    int strength = -1;
    SceNetApctlInfo info;

    if (!inet_initialized) {
        psp_diag_log("NETDIAG", "snapshot reason=%s network_stack=not-initialized",
            reason ? reason : "unknown");
        return;
    }

    state_result = sceNetApctlGetState(&state);
    memset(&info, 0, sizeof(info));
    if (state_result >= 0) {
        profile_result = sceNetApctlGetInfo(PSP_NET_APCTL_INFO_PROFILE_NAME, &info);
        if (profile_result >= 0) {
            info.name[sizeof(info.name) - 1] = 0;
            snprintf(profile, sizeof(profile), "%s", info.name);
        }
    }
    if (state_result >= 0 && state == PSP_NET_APCTL_STATE_GOT_IP) {
        memset(&info, 0, sizeof(info));
        ip_result = sceNetApctlGetInfo(PSP_NET_APCTL_INFO_IP, &info);
        if (ip_result >= 0) snprintf(ip, sizeof(ip), "%s", info.ip);
        memset(&info, 0, sizeof(info));
        gateway_result = sceNetApctlGetInfo(PSP_NET_APCTL_INFO_GATEWAY, &info);
        if (gateway_result >= 0) snprintf(gateway, sizeof(gateway), "%s", info.gateway);
        memset(&info, 0, sizeof(info));
        dns_result = sceNetApctlGetInfo(PSP_NET_APCTL_INFO_PRIMDNS, &info);
        if (dns_result >= 0) snprintf(primary_dns, sizeof(primary_dns), "%s", info.primaryDns);
        memset(&info, 0, sizeof(info));
        strength_result = sceNetApctlGetInfo(PSP_NET_APCTL_INFO_STRENGTH, &info);
        if (strength_result >= 0) strength = (int)info.strength;
    }

    psp_diag_log("NETDIAG",
        "snapshot reason=%s apctl_state=%d state_result=%08X profile=%s profile_result=%08X ip=%s ip_result=%08X gateway=%s gateway_result=%08X primary_dns=%s dns_result=%08X signal=%d signal_result=%08X",
        reason ? reason : "unknown", state, (unsigned int)state_result,
        profile, (unsigned int)profile_result, ip, (unsigned int)ip_result,
        gateway, (unsigned int)gateway_result, primary_dns,
        (unsigned int)dns_result, strength, (unsigned int)strength_result);
}

void psp_network_diag_dns_begin(const char *hostname)
{
    netdiag_dns_sequence++;
    netdiag_dns_started_us = psp_diag_time_us();
    netdiag_dns_caller_thread = (int)sceKernelGetThreadId();
    netdiag_dns_last_notice_us = 0;
    snprintf(netdiag_dns_hostname, sizeof(netdiag_dns_hostname), "%s",
        hostname ? hostname : "(null)");
    netdiag_dns_inflight = 1;
}

void psp_network_diag_dns_end(const char *hostname, int result, unsigned long elapsed_us)
{
    netdiag_dns_inflight = 0;
    psp_diag_log("DNS_CALL",
        "resolver returned host=%s result=%08X elapsed_us=%lu caller_thread=%d",
        hostname ? hostname : "(null)", (unsigned int)result, elapsed_us,
        (int)netdiag_dns_caller_thread);
}

static int psp_network_diag_watchdog(SceSize args, void *argp)
{
    unsigned long last_snapshot_us = 0;
    unsigned int stopped_sequence = 0;
    (void)args;
    (void)argp;
    psp_diag_log("NETDIAG", "independent network watchdog started interval_ms=1000 dns_warning_ms=2000 dns_repeat_ms=3000 apctl_snapshot_ms=15000");
    while (netdiag_watchdog_running) {
        unsigned long now;
        sceKernelDelayThread(1000000);
        if (!netdiag_watchdog_running) break;
        if (!inet_initialized) continue;
        psp_network_apctl_drain();
        now = psp_diag_time_us();
        if (netdiag_dns_inflight) {
            unsigned long age_us = now - netdiag_dns_started_us;
            /* StartNtoA runs on the browser thread and should give up after
             * timeout*retry (about 6 s).  If the resolver never returns, abort
             * it from here so the UI is not blocked indefinitely. */
            if (age_us >= PSP_NET_DNS_ABORT_US &&
                netdiag_dns_sequence != stopped_sequence && resolver_id >= 0) {
                int stop_result = sceNetResolverStop(resolver_id);
                stopped_sequence = netdiag_dns_sequence;
                psp_diag_log("NETDIAG", "DNS_CALL_ABORT sequence=%u host=%s age_us=%lu resolver_id=%d stop_result=%08X",
                    stopped_sequence, netdiag_dns_hostname, age_us, resolver_id,
                    (unsigned int)stop_result);
            }
            if (age_us >= 2000000UL &&
                (!netdiag_dns_last_notice_us || now - netdiag_dns_last_notice_us >= 3000000UL)) {
                char hostname[PSP_NET_DNS_HOST_CAP];
                unsigned int sequence = netdiag_dns_sequence;
                snprintf(hostname, sizeof(hostname), "%s", netdiag_dns_hostname);
                netdiag_dns_last_notice_us = now;
                psp_diag_log("NETDIAG",
                    "DNS_CALL_STILL_ACTIVE sequence=%u host=%s age_us=%lu resolver_id=%d caller_thread=%d watchdog_thread=%d",
                    sequence, hostname, age_us, resolver_id,
                    (int)netdiag_dns_caller_thread, (int)sceKernelGetThreadId());
                psp_network_log_state("dns-call-still-active");
            }
        }
        if (!last_snapshot_us || now - last_snapshot_us >= 15000000UL) {
            last_snapshot_us = now;
            if (!netdiag_dns_inflight)
                psp_network_log_state("periodic-heartbeat");
        }
    }
    psp_diag_log("NETDIAG", "independent network watchdog stopped");
    return 0;
}

void psp_network_diag_watchdog_start(void)
{
    int result;
    if (netdiag_watchdog_thread >= 0) return;
    netdiag_watchdog_running = 1;
    netdiag_watchdog_thread = sceKernelCreateThread("Links2NetDiag",
        psp_network_diag_watchdog, 0x20, 0x3000,
        PSP_THREAD_ATTR_USER, NULL);
    if (netdiag_watchdog_thread < 0) {
        psp_diag_log("NETDIAG", "independent watchdog CreateThread failed result=%08X",
            (unsigned int)netdiag_watchdog_thread);
        netdiag_watchdog_thread = -1;
        netdiag_watchdog_running = 0;
        return;
    }
    result = sceKernelStartThread(netdiag_watchdog_thread, 0, NULL);
    if (result < 0) {
        psp_diag_log("NETDIAG", "independent watchdog StartThread failed result=%08X",
            (unsigned int)result);
        sceKernelDeleteThread(netdiag_watchdog_thread);
        netdiag_watchdog_thread = -1;
        netdiag_watchdog_running = 0;
    }
}

void psp_network_diag_watchdog_stop(void)
{
    if (netdiag_watchdog_thread < 0) return;
    netdiag_watchdog_running = 0;
    sceKernelWaitThreadEnd(netdiag_watchdog_thread, NULL);
    sceKernelDeleteThread(netdiag_watchdog_thread);
    netdiag_watchdog_thread = -1;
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
    unsigned long started_us;

    if (!hostname || !*hostname || !address) {
        PSP_NET_INIT_LOG("resolver NtoA invalid argument");
        return -1;
    }
    *address = 0;
    if (resolver_id < 0) {
        PSP_NET_INIT_LOG("resolver NtoA unavailable: resolver_id=%d", resolver_id);
        return -1;
    }

    memset(&resolved, 0, sizeof(resolved));
    started_us = psp_diag_time_us();
    psp_network_diag_dns_begin(hostname);
    PSP_NET_INIT_LOG("resolver NtoA begin id=%d host=%s timeout=2 retry=3 caller_thread=%d",
        resolver_id, hostname, (int)sceKernelGetThreadId());
    result = sceNetResolverStartNtoA(resolver_id, hostname, &resolved, 2, 3);
    psp_network_diag_dns_end(hostname, result, psp_diag_time_us() - started_us);
    if (result < 0) {
        PSP_NET_INIT_LOG("resolver NtoA failed host=%s sce_error=%08X",
            hostname, (unsigned int)result);
        return result;
    }

    octets = (const unsigned char *)&resolved.s_addr;
    if (resolved.s_addr == 0) {
        PSP_NET_INIT_LOG("resolver NtoA returned invalid 0.0.0.0 host=%s result=%08X",
            hostname, (unsigned int)result);
        return -1;
    }

    *address = resolved.s_addr;
    PSP_NET_INIT_LOG("resolver NtoA success host=%s addr=%u.%u.%u.%u raw=%08X",
        hostname, octets[0], octets[1], octets[2], octets[3],
        (unsigned int)resolved.s_addr);
    return 0;
}

void psp_network_shutdown(void)
{
    psp_network_diag_watchdog_stop();
    if (resolver_id >= 0) {
        int result = sceNetResolverDelete(resolver_id);
        PSP_NET_INIT_LOG("resolver delete id=%d result=%08X\n",
            resolver_id, (unsigned int)result);
        resolver_id = -1;
    }
    if (apctl_handler_id >= 0) {
        int result = sceNetApctlDelHandler(apctl_handler_id);
        PSP_NET_INIT_LOG("APCTL diagnostic handler delete id=%d result=%08X",
            apctl_handler_id, (unsigned int)result);
        apctl_handler_id = -1;
    }
    if (apctl_connect_requested) {
        int result = sceNetApctlDisconnect();
        PSP_NET_INIT_LOG("APCTL disconnect result=%08X\n",
            (unsigned int)result);
        apctl_connect_requested = 0;
    }
    if (inet_initialized) {
        PSP_NET_INIT_LOG("calling network stack term\n");
        sceNetApctlTerm();
        sceNetResolverTerm();
        sceNetInetTerm();
        sceNetTerm();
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
