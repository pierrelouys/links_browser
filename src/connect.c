/* connect.c
 * (c) 2002 Mikulas Patocka
 * This file is a part of the Links program, released under GPL.
 */

#include "links.h"
#ifdef PSP
#include "psp_diag.h"
#include "psp_perf.h"
#include "psp_net_compat.h"
#ifdef PSP
#include <pspnet_inet.h>
#endif
#define PSP_NET_LOG(...) do { psp_diag_log("NET", __VA_ARGS__); } while (0)
#else
#define PSP_NET_LOG(...) do { } while (0)
#endif

/*
#define LOG_TRANSFER	"/tmp/log"
*/

/* prototypes */
void ssl_want_read(struct connection *);
void write_select(struct connection *);
void read_select(struct connection *);


#ifdef LOG_TRANSFER
void log_data(unsigned char *data, int len)
{
	static int hlaseno = 0;
	int fd;
	if (!hlaseno) {
		printf("\n\e[1mWARNING -- LOGGING NETWORK TRANSFERS !!!\e[0m%c\n", 7);
		fflush(stdout);
		sleep(1);
		hlaseno = 1;
	}
	if ((fd = open(LOG_TRANSFER, O_WRONLY | O_APPEND | O_CREAT, 0622)) != -1) {
		set_bin(fd);
		write(fd, data, len);
		close(fd);
	}
}

#else
#define log_data(x, y)
#endif

void exception(struct connection *c)
{
	setcstate(c, S_EXCEPT);
	retry_connection(c);
}

void close_socket(int *s)
{
	if (*s == -1) return;
	close(*s);
	set_handlers(*s, NULL, NULL, NULL, NULL);
#ifdef PSP
	psp_network_diag_socket_close(*s);
#endif
	*s = -1;
}

void connected(struct connection *);

struct conn_info {
	void (*func)(struct connection *);
	struct sockaddr_in sa;
	ip__address addr;
	int port;
	int *sock;
};

void dns_found(struct connection *, int);

void make_connection(struct connection *c, int port, int *sock, void (*func)(struct connection *))
{
	int as;
	unsigned char *host;
	struct conn_info *b;
	if (!(host = get_host_name(c->url))) {
		PSP_NET_LOG("[Links2 NET] URL host parse failed url=%s\n", c->url);
		setcstate(c, S_INTERNAL);
		abort_connection(c);
		return;
	}
	PSP_NET_LOG("[Links2 NET] begin url=%s host=%s port=%d\n",
		c->url, host, port);
#ifdef PSP
	c->psp_net_started_us = psp_diag_time_us();
	c->psp_net_last_progress_us = c->psp_net_started_us;
	c->psp_net_dns_done_us = 0;
	c->psp_net_last_diag_us = 0;
	c->psp_net_stage = 1;
	c->psp_net_dns_ok = 0;
	c->psp_net_tcp_ok = 0;
	c->psp_net_tcp_attempted = 0;
	c->psp_net_connect_error = 0;
	c->psp_net_failure_logged = 0;
#endif
	b = mem_alloc(sizeof(struct conn_info));
	b->func = func;
	b->sock = sock;
	b->port = port;
	c->buffer = b;
	log_data("\nCONNECTION: ", 13);
	log_data(host, strlen(host));
	log_data("\n", 1);
	if (c->no_cache >= NC_RELOAD) as = find_host_no_cache(host, &b->addr, &c->dnsquery, (void(*)(void *, int))dns_found, c);
	else as = find_host(host, &b->addr, &c->dnsquery, (void(*)(void *, int))dns_found, c);
	mem_free(host);
	if (as) setcstate(c, S_DNS);
}

int get_pasv_socket(struct connection *c, int cc, int *sock, unsigned char *port)
{
	int s;
	struct sockaddr_in sa;
	struct sockaddr_in sb;
	int len = sizeof(sa);
	memset(&sa, 0, sizeof sa);
	memset(&sb, 0, sizeof sb);
	if (getsockname(cc, (struct sockaddr *)&sa, &len)) {
		e:
#ifdef PSP
		PSP_NET_LOG("[Links2 NET] passive socket setup failed errno=%d url=%s\n", errno, c->url);
#endif
		setcstate(c, -errno);
		retry_connection(c);
		return -1;
	}
	if ((s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)) == -1) goto e;
	*sock = s;
	fcntl(s, F_SETFL, O_NONBLOCK);
	memcpy(&sb, &sa, sizeof(struct sockaddr_in));
	sb.sin_port = 0;
	if (bind(s, (struct sockaddr *)&sb, sizeof sb)) goto e;
	len = sizeof(sa);
	if (getsockname(s, (struct sockaddr *)&sa, &len)) goto e;
	if (listen(s, 1)) goto e;
	memcpy(port, &sa.sin_addr.s_addr, 4);
	memcpy(port + 4, &sa.sin_port, 2);
	return 0;
}

#ifdef HAVE_SSL
#ifdef PSP
/* wolfSSL's I/O callbacks use nonblocking sockets, but a complete TLS
 * handshake can still spend hundreds of milliseconds in certificate and
 * public-key processing on the PSP CPU. Run one complete handshake on a
 * lower-priority worker and return its result to Links' event loop by timer.
 * Only one handshake runs at once; the worker never touches fd handlers or
 * browser data structures. */
#include <pspkernel.h>

struct psp_tls_handshake_job {
    struct connection *connection;
    SSL *ssl;
    int fd;
    int result;
    int error;
    volatile int done;
    int cancelled;
    int close_socket;
    SceUID thread;
    int timer_id;
    unsigned long started_us;
};

struct psp_tls_deferred_free {
    SSL *ssl;
    struct psp_tls_deferred_free *next;
};

static struct psp_tls_handshake_job *psp_tls_worker_active;
static struct psp_tls_deferred_free *psp_tls_deferred_frees;
static void psp_ssl_handshake_step(struct connection *c);
static void psp_ssl_begin(struct connection *c);
static void psp_ssl_begin_retry(void *data);

/* One persistent worker thread is created at startup and reused for every
 * handshake step.  The earlier design created and deleted a 48 KiB thread for
 * each WANT_READ round trip; once the user-memory tail below the heap became
 * fragmented, sceKernelCreateThread() failed with 0x80020190 (no memory) and
 * every later HTTPS request was aborted.  A persistent thread cannot fail that
 * way after startup, and costs one semaphore signal per step instead. */
#define PSP_TLS_WORKER_STACK (256 * 1024)
/* Stack high-water instrumentation: when the worker starts it paints its unused
 * stack with PSP_TLS_STACK_FILL; after every job it scans for the first byte
 * that is no longer painted. PSP_TLS_STACK_MARGIN bytes at the bottom are left
 * unpainted (the exact stack base is not known), so a scan that reaches the
 * lowest painted byte means the stack is overflowing, not just "nearly full". */
#define PSP_TLS_STACK_FILL 0xA5
#define PSP_TLS_STACK_MARGIN 1024
#define PSP_TLS_STACK_ENTRY_GAP 512
static unsigned char *psp_tls_stack_low;
static unsigned char *psp_tls_stack_high;
static unsigned int psp_tls_stack_peak;

static void psp_tls_stack_paint(void)
{
    volatile unsigned char marker = 0;
    unsigned char *sp = (unsigned char *)&marker;
    psp_tls_stack_high = (unsigned char *)((unsigned int)(sp - PSP_TLS_STACK_ENTRY_GAP) & ~15u);
    psp_tls_stack_low = sp - PSP_TLS_WORKER_STACK + PSP_TLS_STACK_MARGIN;
    memset(psp_tls_stack_low, PSP_TLS_STACK_FILL,
        (size_t)(psp_tls_stack_high - psp_tls_stack_low));
}

static void psp_tls_stack_report(int result, int error)
{
    unsigned char *p = psp_tls_stack_low;
    unsigned int used, painted;
    if (!p) return;
    while (p < psp_tls_stack_high && *p == PSP_TLS_STACK_FILL) p++;
    painted = (unsigned int)(psp_tls_stack_high - psp_tls_stack_low);
    used = (unsigned int)(psp_tls_stack_high - p) + PSP_TLS_STACK_ENTRY_GAP;
    if (p == psp_tls_stack_low)
        psp_diag_log("TLS_STACK", "OVERFLOW stack=%d painted=%u used>=%u job_result=%d job_error=%d",
            PSP_TLS_WORKER_STACK, painted, used, result, error);
    else if (psp_tls_stack_peak == 0 || used >= psp_tls_stack_peak + 1024) {
        psp_diag_log("TLS_STACK", "peak=%u of %d bytes (free %u) job_result=%d job_error=%d",
            used, PSP_TLS_WORKER_STACK, painted - (used - PSP_TLS_STACK_ENTRY_GAP),
            result, error);
    }
    if (used > psp_tls_stack_peak) psp_tls_stack_peak = used;
}
static SceUID psp_tls_thread = -1;
static SceUID psp_tls_sema = -1;
static volatile int psp_tls_quit;
static struct psp_tls_handshake_job * volatile psp_tls_pending_job;

static int psp_tls_handshake_worker(SceSize args, void *argp)
{
    struct psp_tls_handshake_job *job;
    (void)args;
    (void)argp;
    PSP_PERF_REGISTER_TLS();
    psp_tls_stack_paint();
    for (;;) {
        if (sceKernelWaitSema(psp_tls_sema, 1, NULL) < 0) break;
        if (psp_tls_quit) break;
        job = psp_tls_pending_job;
        if (!job) continue;
        if (!job->ssl) {
            job->result = -1;
            job->error = -1;
        } else {
            /* The worker uses only job-owned SSL/fd state. Cancellation can
             * therefore detach the browser connection without leaving a
             * worker-side connection pointer. */
            job->result = wolfSSL_connect(job->ssl);
            job->error = job->result == WOLFSSL_SUCCESS ? 0 :
                wolfSSL_get_error(job->ssl, job->result);
        }
        psp_tls_stack_report(job->result, job->error);
        /* The main thread polls done before consuming result/error. */
        job->done = 1;
    }
    return 0;
}

/* Called once from the EBOOT main thread, before the heap is under pressure.
 * Also retried lazily from the handshake path if the first attempt failed. */
int psp_tls_worker_init(void)
{
    int start_result;
    if (psp_tls_thread >= 0) return 0;
    psp_tls_quit = 0;
    if (psp_tls_sema < 0) {
        psp_tls_sema = sceKernelCreateSema("Links2TLSJob", 0, 0, 1, NULL);
        if (psp_tls_sema < 0) {
            psp_diag_log("TLS_WORKER", "CreateSema failed result=%08X",
                (unsigned int)psp_tls_sema);
            psp_tls_sema = -1;
            return -1;
        }
    }
    psp_tls_thread = sceKernelCreateThread("Links2TLS", psp_tls_handshake_worker,
        48, PSP_TLS_WORKER_STACK, PSP_THREAD_ATTR_USER, NULL);
    if (psp_tls_thread < 0) {
        psp_diag_log("TLS_WORKER", "persistent CreateThread failed result=%08X free=%d max=%d",
            (unsigned int)psp_tls_thread, (int)sceKernelTotalFreeMemSize(),
            (int)sceKernelMaxFreeMemSize());
        psp_tls_thread = -1;
        return -1;
    }
    start_result = sceKernelStartThread(psp_tls_thread, 0, NULL);
    if (start_result < 0) {
        psp_diag_log("TLS_WORKER", "persistent StartThread failed result=%08X",
            (unsigned int)start_result);
        sceKernelDeleteThread(psp_tls_thread);
        psp_tls_thread = -1;
        return -1;
    }
    psp_diag_log("TLS_WORKER", "persistent worker started uid=%d stack=%d",
        (int)psp_tls_thread, PSP_TLS_WORKER_STACK);
    return 0;
}

void psp_tls_worker_shutdown(void)
{
    if (psp_tls_thread < 0) return;
    psp_tls_quit = 1;
    sceKernelSignalSema(psp_tls_sema, 1);
    sceKernelWaitThreadEnd(psp_tls_thread, NULL);
    sceKernelDeleteThread(psp_tls_thread);
    psp_tls_thread = -1;
}

/* Map wolfSSL error numbers (wolfssl/error-ssl.h) to specific UI states so the
 * error dialog says what actually went wrong instead of just "SSL error". */
static int psp_tls_error_state(int error)
{
    switch (error) {
    case -322: return S_SSL_CERT_NAME;		/* DOMAIN_NAME_MISMATCH */
    case -188: case -155: case -140: return S_SSL_CERT_UNTRUSTED;	/* NO_SIGNER / SIG_CONFIRM / unknown CA */
    case -150: case -151: return S_SSL_CERT_DATE;	/* BEFORE/AFTER_DATE */
    case -326: case -261: case -170: case -171: return S_SSL_PROTOCOL;	/* VERSION / no common suite */
    case -308: case -397: case -1: return S_SSL_PEER_CLOSED;	/* socket/closed by peer */
    default: return S_SSL_ERROR;
    }
}

static void psp_ssl_handshake_result(struct connection *c,
    struct conn_info *b, int fd, int result, int error)
{
    if (result == WOLFSSL_SUCCESS) {
        c->psp_net_stage = 4;
        c->psp_net_last_progress_us = psp_diag_time_us();
        psp_diag_log("TLS_HANDSHAKE", "success host=%s version=%s cipher=%s fd=%d",
            c->url, wolfSSL_get_version(c->ssl), wolfSSL_get_cipher(c->ssl), fd);
#ifdef HAVE_ALPN
        {
            char *protocol = NULL;
            unsigned short protocol_len = 0;
            if (wolfSSL_ALPN_GetProtocol(c->ssl, &protocol, &protocol_len) == WOLFSSL_SUCCESS &&
                protocol && protocol_len) {
                psp_diag_log("TLS_ALPN", "selected=%.*s fd=%d", (int)protocol_len, protocol, fd);
            } else {
                psp_diag_log("TLS_ALPN", "no ALPN selection; HTTP/1.1 fallback fd=%d", fd);
            }
        }
#endif
        c->buffer = NULL;
        b->func(c);
        mem_free(b);
        return;
    }
    if (error == WOLFSSL_ERROR_WANT_READ) {
        psp_diag_log("TLS_HANDSHAKE", "pending WANT_READ fd=%d wolfssl_error=%d", fd, error);
        setcstate(c, S_SSL_NEG);
        set_handlers(fd, (void (*)(void *))psp_ssl_handshake_step, NULL, NULL, c);
        return;
    }
    if (error == WOLFSSL_ERROR_WANT_WRITE) {
        psp_diag_log("TLS_HANDSHAKE", "pending WANT_WRITE fd=%d wolfssl_error=%d", fd, error);
        setcstate(c, S_SSL_NEG);
        set_handlers(fd, NULL, (void (*)(void *))psp_ssl_handshake_step, NULL, c);
        return;
    }
    psp_diag_log("TLS_HANDSHAKE", "failed host=%s fd=%d result=%d wolfssl_error=%d",
        c->url, fd, result, error);
    setcstate(c, psp_tls_error_state(error));
    /* A socket-level failure (SOCKET_ERROR_E -308, CONN_RST/CLOSE) is usually
     * transient right after connect.  Reconnect with a fresh socket and SSL
     * object through the normal retry path (bounded by max_tries) instead of
     * showing an error for the first attempt of a page. */
    if (error == -308 || error == -397 || error == -1) {
        retry_connection(c);
        return;
    }
    abort_connection(c);
}

static void psp_tls_drain_deferred_frees(void)
{
    struct psp_tls_deferred_free *item;
    if (psp_tls_worker_active) return;
    while (psp_tls_deferred_frees) {
        item = psp_tls_deferred_frees;
        psp_tls_deferred_frees = item->next;
        SSL_free(item->ssl);
        mem_free(item);
    }
}

/* Release a connection's SSL object without ever entering SINGLE_THREADED
 * wolfSSL concurrently with the handshake worker. Other connections' SSL
 * objects are queued for freeing at the next worker-completion poll. */
void psp_ssl_free_detached(SSL *ssl)
{
    struct psp_tls_deferred_free *item;
    if (!ssl || ssl == (SSL *)-1) return;
    if (!psp_tls_worker_active) {
        SSL_free(ssl);
        return;
    }
    item = mem_alloc(sizeof(*item));
    item->ssl = ssl;
    item->next = psp_tls_deferred_frees;
    psp_tls_deferred_frees = item;
    psp_diag_log("TLS_WORKER", "deferred SSL_free while worker owns wolfSSL");
}

void psp_ssl_connection_free(struct connection *c)
{
    SSL *ssl;
    if (!c || !c->ssl) return;
    if (c->ssl == (SSL *)-1) {
        c->ssl = NULL;
        return;
    }
    ssl = c->ssl;
    c->ssl = NULL;
    psp_ssl_free_detached(ssl);
}

static void psp_ssl_handshake_poll(void *data)
{
    struct psp_tls_handshake_job *job = (struct psp_tls_handshake_job *)data;
    struct connection *c;
    struct conn_info *b;
    int fd = -1, result, error;
    unsigned long elapsed;
    if (!job) return;
    job->timer_id = -1;
    if (!job->done) {
        job->timer_id = install_timer(5, psp_ssl_handshake_poll, job);
        return;
    }

    c = job->connection;
    elapsed = psp_diag_time_us() - job->started_us;
    fd = job->fd;
    /* done is written last by the worker, after result/error. */
    result = job->result;
    error = job->error;
    if (psp_tls_worker_active == job) psp_tls_worker_active = NULL;
    if (job->cancelled || !c) {
        psp_diag_log("TLS_WORKER", "cancelled fd=%d duration_us=%lu; releasing detached SSL/socket",
            job->fd, elapsed);
        if (job->close_socket) close_socket(&job->fd);
        if (job->ssl) SSL_free(job->ssl);
        mem_free(job);
        psp_tls_drain_deferred_frees();
        return;
    }
    if (c->psp_tls_job == job) c->psp_tls_job = NULL;
    psp_diag_log("TLS_WORKER", "completed fd=%d duration_us=%lu result=%d wolfssl_error=%d",
        job->fd, elapsed, result, error);
    mem_free(job);
    psp_tls_drain_deferred_frees();

    if (!(b = (struct conn_info *)c->buffer) || !b->sock ||
        !c->ssl || c->ssl == (SSL *)-1) {
        psp_diag_log("TLS_HANDSHAKE", "connection state disappeared after worker fd=%d", fd);
        if (c) {
            setcstate(c, S_SSL_ERROR);
            abort_connection(c);
        }
        return;
    }
    fd = *b->sock;
    psp_ssl_handshake_result(c, b, fd, result, error);
}

static void psp_ssl_handshake_retry(void *data)
{
    struct connection *c = (struct connection *)data;
    if (!c) return;
    c->psp_tls_retry_timer = -1;
    psp_ssl_handshake_step(c);
}

/* Detach an in-flight handshake without blocking the browser event loop.
 * The worker owns its SSL pointer and socket until its poll callback observes
 * completion; it no longer dereferences the connection after cancellation. */
void psp_ssl_handshake_cancel(struct connection *c)
{
    struct psp_tls_handshake_job *job;
    if (!c) return;
    if (c->psp_tls_retry_timer >= 0) {
        kill_timer(c->psp_tls_retry_timer);
        c->psp_tls_retry_timer = -1;
    }
    job = (struct psp_tls_handshake_job *)c->psp_tls_job;
    if (!job) return;
    c->psp_tls_job = NULL;
    job->cancelled = 1;
    job->connection = NULL;
    job->close_socket = 1;
    if (c->sock1 == job->fd) c->sock1 = -1;
    if (c->sock2 == job->fd) c->sock2 = -1;
    /* Transfer SSL ownership to the job; its completion poll will free it. */
    c->ssl = NULL;
    psp_diag_log("TLS_WORKER", "cancellation detached fd=%d; cleanup deferred until worker exits",
        job->fd);
}

static int psp_ssl_start_handshake_worker(struct connection *c, int fd)
{
    struct psp_tls_handshake_job *job;
    if (psp_tls_thread < 0 && psp_tls_worker_init() < 0) return 0;
    job = mem_calloc(sizeof(*job));
    job->connection = c;
    job->ssl = c->ssl;
    job->fd = fd;
    job->thread = psp_tls_thread;
    job->timer_id = -1;
    job->started_us = psp_diag_time_us();
    c->psp_tls_job = job;
    psp_tls_worker_active = job;
    psp_tls_pending_job = job;
    setcstate(c, S_SSL_NEG);
    if (sceKernelSignalSema(psp_tls_sema, 1) < 0) {
        psp_diag_log("TLS_WORKER", "SignalSema failed fd=%d", fd);
        c->psp_tls_job = NULL;
        psp_tls_worker_active = NULL;
        psp_tls_pending_job = NULL;
        mem_free(job);
        return 0;
    }
    job->timer_id = install_timer(5, psp_ssl_handshake_poll, job);
    return 1;
}

static void psp_ssl_handshake_step(struct connection *c)
{
    struct conn_info *b = (struct conn_info *)c->buffer;
    int fd;
    if (!b || !b->sock || !c->ssl || c->ssl == (SSL *)-1) {
        psp_diag_log("TLS_HANDSHAKE", "invalid handshake state c=%p ssl=%p buffer=%p",
            c, c ? c->ssl : NULL, c ? c->buffer : NULL);
        setcstate(c, S_SSL_ERROR);
        abort_connection(c);
        return;
    }
    fd = *b->sock;
    if (c->psp_tls_job) return;
    set_handlers(fd, NULL, NULL, NULL, NULL);

    /* wolfSSL uses process-global PSP RNG state in this build. Keep handshake
     * crypto serialized while allowing the browser event loop to run. */
    if (psp_tls_worker_active) {
        setcstate(c, S_SSL_NEG);
        if (c->psp_tls_retry_timer < 0)
            c->psp_tls_retry_timer = install_timer(10, psp_ssl_handshake_retry, c);
        return;
    }
    if (psp_ssl_start_handshake_worker(c, fd)) return;

    /* The worker thread could not be created or signalled.  Rather than
     * failing every HTTPS page, run this handshake step on the browser
     * thread.  It may stall the UI for a few hundred ms but the page loads. */
    psp_diag_log("TLS_WORKER", "worker unavailable; running handshake step inline fd=%d", fd);
    {
        struct conn_info *ib = (struct conn_info *)c->buffer;
        int result = wolfSSL_connect(c->ssl);
        int error = result == WOLFSSL_SUCCESS ? 0 : wolfSSL_get_error(c->ssl, result);
        psp_ssl_handshake_result(c, ib, fd, result, error);
    }
}

static void psp_ssl_begin_retry(void *data)
{
    struct connection *c = (struct connection *)data;
    if (!c) return;
    c->psp_tls_retry_timer = -1;
    psp_ssl_begin(c);
}

static void psp_ssl_begin(struct connection *c)
{
    struct conn_info *b = (struct conn_info *)c->buffer;
    unsigned char *host;
    c->psp_net_stage = 3;
    if (!b || !b->sock) {
        psp_diag_log("TLS_HANDSHAKE", "cannot start without connection info");
        setcstate(c, S_SSL_ERROR);
        abort_connection(c);
        return;
    }
    /* wolfSSL_new() can touch the PSP backend's shared RNG seed state. Do
     * not create another session while the worker is inside wolfSSL_connect;
     * retry from the main loop after the in-flight handshake completes. */
    if (psp_tls_worker_active) {
        setcstate(c, S_SSL_NEG);
        if (c->psp_tls_retry_timer < 0)
            c->psp_tls_retry_timer = install_timer(10, psp_ssl_begin_retry, c);
        return;
    }
    if (c->ssl == (SSL *)-1) {
        host = get_host_name(c->url);
        if (!host) {
            psp_diag_log("TLS_HANDSHAKE", "cannot extract hostname url=%s", c->url);
            setcstate(c, S_SSL_ERROR);
            abort_connection(c);
            return;
        }
        c->ssl = getSSL((const char *)host, *b->sock);
        mem_free(host);
        if (!c->ssl) {
            psp_diag_log("TLS_HANDSHAKE", "wolfSSL session creation failed url=%s fd=%d",
                c->url, *b->sock);
            setcstate(c, S_SSL_ERROR);
            abort_connection(c);
            return;
        }
    }
    psp_ssl_handshake_step(c);
}

static void psp_tls_read_retry(void *data)
{
    struct connection *c = (struct connection *)data;
    if (!c) return;
    c->psp_tls_retry_timer = -1;
    read_select(c);
}

static void psp_tls_write_retry(void *data)
{
    struct connection *c = (struct connection *)data;
    if (!c) return;
    c->psp_tls_retry_timer = -1;
    write_select(c);
}

void ssl_want_read(struct connection *c)
{
    psp_ssl_handshake_step(c);
}
#else
void ssl_want_read(struct connection *c)
{
    int sslerror;
    struct conn_info *b = c->buffer;
    sslerror = SSL_get_error(c->ssl, SSL_connect(c->ssl));
    switch (sslerror) {
        case SSL_ERROR_NONE:
            c->buffer = NULL;
            b->func(c);
            mem_free(b);
            return;
        case SSL_ERROR_WANT_READ:
            break;
        default:
            c->no_tsl++;
            setcstate(c, S_SSL_ERROR);
            retry_connection(c);
    }
}
#endif
#endif

void dns_found(struct connection *c, int state)
{
	int s;
	struct conn_info *b = c->buffer;
	PSP_NET_LOG("[Links2 NET] DNS callback state=%d url=%s addr=%u.%u.%u.%u raw=%08X port=%d\n",
		state, c->url,
		((unsigned char *)&b->addr)[0], ((unsigned char *)&b->addr)[1],
		((unsigned char *)&b->addr)[2], ((unsigned char *)&b->addr)[3],
		(unsigned int)b->addr, b->port);
	if (state) {
#ifdef PSP
		c->psp_net_stage = 1;
		c->psp_net_last_progress_us = psp_diag_time_us();
#endif
		setcstate(c, S_NO_DNS);
		abort_connection(c);
		return;
	}
	/* Never pass INADDR_ANY to connect() for a hostname lookup.  This
	 * catches bogus resolver success before allocating a socket and avoids
	 * converting a DNS failure into the misleading EAGAIN page error.
	 */
	if (b->addr == 0) {
		PSP_NET_LOG("[Links2 NET] refusing DNS result 0.0.0.0 url=%s; abort before socket\n",
			c->url);
		setcstate(c, S_NO_DNS);
		abort_connection(c);
		return;
	}
#ifdef PSP
	c->psp_net_dns_ok = 1;
	c->psp_net_dns_done_us = psp_diag_time_us();
	c->psp_net_last_progress_us = c->psp_net_dns_done_us;
	c->psp_net_stage = 2;
#endif
	if ((s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)) == -1) {
		int saved_errno = errno;
		PSP_NET_LOG("[Links2 NET] socket failed errno=%d (%s) url=%s\n",
			saved_errno, strerror(saved_errno), c->url);
		setcstate(c, -saved_errno);
		retry_connection(c);
		return;
	}
	*b->sock = s;
	PSP_NET_LOG("[Links2 NET] socket created fd=%d url=%s\n", s, c->url);
#ifdef PSP
	psp_network_diag_socket_open(s, (const char *)c->url);
	psp_network_diag_socket_target(s, (unsigned int)b->addr, b->port,
		(const char *)c->url);
#endif
	{
		int flags;
		int nonblock_result;
#ifdef PSP
		int nonblock_errno = 0;
#endif
		errno = 0;
		flags = fcntl(s, F_GETFL, 0);
		if (flags < 0) {
			nonblock_result = -1;
#ifdef PSP
			nonblock_errno = errno;
#endif
		} else {
			errno = 0;
			nonblock_result = fcntl(s, F_SETFL, flags | O_NONBLOCK);
#ifdef PSP
			if (nonblock_result < 0) nonblock_errno = errno;
#endif
		}
#ifdef PSP
		PSP_NET_LOG("[Links2 NET] nonblock setup fd=%d flags=%d result=%d errno=%d url=%s\n",
			s, flags, nonblock_result, nonblock_errno, c->url);
		/* A socket left in blocking mode would make connect()/recv() freeze the
		 * whole browser, so a failed fcntl() (ENOMEM/ENOBUFS under network buffer
		 * pressure in the log) must fail this attempt instead of being ignored. */
		if (nonblock_result < 0) {
			psp_network_diag_socket_error("fcntl-nonblock", s, nonblock_result,
				nonblock_errno, sceNetInetGetErrno(), 0, (const char *)c->url);
			setcstate(c, nonblock_errno > 0 ? -nonblock_errno : -ENOBUFS);
			retry_connection(c);
			return;
		}
#else
		(void)nonblock_result;
#endif
	}
	memset(&b->sa, 0, sizeof(struct sockaddr_in));
	b->sa.sin_family = PF_INET;
	b->sa.sin_addr.s_addr = b->addr;
	b->sa.sin_port = htons(b->port);
#ifdef PSP
	c->psp_net_tcp_attempted = 1;
#endif
	if (connect(s, (struct sockaddr *)&b->sa, sizeof b->sa)) {
		int connect_errno = errno;
		int connect_pending = (connect_errno == EALREADY ||
			connect_errno == EINPROGRESS);
#ifdef PSP
		connect_pending = links2_psp_connect_is_pending(connect_errno);
#endif
		PSP_NET_LOG("[Links2 NET] connect result=-1 errno=%d (%s) pending=%d fd=%d url=%s\n",
			connect_errno, strerror(connect_errno), connect_pending, s, c->url);
		if (!connect_pending) {
#ifdef PSP
			c->psp_net_connect_error = connect_errno;
			psp_network_diag_socket_error("connect", s, -1, connect_errno,
				sceNetInetGetErrno(), 0, (const char *)c->url);
#endif
			setcstate(c, -connect_errno);
			retry_connection(c);
			return;
		}
		setcstate(c, S_CONN);
		/* A pending TCP connect completes as writable. Check SO_ERROR in
		 * connected(); exception readiness is for out-of-band data and is not
		 * needed here. Registering both can also dispatch twice in this loop,
		 * which uses a snapshot of the fd sets for the current select pass.
		 */
		set_handlers(s, NULL, (void(*)(void *))connected, NULL, c);
		PSP_NET_LOG("[Links2 NET] connect pending; waiting for completion fd=%d errno=%d url=%s\n",
			s, connect_errno, c->url);
	} else {
#ifdef PSP
		c->psp_net_tcp_ok = 1;
		psp_network_diag_socket_probe("tcp-connect-immediate", s, (const char *)c->url);
		c->psp_net_last_progress_us = psp_diag_time_us();
#ifdef HAVE_SSL
		c->psp_net_stage = c->ssl ? 3 : 4;
#else
		c->psp_net_stage = 4;
#endif
#endif
#ifdef HAVE_SSL
		if (c->ssl) {
#ifdef PSP
			psp_ssl_begin(c);
			return;
#else
			int sslerror;
			c->ssl = getSSL();
			SSL_set_fd(c->ssl, s);
			sslerror = SSL_get_error(c->ssl, SSL_connect(c->ssl));
			if (sslerror == SSL_ERROR_WANT_READ) {
				setcstate(c, S_SSL_NEG);
				set_handlers(s, (void(*)(void *))ssl_want_read, NULL,
					(void(*)(void *))exception, c);
				return;
			}
			if (sslerror != SSL_ERROR_NONE) {
				setcstate(c, S_SSL_ERROR);
				retry_connection(c);
				return;
			}
#endif
		}
#endif
		c->buffer = NULL;
		b->func(c);
		mem_free(b);
	}
}

void connected(struct connection *c)
{
	struct conn_info *b = c->buffer;
	void (*func)(struct connection *) = b->func;
	int err = 0;
	int len = sizeof(int);
	int fd = *b->sock;
	/* select() may report the same completion in both write and exception
	 * sets.  Consume the notification once before inspecting SO_ERROR.
	 */
	set_handlers(fd, NULL, NULL, NULL, NULL);
	PSP_NET_LOG("[Links2 NET] connect completion event fd=%d url=%s\n", fd, c->url);
	/*if (!connect(*b->sock, (struct sockaddr *)&b->sa, sizeof b->sa) || errno == EISCONN) {
		mem_free(b);
		func(c);
		return;
	}
	mem_free(b);
	setcstate(c, -errno);*/
	if (getsockopt(*b->sock, SOL_SOCKET, SO_ERROR, (void *)&err, &len)) {
		int so_errno = errno;
		PSP_NET_LOG("[Links2 NET] getsockopt(SO_ERROR) failed errno=%d (%s) fd=%d url=%s\n",
			so_errno, strerror(so_errno), *b->sock, c->url);
		if (so_errno == EAGAIN || so_errno == EWOULDBLOCK || so_errno == EINTR) {
			/* The writable notification was early or interrupted.  Keep the
			 * connection state and wait for another readiness notification.
			 */
			set_handlers(fd, NULL, (void(*)(void *))connected, NULL, c);
			return;
		}
		err = so_errno ? so_errno : S_STATE;
	} else {
#ifdef PSP
		unsigned int raw_so_error = (unsigned int)err;
		err = links2_psp_normalize_so_error(err);
		PSP_NET_LOG("[Links2 NET] getsockopt(SO_ERROR) fd=%d raw=%08X normalized=%d url=%s\n",
			fd, raw_so_error, err, c->url);
#else
		if (err >= 10000 && err < 11000) err -= 10000;	/* EMX */
#endif
	}
#ifdef PSP
	if (err == 0) {
		/* The select layer now reports real readiness (descriptors are
		 * translated to native socket ids), so a writable socket normally is
		 * connected.  Some stacks can still report writability with SO_ERROR 0
		 * a moment before the handshake completes, and sending on such a
		 * socket fails with ENOTCONN.  getpeername() is the authoritative
		 * check: it fails with ENOTCONN until the connection is established.
		 * Waiting is capped so this can never hang a connection. */
		struct sockaddr_in probe_peer;
		socklen_t probe_len = sizeof(probe_peer);
		int probe_n, probe_errno;
		if (!c->psp_connect_probe_start) c->psp_connect_probe_start = get_time() | 1;
		errno = 0;
		memset(&probe_peer, 0, sizeof(probe_peer));
		probe_n = getpeername(fd, (struct sockaddr *)&probe_peer, &probe_len);
		probe_errno = errno;
		if (probe_n < 0 && probe_errno == ENOTCONN &&
		    get_time() - c->psp_connect_probe_start < 5000) {
			static unsigned int not_ready_logged;
			if (not_ready_logged++ < 12)
				PSP_NET_LOG("[Links2 NET] connect not complete yet (getpeername ENOTCONN); waiting fd=%d url=%s\n",
					fd, c->url);
			/* Do not spin if the stack keeps reporting writable early. */
			sceKernelDelayThread(2000);
			set_handlers(fd, NULL, (void(*)(void *))connected, NULL, c);
			return;
		}
		PSP_NET_LOG("[Links2 NET] connect probe fd=%d n=%d errno=%d waited_ms=%d url=%s\n",
			fd, probe_n, probe_errno, (int)(get_time() - c->psp_connect_probe_start), c->url);
		if (probe_n < 0 && probe_errno == ENOTCONN) err = ETIMEDOUT;
	}
#endif
	if (err > 0) {
#ifdef PSP
		c->psp_net_connect_error = err;
#endif
		PSP_NET_LOG("[Links2 NET] asynchronous connect failed fd=%d error=%d (%s) url=%s\n",
			fd, err, strerror(err), c->url);
#ifdef PSP
		psp_network_diag_socket_error("connect-completion", fd, -1, err,
			sceNetInetGetErrno(), 0, (const char *)c->url);
#endif
		setcstate(c, -err);
		retry_connection(c);
	}
	else {
		PSP_NET_LOG("[Links2 NET] TCP connect completed fd=%d url=%s\n",
			fd, c->url);
#ifdef PSP
		psp_network_diag_socket_probe("tcp-connect-completed", fd, (const char *)c->url);
		c->psp_net_tcp_ok = 1;
		c->psp_net_last_progress_us = psp_diag_time_us();
#ifdef HAVE_SSL
		c->psp_net_stage = c->ssl ? 3 : 4;
#else
		c->psp_net_stage = 4;
#endif
#endif
#ifdef HAVE_SSL
		if (c->ssl) {
#ifdef PSP
			psp_ssl_begin(c);
			return;
#else
			int sslerror;
			c->ssl = getSSL();
			SSL_set_fd(c->ssl, *b->sock);
			sslerror = SSL_get_error(c->ssl, SSL_connect(c->ssl));
			if (sslerror == SSL_ERROR_WANT_READ) {
				setcstate(c, S_SSL_NEG);
				set_handlers(*b->sock, (void(*)(void *))ssl_want_read, NULL,
					(void(*)(void *))exception, c);
				return;
			}
			if (sslerror != SSL_ERROR_NONE) {
				setcstate(c, S_SSL_ERROR);
				retry_connection(c);
				return;
			}
#endif
		}
#endif
		c->buffer = NULL;
		mem_free(b);
		func(c);
	}
}

struct write_buffer {
	int sock;
	int len;
	int pos;
	void (*done)(struct connection *);
	unsigned char data[1];
};

void write_select(struct connection *c)
{
	struct write_buffer *wb;
	int wr;
#ifdef PSP
	int ssl_io_errno = 0;
	int ssl_io_stack_errno = 0;
#endif
	if (!(wb = c->buffer)) {
		internal("write socket has no buffer");
		setcstate(c, S_INTERNAL);
		abort_connection(c);
		return;
	}
#if defined(PSP) && defined(HAVE_SSL)
	/* wolfSSL is built SINGLE_THREADED. While the handshake worker is inside
	 * wolfSSL, defer other sessions' TLS writes instead of calling wolfSSL from
	 * the browser thread concurrently. */
	if (c->ssl && psp_tls_worker_active) {
		set_handlers(wb->sock, NULL, NULL, NULL, NULL);
		if (c->psp_tls_retry_timer < 0)
			c->psp_tls_retry_timer = install_timer(5, psp_tls_write_retry, c);
		return;
	}
#endif
	set_timeout(c);
	/*printf("ws: %d\n",wb->len-wb->pos);
	for (wr = wb->pos; wr < wb->len; wr++) printf("%c", wb->data[wr]);
	printf("-\n");*/

#ifdef HAVE_SSL
	if(c->ssl) {
#ifdef PSP
		errno = 0;
#endif
		wr = SSL_write(c->ssl, wb->data + wb->pos, wb->len - wb->pos);
#ifdef PSP
		if (wr <= 0) ssl_io_errno = errno;
#endif
		if (wr <= 0) {
			int err = SSL_get_error(c->ssl, wr);
#ifdef PSP
			ssl_io_stack_errno = sceNetInetGetErrno();
#endif
			if (err == SSL_ERROR_WANT_WRITE) {
#ifdef PSP
				set_handlers(wb->sock, NULL, (void (*)(void *))write_select, NULL, c);
#else
				set_handlers(wb->sock, NULL, (void (*)(void *))write_select,
					(void (*)(void *))exception, c);
#endif
				return;
			}
			if (err == SSL_ERROR_WANT_READ) {
#ifdef PSP
				set_handlers(wb->sock, (void (*)(void *))write_select, NULL, NULL, c);
#else
				set_handlers(wb->sock, (void (*)(void *))write_select, NULL,
					(void (*)(void *))exception, c);
#endif
				return;
			}
			{
#ifdef PSP
				psp_diag_log("TLS_IO", "SSL_write failed fd=%d result=%d wolfssl_error=%d errno=%d stack_errno=%d host_url=%s",
					wb->sock, wr, err, ssl_io_errno, ssl_io_stack_errno,
					c->url ? (const char *)c->url : "(null)");
				psp_network_diag_socket_error("ssl-write", wb->sock, wr,
					ssl_io_errno, ssl_io_stack_errno, wb->len - wb->pos, (const char *)c->url);
				setcstate(c, S_SSL_ERROR);
				abort_connection(c);
#else
				setcstate(c, wr ? (err == SSL_ERROR_SYSCALL ? -errno : S_SSL_ERROR) : S_CANT_WRITE);
				if (!wr || err == SSL_ERROR_SYSCALL) retry_connection(c);
				else abort_connection(c);
#endif
				return;
			}
		}
#ifdef PSP
		psp_network_diag_socket_success("ssl-write", wb->sock, wr);
		psp_diag_log("TLS_IO", "SSL_write fd=%d bytes=%d url=%s", wb->sock, wr, c->url);
#endif
	} else
#endif
		if ((wr = write(wb->sock, wb->data + wb->pos, wb->len - wb->pos)) <= 0) {
			int write_errno = errno;
			if (wr < 0 && (write_errno == EAGAIN || write_errno == EWOULDBLOCK ||
				write_errno == EINTR)) {
				static unsigned int write_would_block_count;
				write_would_block_count++;
				/* A nonblocking PSP socket may temporarily refuse a write.
				 * Keep the buffer and wait for the next writable notification. */
				if (write_would_block_count <= 4 ||
					!(write_would_block_count & (write_would_block_count - 1)))
					PSP_NET_LOG("[Links2 NET] write would block count=%u fd=%d errno=%d; retry url=%s\n",
						write_would_block_count, wb->sock, write_errno, c->url);
				set_handlers(wb->sock, NULL, (void (*)(void *))write_select,
					(void (*)(void *))exception, c);
				return;
			}
			if (wr) PSP_NET_LOG("[Links2 NET] write failed result=%d errno=%d url=%s\n",
				wr, write_errno, c->url);
#ifdef PSP
			if (wr < 0) psp_network_diag_socket_error("plain-send", wb->sock,
				wr, write_errno, sceNetInetGetErrno(), wb->len - wb->pos, (const char *)c->url);
#endif
			setcstate(c, wr ? -write_errno : S_CANT_WRITE);
			retry_connection(c);
			return;
		}

	/*printf("wr: %d\n", wr);*/
#ifdef PSP
	if (wr > 0) {
		psp_network_diag_socket_success("plain-send", wb->sock, wr);
		c->psp_net_stage = 4;
		c->psp_net_last_progress_us = psp_diag_time_us();
	}
#endif
	if ((wb->pos += wr) == wb->len) {
		void (*f)(struct connection *) = wb->done;
		c->buffer = NULL;
		set_handlers(wb->sock, NULL, NULL, NULL, NULL);
		mem_free(wb);
		f(c);
	}
}

void write_to_socket(struct connection *c, int s, unsigned char *data, int len, void (*write_func)(struct connection *))
{
	struct write_buffer *wb;
	log_data(data, len);
	if ((unsigned)len > MAXINT - sizeof(struct write_buffer)) overalloc();
	wb = mem_alloc(sizeof(struct write_buffer) + len);
	wb->sock = s;
	wb->len = len;
	wb->pos = 0;
	wb->done = write_func;
	memcpy(wb->data, data, len);
	if (c->buffer) mem_free(c->buffer);
	c->buffer = wb;
#ifdef PSP
	if (c->ssl)
		set_handlers(s, NULL, (void (*)(void*))write_select, NULL, c);
	else
		set_handlers(s, NULL, (void (*)(void*))write_select,
			(void (*)(void*))exception, c);
#else
	set_handlers(s, NULL, (void (*)(void*))write_select, (void (*)(void*))exception, c);
#endif
}

/* A 64 KiB read allocation per active connection is wasteful on PSP-1000.
 * TLS plaintext records are at most 16 KiB; smaller reads are naturally
 * accumulated by Links' existing HTTP parser without changing semantics. */
#define READ_SIZE	16384

void read_select(struct connection *c)
{
	struct read_buffer *rb;
	int rd;
#ifdef PSP
	int ssl_io_errno = 0;
	int ssl_io_stack_errno = 0;
#endif
	if (!(rb = c->buffer)) {
		internal("read socket has no buffer");
		setcstate(c, S_INTERNAL);
		abort_connection(c);
		return;
	}
	set_handlers(rb->sock, NULL, NULL, NULL, NULL);
#if defined(PSP) && defined(HAVE_SSL)
	/* Match write_select(): do not call into the SINGLE_THREADED wolfSSL
	 * library from the event loop while its handshake worker is active. */
	if (c->ssl && psp_tls_worker_active) {
		if (c->psp_tls_retry_timer < 0)
			c->psp_tls_retry_timer = install_timer(5, psp_tls_read_retry, c);
		return;
	}
#endif
	if ((unsigned)rb->len > MAXINT - sizeof(struct read_buffer) - READ_SIZE) overalloc();
	rb = mem_realloc(rb, sizeof(struct read_buffer) + rb->len + READ_SIZE);
	c->buffer = rb;

#ifdef HAVE_SSL
	if(c->ssl) {
#ifdef PSP
		errno = 0;
#endif
		rd = SSL_read(c->ssl, rb->data + rb->len, READ_SIZE);
#ifdef PSP
		if (rd <= 0) ssl_io_errno = errno;
#endif
		if (rd <= 0) {
			int err = SSL_get_error(c->ssl, rd);
#ifdef PSP
			ssl_io_stack_errno = sceNetInetGetErrno();
#endif
			if (err == SSL_ERROR_WANT_READ) {
				read_from_socket(c, rb->sock, rb, rb->done);
				return;
			}
			if (err == SSL_ERROR_WANT_WRITE) {
#ifdef PSP
				set_handlers(rb->sock, NULL, (void (*)(void *))read_select, NULL, c);
#else
				set_handlers(rb->sock, NULL, (void (*)(void *))read_select,
					(void (*)(void *))exception, c);
#endif
				return;
			}
			if (!rd && (rb->close || err == SSL_ERROR_ZERO_RETURN)) {
				rb->close = 2;
				rb->done(c, rb);
				return;
			}
#ifdef PSP
			psp_diag_log("TLS_IO", "SSL_read failed fd=%d result=%d wolfssl_error=%d errno=%d stack_errno=%d host_url=%s",
				rb->sock, rd, err, ssl_io_errno, ssl_io_stack_errno,
				c->url ? (const char *)c->url : "(null)");
			psp_network_diag_socket_error("ssl-read", rb->sock, rd,
				ssl_io_errno, ssl_io_stack_errno, READ_SIZE, (const char *)c->url);
			setcstate(c, S_SSL_ERROR);
			abort_connection(c);
#else
			setcstate(c, rd ? (err == SSL_ERROR_SYSCALL ? -errno : S_SSL_ERROR) : S_CANT_READ);
			/*mem_free(rb);*/
			if (!rd || err == SSL_ERROR_SYSCALL) retry_connection(c);
			else abort_connection(c);
#endif
			return;
		}
#ifdef PSP
		psp_network_diag_socket_success("ssl-read", rb->sock, rd);
		psp_diag_log("TLS_IO", "SSL_read fd=%d bytes=%d url=%s", rb->sock, rd, c->url);
#endif
	} else
#endif
		if ((rd = read(rb->sock, rb->data + rb->len, READ_SIZE)) <= 0) {
			int read_errno = errno;
			if (rb->close && !rd) {
				rb->close = 2;
				rb->done(c, rb);
				return;
			}
			if (rd < 0 && (read_errno == EAGAIN || read_errno == EWOULDBLOCK ||
				read_errno == EINTR)) {
				static unsigned int read_would_block_count;
				read_would_block_count++;
				/* read_select is one-shot: it removed the old handlers above.
				 * Re-arm the read event instead of turning normal EAGAIN into
				 * the user-visible strerror(EAGAIN) page error. */
				if (read_would_block_count <= 4 ||
					!(read_would_block_count & (read_would_block_count - 1)))
					PSP_NET_LOG("[Links2 NET] read would block count=%u fd=%d errno=%d; retry url=%s\n",
						read_would_block_count, rb->sock, read_errno, c->url);
				read_from_socket(c, rb->sock, rb, rb->done);
				return;
			}
			if (rd) PSP_NET_LOG("[Links2 NET] read failed result=%d errno=%d url=%s\n",
				rd, read_errno, c->url);
#ifdef PSP
			if (rd < 0) psp_network_diag_socket_error("plain-recv", rb->sock,
				rd, read_errno, sceNetInetGetErrno(), READ_SIZE, (const char *)c->url);
#endif
			setcstate(c, rd ? -read_errno : S_CANT_READ);
			/*mem_free(rb);*/
			retry_connection(c);
			return;
		}
#ifdef PSP
	if (rd > 0) {
		psp_network_diag_socket_success("plain-recv", rb->sock, rd);
		c->psp_net_stage = 4;
		c->psp_net_last_progress_us = psp_diag_time_us();
	}
#endif
	log_data(rb->data + rb->len, rd);
	rb->len += rd;
	rb->done(c, rb);
}

struct read_buffer *alloc_read_buffer(struct connection *c)
{
	struct read_buffer *rb;
	rb = mem_alloc(sizeof(struct read_buffer) + READ_SIZE);
	memset(rb, 0, sizeof(struct read_buffer));
	return rb;
}

void read_from_socket(struct connection *c, int s, struct read_buffer *buf, void (*read_func)(struct connection *, struct read_buffer *))
{
	buf->done = read_func;
	buf->sock = s;
#ifdef PSP
	if (c->ssl)
		psp_diag_log("TLS_IO", "arm SSL read fd=%d conn_fd=%d buffered=%d url=%s",
			s, c->sock1, buf->len, c->url ? (const char *)c->url : "(null)");
#endif
	if (c->buffer && buf != c->buffer) mem_free(c->buffer);
	c->buffer = buf;
#ifdef PSP
	if (c->ssl)
		set_handlers(s, (void (*)(void*))read_select, NULL, NULL, c);
	else
		set_handlers(s, (void (*)(void*))read_select, NULL,
			(void (*)(void*))exception, c);
#else
	set_handlers(s, (void (*)(void*))read_select, NULL, (void (*)(void*))exception, c);
#endif
}

void kill_buffer_data(struct read_buffer *rb, int n)
{
	if (n > rb->len || n < 0) {
		internal("called kill_buffer_data with bad value");
		rb->len = 0;
		return;
	}
	memmove(rb->data, rb->data + n, rb->len - n);
	rb->len -= n;
}
