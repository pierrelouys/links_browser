/* PSP wolfSSL backend for Links2.
 * The HTTP parser, request builder, redirects, forms and resource loader stay
 * in Links.  This file supplies only TLS, peer verification and PSP-specific
 * socket/RNG/clock integration.
 */
#include "links.h"
#include "psp_tls.h"
#include "psp_diag.h"

#include <pspkernel.h>
#include <psprtc.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <string.h>
#include <errno.h>
#include <pspnet_inet.h>
#include <stdint.h>
#include <stdio.h>

#include <wolfssl/wolfcrypt/sha256.h>
#include "ca_bundle.h"

#ifndef WOLFSSL_SUCCESS
#define WOLFSSL_SUCCESS 1
#endif
#ifndef WOLFSSL_CBIO_ERR_GENERAL
#define WOLFSSL_CBIO_ERR_GENERAL -1
#endif
#ifndef WOLFSSL_CBIO_ERR_WANT_READ
#define WOLFSSL_CBIO_ERR_WANT_READ -2
#endif
#ifndef WOLFSSL_CBIO_ERR_WANT_WRITE
#define WOLFSSL_CBIO_ERR_WANT_WRITE -2
#endif

static WOLFSSL_CTX *tls_context;
static int tls_ready;

#define TLS_RNG_SEED_SIZE 32
static unsigned char tls_rng_state[TLS_RNG_SEED_SIZE];
static unsigned int tls_rng_counter;
static int tls_rng_ready;

/* wolfSSL uses XTIME for ASN.1/X.509 certificate validity dates. That must
 * be calendar time, not PSP uptime. Ask sceRtc for UTC explicitly (tz=0) and
 * convert through the SDK rather than libc time()/localtime().
 *
 * LowResTimer() and TimeNowInMilliseconds() below are USER_TICKS hooks for
 * elapsed-time calculations and intentionally remain monotonic. */
static int tls_clock_error_logged;

time_t links2_tls_time(time_t *timer)
{
    ScePspDateTime now;
    time_t epoch = (time_t)0;
    int result;

    result = sceRtcGetCurrentClock(&now, 0);
    if (result >= 0)
        result = sceRtcCheckValid(&now);
    if (result >= 0)
        result = sceRtcGetTime_t(&now, &epoch);

    if (result < 0) {
        if (!tls_clock_error_logged) {
            tls_clock_error_logged = 1;
            psp_diag_log("TLS_CLOCK", "PSP RTC read/conversion failed result=%d; XTIME returns epoch zero", result);
        }
        epoch = (time_t)0;
    }

    if (timer) *timer = epoch;
    return epoch;
}

unsigned int LowResTimer(void)
{
    return (unsigned int)(sceKernelGetSystemTimeWide() / 1000000ULL);
}

long long TimeNowInMilliseconds(void)
{
    return (long long)(sceKernelGetSystemTimeWide() / 1000ULL) + 1LL;
}

/* wolfSSL needs a seed source, but the PSP exposes no application
 * hardware RNG. Mix monotonic system time and a changing counter with SHA-256.
 * This intentionally small source is not cryptographically strong; it avoids
 * any controller ritual, persistent seed file, or startup delay. */
static int tls_rng_mix(void)
{
    struct {
        unsigned long long ticks;
        unsigned int counter;
        uintptr_t stack_address;
    } sample;
    wc_Sha256 sha;
    int result;

    memset(&sample, 0, sizeof(sample));
    sample.ticks = sceKernelGetSystemTimeWide();
    sample.counter = ++tls_rng_counter;
    sample.stack_address = (uintptr_t)&sample;

    result = wc_InitSha256(&sha);
    if (result != 0) return result;
    result = wc_Sha256Update(&sha, tls_rng_state, sizeof(tls_rng_state));
    if (result == 0)
        result = wc_Sha256Update(&sha, (const unsigned char *)&sample, sizeof(sample));
    if (result == 0)
        result = wc_Sha256Final(&sha, tls_rng_state);
    wc_Sha256Free(&sha);
    return result;
}

static int tls_rng_init(void)
{
    memset(tls_rng_state, 0, sizeof(tls_rng_state));
    tls_rng_counter = 0;
    tls_rng_ready = 1;
    /* One fast monotonic-time/counter mix is enough to initialize the DRBG. */
    if (tls_rng_mix() != 0) {
        tls_rng_ready = 0;
        memset(tls_rng_state, 0, sizeof(tls_rng_state));
        psp_diag_log("TLS_RNG", "SHA-256 seed mixer failed");
        return -1;
    }
    psp_diag_log("TLS_RNG", "automatic PSP seed initialized (not cryptographic entropy)");
    return 0;
}

/* Custom wolfSSL seed hook. wolfSSL's own Hash-DRBG expands this seed for TLS
 * randoms and ephemeral keys. Refresh state for every block so consecutive
 * requests do not reuse the same output. */
int links2_tls_seed(unsigned char *output, unsigned int size)
{
    if (!output && size) return -1;
    if (!tls_rng_ready) return -1;
    while (size) {
        unsigned int take = size < TLS_RNG_SEED_SIZE ? size : TLS_RNG_SEED_SIZE;
        if (tls_rng_mix() != 0) return -1;
        memcpy(output, tls_rng_state, take);
        output += take;
        size -= take;
    }
    return 0;
}

/* Require wolfSSL's complete peer-certificate verification result, including
 * notBefore/notAfter dates. XTIME is backed by sceRtc UTC wall-clock time;
 * only trust-anchor loading has its separate date exception in tls_load_roots.
 */
static int tls_verify_peer(int preverify_ok, WOLFSSL_X509_STORE_CTX *store)
{
    int verify_error;
    int verify_depth;

    if (preverify_ok) return 1;

    /* Do not dereference WOLFSSL_X509_STORE_CTX fields here. Its layout is
     * conditional on wolfSSL build options (OPENSSL_EXTRA, HAVE_EX_DATA, etc.)
     * and can differ between the library and an application translation unit.
     * The public accessors execute against the library's own layout. */
    verify_error = wolfSSL_X509_STORE_CTX_get_error(store);
    verify_depth = wolfSSL_X509_STORE_CTX_get_error_depth(store);

    psp_diag_log("TLS_VERIFY", "certificate verification rejected preverify=%d error=%d depth=%d",
        preverify_ok, verify_error, verify_depth);
    return 0;
}

static int tls_load_roots(WOLFSSL_CTX *ctx)
{
    FILE *bundle;
    unsigned char der[LINKS2_CA_MAX_CERT_SIZE];
    int loaded = 0;
    int i;
    long bundle_size;

    /* The public trust anchors live outside the executable. Read one DER
     * certificate at a time: wolfSSL parses it synchronously into the shared
     * context, so the temporary input buffer can be reused for the next root. */
    bundle = fopen("./.links/ca_bundle.der", "rb");
    if (!bundle) {
        psp_diag_log("TLS_CA", "cannot open .links/ca_bundle.der");
        return 0;
    }
    /* Do not retain a stdio read buffer for the lifetime of TLS. */
    setvbuf(bundle, NULL, _IONBF, 0);
    if (fseek(bundle, 0, SEEK_END) != 0) {
        psp_diag_log("TLS_CA", "cannot seek .links/ca_bundle.der");
        fclose(bundle);
        return 0;
    }
    bundle_size = ftell(bundle);
    if (bundle_size < 0 ||
        (unsigned long)bundle_size != (unsigned long)LINKS2_CA_BUNDLE_SIZE) {
        psp_diag_log("TLS_CA", "invalid .links/ca_bundle.der size expected=%u actual=%ld",
            (unsigned int)LINKS2_CA_BUNDLE_SIZE, bundle_size);
        fclose(bundle);
        return 0;
    }
    if (fseek(bundle, 0, SEEK_SET) != 0) {
        psp_diag_log("TLS_CA", "cannot rewind .links/ca_bundle.der");
        fclose(bundle);
        return 0;
    }

    for (i = 0; i < LINKS2_CA_COUNT; ++i) {
        unsigned int start = LINKS2_CA_OFFSETS[i];
        unsigned int end = LINKS2_CA_OFFSETS[i + 1];
        unsigned int der_len;
        int result;

        if (end <= start || end > (unsigned long)bundle_size ||
            end - start > sizeof(der)) {
            psp_diag_log("TLS_CA", "invalid root range index=%d start=%u end=%u",
                i, start, end);
            continue;
        }
        der_len = end - start;
        if (fseek(bundle, (long)start, SEEK_SET) != 0 ||
            fread(der, 1, der_len, bundle) != der_len) {
            psp_diag_log("TLS_CA", "cannot read root index=%d offset=%u length=%u",
                i, start, der_len);
            break;
        }
        /* A configured trust anchor is not a peer certificate in the
         * certification path. Permit loading its DER even if the anchor's
         * self-signed certificate validity window has elapsed; peer-chain
         * certificates are still checked against sceRtc by tls_verify_peer. */
        result = wolfSSL_CTX_load_verify_buffer_ex(ctx, der, (long)der_len,
            WOLFSSL_FILETYPE_ASN1, 0, WOLFSSL_LOAD_FLAG_DATE_ERR_OKAY);
        if (result == WOLFSSL_SUCCESS) loaded++;
        else psp_diag_log("TLS_CA", "root index=%d rejected wolfssl=%d", i, result);
    }
    memset(der, 0, sizeof(der));
    fclose(bundle);
    psp_diag_log("TLS_CA", "loaded=%d bundled=%d source=.links/ca_bundle.der",
        loaded, LINKS2_CA_COUNT);
    return loaded;
}

/* errno values that mean "not yet, try again" rather than "this connection is
 * dead".  Right after a nonblocking connect() the PSP/PPSSPP stack can report
 * ENOTCONN/EINPROGRESS/EALREADY for the first send()/recv(), and errno can be
 * 0 or stale when another thread has touched it, so none of these may be
 * turned into a hard SOCKET_ERROR (-308) that kills the handshake. */
static int tls_errno_is_transient(int error)
{
    return error == 0 || error == EAGAIN || error == EWOULDBLOCK ||
           error == EINTR || error == EINPROGRESS || error == EALREADY ||
           error == ENOTCONN || error == ENOBUFS || error == ENOMEM;
}

/* Consecutive "transient" results that are not plain EAGAIN.  A socket that
 * keeps returning ENOTCONN/ENOBUFS/0 is not going to make progress; after
 * this many in a row the I/O callback reports a hard error so the connection
 * is retried on a new socket instead of spinning until the 30-45 s timeout
 * (seen in the r4 log: 300+ handshake steps with no data).  The first few
 * occurrences are logged with both errno sources. */
#define TLS_TRANSIENT_LIMIT 40
static int tls_transient_run;
static int tls_transient_note(const char *dir, int fd, int error, int stack_errno)
{
    static unsigned int logged;
    tls_transient_run++;
    if (logged < 16) {
        logged++;
        psp_diag_log("TLS_ERR", "transient %s fd=%d errno=%d stack_errno=%d run=%d",
            dir, fd, error, stack_errno, tls_transient_run);
    }
    return tls_transient_run > TLS_TRANSIENT_LIMIT;
}

static int tls_io_recv(WOLFSSL *ssl, char *buffer, int length, void *context)
{
    int fd;
    int result;
    int error;
    (void)ssl;
    if (length <= 0) return 0;
    /* The callback context stores the descriptor value, not an int * into
     * connection state. c->sock1 can be reassigned by Links' scheduler while
     * a WOLFSSL session is still alive; retaining its address would silently
     * redirect TLS I/O to a different descriptor. A PSP fd fits in uintptr_t. */
    fd = (int)(uintptr_t)context;
    if (fd < 0) return WOLFSSL_CBIO_ERR_GENERAL;
    /* Use the same POSIX socket API family as socket(), connect(), select(),
     * and Links' read/write event loop. Mixing sceNetInet* calls with newlib
     * descriptors can produce EBADF on PSP even for a connected socket. */
    errno = 0;
    result = (int)recv(fd, buffer, (size_t)length, 0);
    if (result > 0) {
        tls_transient_run = 0;
        psp_network_diag_socket_success("tls-recv", fd, result);
        return result;
    }
    if (result == 0) return WOLFSSL_CBIO_ERR_CONN_CLOSE;
    error = errno;
    {
        int stack_errno = sceNetInetGetErrno();
        if (error == EAGAIN || error == EWOULDBLOCK || error == EINTR) {
            tls_transient_run = 0;
            return WOLFSSL_CBIO_ERR_WANT_READ;
        }
        if (error == 128 || stack_errno == 128 ||
            (!tls_errno_is_transient(error) && !tls_errno_is_transient(stack_errno)) ||
            error == ECONNRESET || error == ETIMEDOUT)
            psp_network_diag_socket_error("tls-recv", fd, result, error,
                stack_errno, length, NULL);
        if (error == ECONNRESET) return WOLFSSL_CBIO_ERR_CONN_RST;
        if (error == ETIMEDOUT) return WOLFSSL_CBIO_ERR_TIMEOUT;
        if (tls_errno_is_transient(error) || tls_errno_is_transient(stack_errno)) {
            if (!tls_transient_note("recv", fd, error, stack_errno))
                return WOLFSSL_CBIO_ERR_WANT_READ;
        }
        /* Not noisy: this is a real failure and its errno was the missing
         * piece when diagnosing first-connection handshake errors. */
        psp_diag_log("TLS_ERR", "recv fd=%d result=%d errno=%d stack_errno=%d", fd, result, error, stack_errno);
    }
    return WOLFSSL_CBIO_ERR_GENERAL;
}

static int tls_io_send(WOLFSSL *ssl, char *buffer, int length, void *context)
{
    int fd;
    int result;
    int error;
    (void)ssl;
    if (length <= 0) return 0;
    /* See tls_io_recv(): keep an immutable descriptor value in wolfSSL's
     * opaque callback context rather than a pointer to mutable c->sock1. */
    fd = (int)(uintptr_t)context;
    if (fd < 0) return WOLFSSL_CBIO_ERR_GENERAL;
    /* Keep wolfSSL I/O on the same descriptor/API namespace as Links. */
    errno = 0;
    result = (int)send(fd, buffer, (size_t)length, 0);
    if (result >= 0) {
        tls_transient_run = 0;
        if (result > 0) psp_network_diag_socket_success("tls-send", fd, result);
        return result;
    }
    error = errno;
    {
        int stack_errno = sceNetInetGetErrno();
        if (error == EAGAIN || error == EWOULDBLOCK || error == EINTR) {
            tls_transient_run = 0;
            return WOLFSSL_CBIO_ERR_WANT_WRITE;
        }
        if (error == 128 || stack_errno == 128 ||
            (!tls_errno_is_transient(error) && !tls_errno_is_transient(stack_errno)) ||
            error == EPIPE || error == ECONNRESET)
            psp_network_diag_socket_error("tls-send", fd, result, error,
                stack_errno, length, NULL);
        if (error == EPIPE || error == ECONNRESET) return WOLFSSL_CBIO_ERR_CONN_RST;
        if (tls_errno_is_transient(error) || tls_errno_is_transient(stack_errno)) {
            if (!tls_transient_note("send", fd, error, stack_errno))
                return WOLFSSL_CBIO_ERR_WANT_WRITE;
        }
        psp_diag_log("TLS_ERR", "send fd=%d result=%d errno=%d stack_errno=%d", fd, result, error, stack_errno);
    }
    return WOLFSSL_CBIO_ERR_GENERAL;
}

int psp_tls_init(void)
{
    int result;
    int roots;
    int free_before;
    int max_before;
    int free_after;
    int max_after;
    if (tls_ready) return 0;
    psp_diag_log("TLS_INIT", "wolfSSL PSP backend init begin");
    {
        ScePspDateTime rtc_now;
        time_t rtc_epoch = (time_t)0;
        int rtc_result = sceRtcGetCurrentClock(&rtc_now, 0);
        if (rtc_result >= 0) rtc_result = sceRtcCheckValid(&rtc_now);
        if (rtc_result >= 0) rtc_result = sceRtcGetTime_t(&rtc_now, &rtc_epoch);
        if (rtc_result >= 0) {
            psp_diag_log("TLS_CLOCK", "source=sceRtcGetCurrentClock timezone=UTC date=%04d-%02d-%02dT%02d:%02d:%02dZ epoch=%lld",
                rtc_now.year, rtc_now.month, rtc_now.day,
                rtc_now.hour, rtc_now.minute, rtc_now.second,
                (long long)rtc_epoch);
        } else {
            psp_diag_log("TLS_CLOCK", "source=sceRtcGetCurrentClock timezone=UTC unavailable result=%d; certificate date checks will fail closed",
                rtc_result);
        }
    }
    if (tls_rng_init() < 0) {
        psp_diag_log("TLS_INIT", "seed initialization failed; HTTPS disabled, HTTP remains available");
        return -1;
    }
    result = wolfSSL_Init();
    if (result != WOLFSSL_SUCCESS) {
        psp_diag_log("TLS_INIT", "wolfSSL_Init failed result=%d version=%s",
            result, wolfSSL_lib_version());
        return -1;
    }
    /* Allow TLS 1.3 and TLS 1.2, but never negotiate legacy TLS 1.1/1.0.
     * TLS 1.3 is preferred; 1.2 is retained for otherwise-modern sites whose
     * edge/CDN has not enabled TLS 1.3. */
    tls_context = wolfSSL_CTX_new(wolfTLS_client_method());
    if (!tls_context) {
        psp_diag_log("TLS_INIT", "wolfSSL_CTX_new failed");
        wolfSSL_Cleanup();
        return -1;
    }
    result = wolfSSL_CTX_SetMinVersion(tls_context, WOLFSSL_TLSV1_2);
    if (result != WOLFSSL_SUCCESS) {
        psp_diag_log("TLS_INIT", "cannot enforce TLS 1.2 minimum result=%d", result);
        wolfSSL_CTX_free(tls_context);
        tls_context = NULL;
        wolfSSL_Cleanup();
        return -1;
    }
    result = wolfSSL_CTX_set_cipher_list(tls_context,
        /* ChaCha first suits Allegrex; AES-128 and AES-256 are fallbacks for
         * endpoints with a narrower TLS 1.2/1.3 cipher policy. */
        "TLS13-CHACHA20-POLY1305-SHA256:TLS13-AES128-GCM-SHA256:"
        "TLS13-AES256-GCM-SHA384:"
        "ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-CHACHA20-POLY1305:"
        "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-RSA-AES128-GCM-SHA256:"
        "ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-RSA-AES256-GCM-SHA384");
    if (result != WOLFSSL_SUCCESS) {
        psp_diag_log("TLS_INIT", "cipher suite configuration failed result=%d", result);
        wolfSSL_CTX_free(tls_context);
        tls_context = NULL;
        wolfSSL_Cleanup();
        return -1;
    }
    free_before = sceKernelTotalFreeMemSize();
    max_before = sceKernelMaxFreeMemSize();
    roots = tls_load_roots(tls_context);
    free_after = sceKernelTotalFreeMemSize();
    max_after = sceKernelMaxFreeMemSize();
    psp_diag_log("TLS_MEMORY", "CA load roots=%d free_before=%d free_after=%d delta=%d max_before=%d max_after=%d",
        roots, free_before, free_after, free_before - free_after, max_before, max_after);
    if (roots <= 0) {
        psp_diag_log("TLS_INIT", "no CA roots could be loaded");
        wolfSSL_CTX_free(tls_context);
        tls_context = NULL;
        wolfSSL_Cleanup();
        return -1;
    }
    wolfSSL_CTX_set_verify(tls_context, WOLFSSL_VERIFY_PEER, tls_verify_peer);
    wolfSSL_CTX_SetIORecv(tls_context, tls_io_recv);
    wolfSSL_CTX_SetIOSend(tls_context, tls_io_send);
    {
        static int groups[2] = { WOLFSSL_ECC_X25519, WOLFSSL_ECC_SECP256R1 };
        result = wolfSSL_CTX_set_groups(tls_context, groups, 2);
        if (result != WOLFSSL_SUCCESS)
            psp_diag_log("TLS_INIT", "preferred groups unavailable result=%d", result);
    }
    tls_ready = 1;
    psp_diag_log("TLS_INIT", "ready wolfSSL=%s roots=%d free=%d max=%d",
        wolfSSL_lib_version(), roots,
        sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
    return 0;
}

SSL *psp_tls_new_client(const char *hostname, int socket_fd)
{
    WOLFSSL *ssl;
    struct in_addr literal;
    int result;

    if (!tls_ready || !tls_context || !tls_rng_ready || !hostname || !*hostname ||
        socket_fd < 0)
        return NULL;
    ssl = wolfSSL_new(tls_context);
    if (!ssl) {
        psp_diag_log("TLS", "wolfSSL_new failed host=%s", hostname);
        return NULL;
    }
    /* wolfSSL stores these opaque contexts for the lifetime of the session.
     * Encode the descriptor value itself; never retain a pointer to mutable
     * Links connection state. */
    wolfSSL_SetIOReadCtx(ssl, (void *)(uintptr_t)(unsigned int)socket_fd);
    wolfSSL_SetIOWriteCtx(ssl, (void *)(uintptr_t)(unsigned int)socket_fd);
    if (inet_aton(hostname, &literal)) {
        result = wolfSSL_check_ip_address(ssl, hostname);
    } else {
        result = wolfSSL_UseSNI(ssl, WOLFSSL_SNI_HOST_NAME, hostname,
            (unsigned short)strlen(hostname));
        if (result == WOLFSSL_SUCCESS)
            result = wolfSSL_check_domain_name(ssl, hostname);
    }
    if (result != WOLFSSL_SUCCESS) {
        psp_diag_log("TLS", "SNI/hostname verification setup failed host=%s result=%d", hostname, result);
        wolfSSL_free(ssl);
        return NULL;
    }
    /* Negotiate HTTP/1.1 explicitly. Links has no HTTP/2 framing layer;
     * ALPN prevents a server/CDN from selecting h2 and then interpreting
     * our HTTP/1.1 request bytes as the wrong application protocol. */
#ifdef HAVE_ALPN
    {
        static char http_alpn[] = "http/1.1";
        result = wolfSSL_UseALPN(ssl, http_alpn,
            (unsigned int)(sizeof(http_alpn) - 1), WOLFSSL_ALPN_CONTINUE_ON_MISMATCH);
        if (result != WOLFSSL_SUCCESS) {
            psp_diag_log("TLS", "HTTP/1.1 ALPN setup failed host=%s result=%d", hostname, result);
            wolfSSL_free(ssl);
            return NULL;
        }
    }
#endif
    /* Offer an X25519 key share up front.
     * P-256 remains in the context's supported-groups list as a fallback. */
    result = wolfSSL_UseKeyShare(ssl, WOLFSSL_ECC_X25519);
    if (result != WOLFSSL_SUCCESS)
        psp_diag_log("TLS", "X25519 key-share request unavailable result=%d; server may select P-256", result);
    psp_diag_log("TLS", "session created host=%s fd=%d", hostname, socket_fd);
    return ssl;
}

void psp_tls_finish(void)
{
    if (tls_context) {
        wolfSSL_CTX_free(tls_context);
        tls_context = NULL;
    }
    if (tls_rng_ready) {
        memset(tls_rng_state, 0, sizeof(tls_rng_state));
        tls_rng_ready = 0;
    }
    if (tls_ready) wolfSSL_Cleanup();
    tls_ready = 0;
}
