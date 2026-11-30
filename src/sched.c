/* sched.c
 * Links internal scheduler
 * (c) 2002 Mikulas Patocka
 * This file is a part of the Links program, released under GPL.
 */

#include "links.h"
#ifdef PSP
#include "psp_diag.h"
#endif

tcount connection_count = 0;

int active_connections = 0;

struct list_head queue = {&queue, &queue};

struct h_conn {
	struct h_conn *next;
	struct h_conn *prev;
	unsigned char *host;
	int conn;
};

struct list_head h_conns = {&h_conns, &h_conns};

struct list_head keepalive_connections = {&keepalive_connections, &keepalive_connections};

#ifdef PSP
#define PSP_NETDIAG_INTERVAL_MS 5000
#define PSP_NETDIAG_STALL_US 15000000UL
#define PSP_NETDIAG_REPEAT_US 30000000UL
#define PSP_NETDIAG_FAST_DNS_US 50000UL
static int psp_netdiag_timer = -1;
static unsigned long psp_netdiag_last_http_success_us;
static unsigned int psp_netdiag_blackhole_failures;

static const char *psp_netdiag_stage_name(int stage)
{
	switch (stage) {
		case 1: return "DNS";
		case 2: return "TCP";
		case 3: return "TLS";
		case 4: return "IO";
		default: return "unknown";
	}
}

static void psp_netdiag_note_terminal_failure(struct connection *c)
{
	unsigned long now, dns_us, success_age;
	char success_age_text[24];
	int fd;
	if (!c || c->psp_net_failure_logged || c->state == S_INTERRUPTED) return;
	c->psp_net_failure_logged = 1;
	now = psp_diag_time_us();
	fd = c->sock1 >= 0 ? c->sock1 : c->sock2;

	/* Capture terminal failures after the TCP layer accepted a socket too; the
	 * earlier diagnostic only counted pre-TCP connect failures and missed the
	 * repeated TLS send/ENOTCONN failures seen in the latest run. */
	if (c->psp_net_tcp_ok && c->psp_net_stage >= 3) {
		success_age = psp_netdiag_last_http_success_us ?
			now - psp_netdiag_last_http_success_us : 0;
		if (psp_netdiag_last_http_success_us)
			snprintf(success_age_text, sizeof(success_age_text), "%lu", success_age / 1000000UL);
		else
			strcpy(success_age_text, "never");
		psp_diag_log("NETDIAG",
			"terminal-request-failure stage=%s fd=%d state=%d tries=%d age_us=%lu idle_us=%lu tcp_connected=1 last_http_success_age_s=%s url=%s",
			psp_netdiag_stage_name(c->psp_net_stage), fd, c->state, c->tries,
			c->psp_net_started_us ? now - c->psp_net_started_us : 0,
			c->psp_net_last_progress_us ? now - c->psp_net_last_progress_us : 0,
			success_age_text, c->url ? (const char *)c->url : "(null)");
		psp_network_log_state("terminal-request-failure");
		return;
	}

	if (!c->psp_net_dns_ok || c->psp_net_tcp_ok || !c->psp_net_tcp_attempted ||
		c->psp_net_stage != 2 || !c->psp_net_started_us || !c->psp_net_dns_done_us) return;
	dns_us = c->psp_net_dns_done_us - c->psp_net_started_us;
	if (dns_us > PSP_NETDIAG_FAST_DNS_US) return;
	psp_netdiag_blackhole_failures++;
	success_age = psp_netdiag_last_http_success_us ?
		now - psp_netdiag_last_http_success_us : 0;
	if (psp_netdiag_last_http_success_us)
		snprintf(success_age_text, sizeof(success_age_text), "%lu", success_age / 1000000UL);
	else
		strcpy(success_age_text, "never");
	psp_diag_log("NETDIAG",
		"TCP black-hole candidate failure_streak=%u dns_us=%lu tcp_attempted=1 tcp_connected=0 connect_errno=%d age_us=%lu last_http_success_age_s=%s state=%d url=%s",
		psp_netdiag_blackhole_failures, dns_us, c->psp_net_connect_error,
		now - c->psp_net_started_us, success_age_text,
		c->state, c->url ? (const char *)c->url : "(null)");
	psp_network_log_state("tcp-black-hole-candidate");
	if (psp_netdiag_blackhole_failures >= 3)
		psp_diag_log("NETDIAG", "suspected network black-hole: %u fast-DNS requests failed before TCP establishment",
			psp_netdiag_blackhole_failures);
}

static void psp_netdiag_timer_fn(void *unused)
{
	struct connection *c;
	unsigned long now = psp_diag_time_us();
	int logged = 0;
	(void)unused;
	psp_netdiag_timer = -1;

	foreach(c, queue) {
		unsigned long idle_us;
		unsigned long age_us;
		if (!c->running || c->state == S_WAIT || !c->psp_net_started_us ||
			!c->psp_net_last_progress_us || c->state < 0)
			continue;
		idle_us = now - c->psp_net_last_progress_us;
		if (idle_us < PSP_NETDIAG_STALL_US) continue;
		if (c->psp_net_last_diag_us &&
			now - c->psp_net_last_diag_us < PSP_NETDIAG_REPEAT_US) continue;
		age_us = now - c->psp_net_started_us;
		psp_diag_log("NETDIAG",
			"stalled-request stage=%s state=%d fd=%d age_us=%lu no_progress_us=%lu dns_ok=%d dns_elapsed_us=%lu tcp_attempted=%d tcp_ok=%d connect_errno=%d tries=%d url=%s",
			psp_netdiag_stage_name(c->psp_net_stage), c->state,
			c->sock1 >= 0 ? c->sock1 : c->sock2,
			age_us, idle_us, c->psp_net_dns_ok,
			c->psp_net_dns_done_us && c->psp_net_started_us ?
			c->psp_net_dns_done_us - c->psp_net_started_us : 0,
			c->psp_net_tcp_attempted, c->psp_net_tcp_ok,
			c->psp_net_connect_error, c->tries,
			c->url ? (const char *)c->url : "(null)");
		c->psp_net_last_diag_us = now;
		logged = 1;
	}
	if (logged) psp_network_log_state("stalled-request");
	if (psp_netdiag_timer < 0)
		psp_netdiag_timer = install_timer(PSP_NETDIAG_INTERVAL_MS, psp_netdiag_timer_fn, NULL);
}

void psp_network_diag_start(void)
{
	if (psp_netdiag_timer < 0)
		psp_netdiag_timer = install_timer(PSP_NETDIAG_INTERVAL_MS, psp_netdiag_timer_fn, NULL);
	psp_network_diag_watchdog_start();
	psp_diag_log("NETDIAG", "passive browser-loop observation started interval_ms=%d stall_threshold_ms=%lu repeat_ms=%lu; independent resolver/APCTL watchdog enabled",
		PSP_NETDIAG_INTERVAL_MS, PSP_NETDIAG_STALL_US / 1000UL,
		PSP_NETDIAG_REPEAT_US / 1000UL);
}

void psp_network_diag_stop(void)
{
	if (psp_netdiag_timer >= 0) {
		kill_timer(psp_netdiag_timer);
		psp_netdiag_timer = -1;
	}
	psp_network_diag_watchdog_stop();
	psp_diag_log("NETDIAG", "passive browser-loop and independent network observation stopped");
}

void psp_network_diag_http_success(const char *url)
{
	unsigned long now = psp_diag_time_us();
	if (psp_netdiag_blackhole_failures)
		psp_diag_log("NETDIAG", "HTTP success after black-hole candidates=%u; reset failure streak url=%s",
			psp_netdiag_blackhole_failures, url ? url : "(null)");
	psp_netdiag_blackhole_failures = 0;
	psp_netdiag_last_http_success_us = now;
}
#endif

/* prototypes */
int connection_disappeared(struct connection *, tcount);
struct h_conn *is_host_on_list(struct connection *);
void stat_timer(struct connection *);
struct k_conn *is_host_on_keepalive_list(struct connection *);
void abort_all_keepalive_connections(void);
void check_keepalive_connections(void);
void free_connection_data(struct connection *);
void del_connection(struct connection *);
void del_keepalive_socket(struct k_conn *);
void keepalive_timer(void *);
void add_to_queue(struct connection *);
void sort_queue(void);
void interrupt_connection(struct connection *);
void suspend_connection(struct connection *);
int try_to_suspend_connection(struct connection *, unsigned char *);
void connection_timeout_1(struct connection *);
void reset_timeout(struct connection *);
int try_connection(struct connection *);


void no_owner(void)
{
	internal("connection has no owner");
}

long connect_info(int type)
{
	int i = 0;
	struct connection *ce;
	struct k_conn *cee;
	switch (type) {
		case CI_FILES:
			foreach(ce, queue) i++;
			return i;
		case CI_CONNECTING:
			foreach(ce, queue) i += ce->state > S_WAIT && ce->state < S_TRANS;
			return i;
		case CI_TRANSFER:
			foreach(ce, queue) i += ce->state == S_TRANS;
			return i;
		case CI_KEEP:
			foreach(cee, keepalive_connections) i++;
			return i;
		case CI_LIST:
			return (long) &queue;
		default:
			internal("cache_info: bad request");
	}
	return 0;
}

int connection_disappeared(struct connection *c, tcount count)
{
	struct connection *d;
	foreach(d, queue) if (c == d && count == d->count) return 0;
	return 1;
}

struct h_conn *is_host_on_list(struct connection *c)
{
	unsigned char *ho;
	struct h_conn *h;
	if (!(ho = get_host_name(c->url))) return NULL;
	foreach(h, h_conns) if (!strcmp(h->host, ho)) {
		mem_free(ho);
		return h;
	}
	mem_free(ho);
	return NULL;
}

int st_r = 0;

void stat_timer(struct connection *c)
{
	struct remaining_info *r = &c->prg;
	ttime a = get_time() - r->last_time;
	if (getpri(c) == PRI_CANCEL && (c->est_length > memory_cache_size * MAX_CACHED_OBJECT || c->from > memory_cache_size * MAX_CACHED_OBJECT)) register_bottom_half(check_queue, NULL);
	if (c->state > S_WAIT) {
		r->loaded = c->received;
		if ((r->size = c->est_length) < (r->pos = c->from) && r->size != -1)
			r->size = c->from;
		r->dis_b += a;
		while (r->dis_b >= SPD_DISP_TIME * CURRENT_SPD_SEC) {
			r->cur_loaded -= r->data_in_secs[0];
			memmove(r->data_in_secs, r->data_in_secs + 1, sizeof(int) * (CURRENT_SPD_SEC - 1));
			r->data_in_secs[CURRENT_SPD_SEC - 1] = 0;
			r->dis_b -= SPD_DISP_TIME;
		}
		r->data_in_secs[CURRENT_SPD_SEC - 1] += r->loaded - r->last_loaded;
		r->cur_loaded += r->loaded - r->last_loaded;
		r->last_loaded = r->loaded;
		r->elapsed += a;
	}
	r->last_time += a;
	r->timer = install_timer(SPD_DISP_TIME, (void (*)(void *))stat_timer, c);
	if (!st_r) send_connection_info(c);
}

void setcstate(struct connection *c, int state)
{
	struct status *stat;
	if (c->state < 0 && state >= 0) c->prev_error = c->state;
	if ((c->state = state) == S_TRANS) {
		struct remaining_info *r = &c->prg;
		if (r->timer == -1) {
			tcount count = c->count;
			if (!r->valid) {
				memset(r, 0, sizeof(struct remaining_info));
				r->valid = 1;
			}
			r->last_time = get_time();
			r->last_loaded = r->loaded;
			st_r = 1;
			stat_timer(c);
			st_r = 0;
			if (connection_disappeared(c, count)) return;
		}
	} else {
		struct remaining_info *r = &c->prg;
		if (r->timer != -1) kill_timer(r->timer), r->timer = -1;
	}
	foreach(stat, c->statuss) {
		stat->state = state;
		stat->prev_error = c->prev_error;
	}
	if (state >= 0) send_connection_info(c);
}

struct k_conn *is_host_on_keepalive_list(struct connection *c)
{
	unsigned char *ho;
	int po;
	void (*ph)(struct connection *);
	struct k_conn *h;
	if ((po = get_port(c->url)) == -1) return NULL;
	if (!(ph = get_protocol_handle(c->url))) return NULL;
	if (!(ho = get_host_and_pass(c->url))) return NULL;
	foreach(h, keepalive_connections)
		if (h->protocol == ph && h->port == po && !strcmp(h->host, ho)) {
			mem_free(ho);
			return h;
		}
	mem_free(ho);
	return NULL;
}

int get_keepalive_socket(struct connection *c)
{
	struct k_conn *k;
	int cc;
	if (!(k = is_host_on_keepalive_list(c))) return -1;
	cc = k->conn;
	del_from_list(k);
	mem_free(k->host);
#ifdef HAVE_SSL
	if (k->ssl) c->ssl = (SSL *)k->ssl;	/* resume on the live TLS session: no new handshake */
#endif
	mem_free(k);
	c->sock1 = cc;
	return 0;
}

void abort_all_keepalive_connections(void)
{
	struct k_conn *k;
	foreach(k, keepalive_connections) {
		mem_free(k->host);
		close(k->conn);
#if defined(PSP) && defined(HAVE_SSL)
		psp_ssl_free_detached((SSL *)k->ssl);
#endif
	}
	free_list(keepalive_connections);
	check_keepalive_connections();
}

void free_connection_data(struct connection *c)
{
	struct h_conn *h;
	if (c->sock1 != -1) set_handlers(c->sock1, NULL, NULL, NULL, NULL);
	if (c->sock2 != -1) set_handlers(c->sock2, NULL, NULL, NULL, NULL);
	close_socket(&c->sock2);
	if (c->pid) {
		kill(c->pid, SIGINT);
		kill(c->pid, SIGTERM);
		kill(c->pid, SIGKILL);
		c->pid = 0;
	}
	if (!c->running) {
		internal("connection already suspended");
	}
	c->running = 0;
	if (c->dnsquery) kill_dns_request(&c->dnsquery);
	if (c->buffer) {
		mem_free(c->buffer);
		c->buffer = NULL;
	}
	if (c->info) {
		mem_free(c->info);
		c->info = NULL;
	}
	if (c->timer != -1) kill_timer(c->timer), c->timer = -1;
	if (--active_connections < 0) {
		internal("active connections underflow");
		active_connections = 0;
	}
	if (c->state != S_WAIT) {
		if ((h = is_host_on_list(c))) {
			if (!--h->conn) {
				del_from_list(h);
				mem_free(h->host);
				mem_free(h);
			}
		} else internal("suspending connection that is not on the list (state %d)", c->state);
	}
}

void send_connection_info(struct connection *c)
{
	int st = c->state;
	tcount count = c->count;
	struct status *stat = c->statuss.next;
	while ((void *)stat != &c->statuss) {
		stat->ce = c->cache;
		stat = stat->next;
		if (stat->prev->end) stat->prev->end(stat->prev, stat->prev->data);
		if (st >= 0 && connection_disappeared(c, count)) return;
	}
}

void del_connection(struct connection *c)
{
	del_from_list(c);
	send_connection_info(c);
	mem_free(c->url);
	if (c->prev_url) mem_free(c->prev_url);
	mem_free(c);
}

#ifdef DEBUG
void check_queue_bugs(void);
#endif

void add_keepalive_socket(struct connection *c, ttime timeout)
{
	struct k_conn *k;
	free_connection_data(c);
	if (c->sock1 == -1) {
		internal("keepalive connection not connected");
		goto del;
	}
	k = mem_alloc(sizeof(struct k_conn));
	k->ssl = NULL;
	if ((k->port = get_port(c->url)) == -1 || !(k->protocol = get_protocol_handle(c->url)) || !(k->host = get_host_and_pass(c->url))) {
		mem_free(k);
#if defined(PSP) && defined(HAVE_SSL)
		psp_ssl_connection_free(c);
#endif
		del_connection(c);
		goto close;
	}
#ifdef HAVE_SSL
	if (c->ssl && c->ssl != (SSL *)-1) {
		k->ssl = c->ssl;	/* the list owns the TLS session now */
		c->ssl = NULL;
	}
#endif
	k->conn = c->sock1;
	k->timeout = timeout;
	k->add_time = get_time();
	add_to_list(keepalive_connections, k);
	del:
	del_connection(c);
#ifdef DEBUG
	check_queue_bugs();
#endif
	register_bottom_half(check_queue, NULL);
	return;
	close:
	close(c->sock1);
#ifdef DEBUG
	check_queue_bugs();
#endif
	register_bottom_half(check_queue, NULL);
}

void del_keepalive_socket(struct k_conn *kc)
{
	del_from_list(kc);
	close(kc->conn);
#if defined(PSP) && defined(HAVE_SSL)
	psp_ssl_free_detached((SSL *)kc->ssl);
#endif
	mem_free(kc->host);
	mem_free(kc);
}

int keepalive_timeout = -1;

void keepalive_timer(void *x)
{
	keepalive_timeout = -1;
	check_keepalive_connections();
}

void check_keepalive_connections(void)
{
	struct k_conn *kc;
	ttime ct = get_time();
	int p = 0;
	if (keepalive_timeout != -1) kill_timer(keepalive_timeout), keepalive_timeout = -1;
	foreach(kc, keepalive_connections) if (can_read(kc->conn) || ct - kc->add_time > kc->timeout) {
		kc = kc->prev;
		del_keepalive_socket(kc->next);
	} else p++;
	for (; p > MAX_KEEPALIVE_CONNECTIONS; p--)
		if (!list_empty(keepalive_connections))
			del_keepalive_socket(keepalive_connections.prev);
		else internal("keepalive list empty");
	if (!list_empty(keepalive_connections)) keepalive_timeout = install_timer(KEEPALIVE_CHECK_TIME, keepalive_timer, NULL);
}

void add_to_queue(struct connection *c)
{
	struct connection *cc;
	int pri = getpri(c);
	foreach(cc, queue) if (getpri(cc) > pri) break;
	add_at_pos(cc->prev, c);
}

void sort_queue(void)
{
	struct connection *c, *n;
	int swp;
	do {
		swp = 0;
		foreach(c, queue) if ((void *)c->next != &queue) {
			if (getpri(c->next) < getpri(c)) {
				n = c->next;
				del_from_list(c);
				add_at_pos(n, c);
				swp = 1;
			}
		}
	} while (swp);
}

void interrupt_connection(struct connection *c)
{
#if defined(PSP) && defined(HAVE_SSL)
	/* An active handshake owns its SSL object/socket until its poll callback
	 * reaps the worker. Other SSL frees are deferred while wolfSSL is busy. */
	psp_ssl_handshake_cancel(c);
	psp_ssl_connection_free(c);
#else
#ifdef HAVE_SSL
	if (c->ssl == (void *)-1) c->ssl = 0;
	if(c->ssl) {
		SSL_free(c->ssl);
		c->ssl=NULL;
	}
#endif
#endif
	close_socket(&c->sock1);
	free_connection_data(c);
}

void suspend_connection(struct connection *c)
{
	interrupt_connection(c);
	setcstate(c, S_WAIT);
}

int try_to_suspend_connection(struct connection *c, unsigned char *ho)
{
	int pri = getpri(c);
	struct connection *d;
	foreachback(d, queue) {
		if (getpri(d) <= pri) return -1;
		if (d->state == S_WAIT) continue;
		if (d->unrestartable == 2 && getpri(d) < PRI_CANCEL) continue;
		if (ho) {
			unsigned char *h;
			if (!(h = get_host_name(d->url))) continue;
			if (strcmp(h, ho)) {
				mem_free(h);
				continue;
			}
			mem_free(h);
		}
		suspend_connection(d);
		return 0;
	}
	return -1;
}

void run_connection(struct connection *c)
{
	struct h_conn *hc;
	void (*func)(struct connection *);
	if (c->running) {
		internal("connection already running");
		return;
	}

	if (is_url_blocked(c->url)) {
		setcstate(c, S_BLOCKED_URL);
		del_connection(c);
		return;
	}
	
	if (!(func = get_protocol_handle(c->url))) {
		setcstate(c, S_BAD_URL);
		del_connection(c);
		return;
	}
	if (!(hc = is_host_on_list(c))) {
		hc = mem_alloc(sizeof(struct h_conn));
		if (!(hc->host = get_host_name(c->url))) {
			setcstate(c, S_BAD_URL);
			del_connection(c);
			mem_free(hc);
			return;
		}
		hc->conn = 0;
		add_to_list(h_conns, hc);
	}
	hc->conn++;
	active_connections++;
	c->running = 1;
	func(c);
}

#ifdef PSP
/* ---- PSP network-resource pressure handling --------------------------------
 * The PSP inet stack has a small fixed buffer pool.  The log of a long BBC
 * session shows connect()/fcntl() failing with ENOBUFS (105) and ENOMEM (12)
 * once ~10 sockets were open, after which every attempt on the page failed in
 * a tight retry loop.  Instead: lower the number of concurrent connections
 * when this happens, park the failed connection for a growing delay, and let
 * the ceiling recover slowly once the stack has been quiet for a while. */
#define PSP_NET_DEFAULT_CEILING		6
#define PSP_NET_MIN_CEILING		2
#define PSP_NET_RECOVER_MS		20000
#define PSP_NET_MAX_DEFERS		8

static int psp_net_ceiling = 0;		/* 0: no pressure seen, use configured limits */
static ttime psp_net_pressure_time;
static int psp_defer_timer = -1;

int psp_net_connection_limit(void)
{
	int lim = max_connections;
	if (psp_net_ceiling > 0) {
		if (get_time() - psp_net_pressure_time > PSP_NET_RECOVER_MS) {
			psp_net_ceiling++;
			psp_net_pressure_time = get_time();
			if (psp_net_ceiling >= max_connections) psp_net_ceiling = 0;
		}
	}
	if (psp_net_ceiling > 0 && psp_net_ceiling < lim) lim = psp_net_ceiling;
	return lim;
}

int psp_net_host_limit(void)
{
	int lim = max_connections_to_host;
	int total = psp_net_connection_limit();
	if (lim > total) lim = total;
	return lim < 1 ? 1 : lim;
}

int psp_is_resource_error(int state)
{
	return state == -ENOBUFS || state == -ENOMEM || state == -EMFILE || state == -ENFILE;
}

static void psp_defer_timer_fn(void *dummy)
{
	psp_defer_timer = -1;
	register_bottom_half(check_queue, NULL);
}

/* Park c in the queue (state S_WAIT) and retry it after a backoff.  Returns 1
 * if the connection was parked, 0 if it has been deferred too often and the
 * caller should fail it with the resource error still in c->state. */
int psp_defer_connection(struct connection *c)
{
	int cur = psp_net_connection_limit();
	int n = active_connections - 1;
	ttime delay;
	int shift;
	if (c->psp_defers >= PSP_NET_MAX_DEFERS) return 0;
	if (n > cur - 1) n = cur - 1;
	if (n < PSP_NET_MIN_CEILING) n = PSP_NET_MIN_CEILING;
	psp_net_ceiling = n;
	psp_net_pressure_time = get_time();
	shift = c->psp_defers < 4 ? c->psp_defers : 4;
	delay = 300 << shift;
	c->psp_defers++;
	c->psp_defer_until = get_time() + delay;
	psp_diag_log("NET", "resource pressure state=%d active=%d new_limit=%d defer=%u ms (attempt %d/%d) url=%s",
		c->state, active_connections, n, (unsigned)delay, c->psp_defers, PSP_NET_MAX_DEFERS, c->url);
	suspend_connection(c);
	if (psp_defer_timer != -1) kill_timer(psp_defer_timer);
	psp_defer_timer = install_timer(delay + 5, psp_defer_timer_fn, NULL);
	return 1;
}
#endif

int is_connection_restartable(struct connection *c)
{
	return !(c->unrestartable >= 2 || (c->tries + 1 >= (max_tries ? max_tries : 1000)));
}

void retry_connection(struct connection *c)
{
#ifdef PSP
	if (psp_is_resource_error(c->state) && psp_defer_connection(c)) return;
#endif
	interrupt_connection(c);
	if (!is_connection_restartable(c)) {
#ifdef PSP
		psp_netdiag_note_terminal_failure(c);
#endif
		/*send_connection_info(c);*/
		del_connection(c);
#ifdef DEBUG
		check_queue_bugs();
#endif
		register_bottom_half(check_queue, NULL);
	} else {
		c->tries++;
		c->prev_error = c->state;
		run_connection(c);
	}
}

void abort_connection(struct connection *c)
{
#ifdef PSP
	psp_netdiag_note_terminal_failure(c);
#endif
	if (c->running) interrupt_connection(c);
	/*send_connection_info(c);*/
	del_connection(c);
#ifdef DEBUG
	check_queue_bugs();
#endif
	register_bottom_half(check_queue, NULL);
}

int try_connection(struct connection *c)
{
	struct h_conn *hc = NULL;
#ifdef PSP
	if (c->psp_defer_until && get_time() < c->psp_defer_until) return 0;
	if ((hc = is_host_on_list(c))) {
		if (hc->conn >= psp_net_host_limit()) {
			if (try_to_suspend_connection(c, hc->host)) return 0;
			else return -1;
		}
	}
	if (active_connections >= psp_net_connection_limit()) {
		if (try_to_suspend_connection(c, NULL)) return 0;
		else return -1;
	}
	run_connection(c);
	return 1;
#else
	if ((hc = is_host_on_list(c))) {
		if (hc->conn >= max_connections_to_host) {
			if (try_to_suspend_connection(c, hc->host)) return 0;
			else return -1;
		}
	}
	if (active_connections >= max_connections) {
		if (try_to_suspend_connection(c, NULL)) return 0;
		else return -1;
	}
	run_connection(c);
	return 1;
#endif
}

#ifdef DEBUG
void check_queue_bugs(void)
{
	struct connection *d;
	int p = 0, ps = 0;
	int cc;
	again:
	cc = 0;
	foreach(d, queue) {
		int q = getpri(d);
		cc += d->running;
		if (q < p) if (!ps) {
			internal("queue is not sorted");
			sort_queue();
			ps = 1;
			goto again;
		} else {
			internal("queue is not sorted even after sort_queue!");
			break;
		} else p = q;
		if (d->state < 0) {
			internal("interrupted connection on queue (conn %s, state %d)", d->url, d->state);
			d = d->prev;
			abort_connection(d->next);
		}
	}
	if (cc != active_connections) {
		internal("bad number of active connections (counted %d, stored %d)", cc, active_connections);
		active_connections = cc;
	}
}
#endif

void check_queue(void *dummy)
{
	struct connection *c;
	again:
	c = queue.next;
#ifdef DEBUG
	check_queue_bugs();
#endif
	check_keepalive_connections();
	while (c != (struct connection *)&queue) {
		struct connection *d;
		int cp = getpri(c);
		for (d = c; d != (struct connection *)&queue && getpri(d) == cp;) {
			struct connection *dd = d; d = d->next;
			if (!dd->state) if (is_host_on_keepalive_list(dd)) {
				if (try_connection(dd)) goto again;
			}
		}
		for (d = c; d != (struct connection *)&queue && getpri(d) == cp;) {
			struct connection *dd = d; d = d->next;
			if (!dd->state) {
				if (try_connection(dd)) goto again;
			}
		}
		c = d;
	}
	again2:
	foreachback(c, queue) {
		if (getpri(c) < PRI_CANCEL) break;
		if (c->state == S_WAIT) {
			setcstate(c, S_INTERRUPTED);
			del_connection(c);
			goto again2;
		} else if (c->est_length > memory_cache_size * MAX_CACHED_OBJECT || c->from > memory_cache_size * MAX_CACHED_OBJECT) {
			setcstate(c, S_INTERRUPTED);
			abort_connection(c);
			goto again2;
		}
	}
#ifdef DEBUG
	check_queue_bugs();
#endif
}

unsigned char *get_proxy(unsigned char *url)
{
	size_t l = strlen(url);
	unsigned char *proxy = NULL;
	unsigned char *u;
	if (*http_proxy && l >= 7 && !casecmp(url, "http://", 7)) proxy = http_proxy;
	if (*ftp_proxy && l >= 6 && !casecmp(url, "ftp://", 6)) proxy = ftp_proxy;
	u = mem_alloc(l + 1 + (proxy ? strlen(proxy) + 9 : 0));
	if (proxy) strcpy(u, "proxy://"), strcat(u, proxy), strcat(u, "/");
	else *u = 0;
	strcat(u, url);
	return u;
}

/* prev_url is a pointer to previous url or NULL */
/* prev_url will NOT be deallocated */
int load_url(unsigned char *url, unsigned char * prev_url, struct status *stat, int pri, int no_cache)
{
	struct cache_entry *e = NULL;
	struct connection *c;
	unsigned char *u;
	if (stat) stat->c = NULL, stat->ce = NULL, stat->pri = pri;
#ifdef DEBUG
	foreach(c, queue) {
		struct status *st;
		foreach (st, c->statuss) {
			if (st == stat) {
				internal("status already assigned to '%s'", c->url);
				stat->state = S_INTERNAL;
				if (stat->end) stat->end(stat, stat->data);
				return 0;
			}
		}
	}
#endif
	if (stat) stat->state = S_OUT_OF_MEM, stat->prev_error = 0;
	if (no_cache <= NC_CACHE && !find_in_cache(url, &e) && !e->incomplete) {
		if (!http_bugs.aggressive_cache && no_cache > NC_ALWAYS_CACHE) {
			if (e->expire_time && e->expire_time < time(NULL)) {
				if (no_cache < NC_IF_MOD) no_cache = NC_IF_MOD;
				goto skip_cache;
			}
		}
		if (stat) {
			stat->ce = e;
			stat->state = S_OK;
			if (stat->end) stat->end(stat, stat->data);
		}
		return 0;
	}
	skip_cache:
	if (!(u = get_proxy(url))) {
		if (stat) stat->end(stat, stat->data);
		return -1;
	}
	foreach(c, queue) if (!c->detached && !strcmp(c->url, u)) {
		mem_free(u);
		if (getpri(c) > pri) {
			del_from_list(c);
			c->pri[pri]++;
			add_to_queue(c);
			register_bottom_half(check_queue, NULL);
		} else c->pri[pri]++;
		if (stat) {
			stat->prg = &c->prg;
			stat->c = c;
			stat->ce = c->cache;
			add_to_list(c->statuss, stat);
			setcstate(c, c->state);
		}
#ifdef DEBUG
		check_queue_bugs();
#endif
		return 0;
	}
	c = mem_calloc(sizeof(struct connection));
#if defined(PSP) && defined(HAVE_SSL)
	c->psp_tls_retry_timer = -1;
#endif
	c->count = connection_count++;
	c->url = u;
	c->prev_url = stracpy(prev_url);
	c->running = 0;
	c->prev_error = 0;
	c->from = no_cache >= NC_IF_MOD || !e || e->frag.next == &e->frag || ((struct fragment *)e->frag.next)->offset ? 0 : ((struct fragment *)e->frag.next)->length;
	memset(c->pri, 0, sizeof c->pri);
	c->pri[pri] = 1;
	c->no_cache = no_cache;
	c->sock1 = c->sock2 = -1;
	c->dnsquery = NULL;
	c->info = NULL;
	c->buffer = NULL;
	c->cache = NULL;
	c->tries = 0;
	init_list(c->statuss);
	c->est_length = -1;
	c->unrestartable = 0;
	c->prg.timer = -1;
	c->timer = -1;
	if (stat) {
		stat->prg = &c->prg;
		stat->c = c;
		stat->ce = NULL;
		add_to_list(c->statuss, stat);
	}
	add_to_queue(c);
	setcstate(c, S_WAIT);
#ifdef DEBUG
	check_queue_bugs();
#endif
	register_bottom_half(check_queue, NULL);
	return 0;
}

void change_connection(struct status *oldstat, struct status *newstat, int newpri)
{		/* !!! FIXME: one object in more connections */
	struct connection *c;
	int oldpri;
	if (!oldstat) {
		internal("change_connection: oldstat == NULL");
		return;
	}
	oldpri = oldstat->pri;
	if (oldstat->state < 0) {
		if (newstat) {
			newstat->ce = oldstat->ce;
			newstat->state = oldstat->state;
			newstat->prev_error = oldstat->prev_error;
			if (newstat->end) newstat->end(newstat, newstat->data);
		}
		return;
	}
#ifdef DEBUG
	check_queue_bugs();
#endif
	c = oldstat->c;
	if (--c->pri[oldpri] < 0) {
		internal("priority counter underflow");
		c->pri[oldpri] = 0;
	}
	c->pri[newpri]++;
	del_from_list(oldstat);
	oldstat->state = S_INTERRUPTED;
	if (newstat) {
		newstat->prg = &c->prg;
		add_to_list(c->statuss, newstat);
		newstat->state = c->state;
		newstat->prev_error = c->prev_error;
		newstat->pri = newpri;
		newstat->c = c;
		newstat->ce = c->cache;
	}
	if (c->detached && !newstat) {
		setcstate(c, S_INTERRUPTED);
		abort_connection(c);
	}
	sort_queue();
#ifdef DEBUG
	check_queue_bugs();
#endif
	register_bottom_half(check_queue, NULL);
}

void detach_connection(struct status *stat, off_t pos)
{
	struct connection *c;
	int i;
	off_t l;
	if (stat->state < 0) return;
	c = stat->c;
	if (c->detached) goto detach_done;
	if (!c->cache) return;
	if (c->est_length == -1) l = c->from;
	else l = c->est_length;
	if (l < memory_cache_size * MAX_CACHED_OBJECT) return;
	l = 0;
	for (i = 0; i < PRI_CANCEL; i++) l += c->pri[i];
	if (!l) internal("detaching free connection");
	if (l != 1 || c->cache->refcount) return;
	shrink_memory(SH_CHECK_QUOTA);
	c->cache->url[0] = 0;
	c->detached = 1;
	detach_done:
	free_entry_to(c->cache, pos);
}

void connection_timeout(struct connection *c)
{
	c->timer = -1;
	setcstate(c, S_TIMEOUT);
	if (c->dnsquery) abort_connection(c);
	else retry_connection(c);
}

void connection_timeout_1(struct connection *c)
{
	c->timer = install_timer((c->unrestartable ? unrestartable_receive_timeout : receive_timeout) * 500, (void (*)(void *))connection_timeout, c);
}

void set_timeout(struct connection *c)
{
	if (c->timer != -1) kill_timer(c->timer);
	c->timer = install_timer((c->unrestartable ? unrestartable_receive_timeout : receive_timeout) * 500, (void (*)(void *))connection_timeout_1, c);
}

void reset_timeout(struct connection *c)
{
	if (c->timer != -1) kill_timer(c->timer), c->timer = -1;
}

void abort_all_connections(void)
{
	while(queue.next != &queue) {
		setcstate(queue.next, S_INTERRUPTED);
		abort_connection(queue.next);
	}
	abort_all_keepalive_connections();
}

void abort_background_connections(void)
{
	int i = 0;
	while (1) {
		int j;
		struct connection *c = (void *)&queue;
		for (j = 0; j <= i; j++) if ((c = c->next) == (void *)&queue) goto brk;
		if (getpri(c) >= PRI_CANCEL) {
			setcstate(c, S_INTERRUPTED);
			abort_connection(c);
		} else i++;
	}
	brk:
	abort_all_keepalive_connections();
}

int is_entry_used(struct cache_entry *e)
{
	struct connection *c;
	foreach(c, queue) if (c->cache == e) return 1;
	return 0;
}

struct blacklist_entry {
	struct blacklist_entry *next;
	struct blacklist_entry *prev;
	int flags;
	unsigned char host[1];
};

struct list_head blacklist = { &blacklist, &blacklist };

void add_blacklist_entry(unsigned char *host, int flags)
{
	struct blacklist_entry *b;
	foreach(b, blacklist) if (!strcasecmp(host, b->host)) {
		b->flags |= flags;
		return;
	}
	b = mem_alloc(sizeof(struct blacklist_entry) + strlen(host) + 1);
	b->flags = flags;
	strcpy(b->host, host);
	add_to_list(blacklist, b);
}

void del_blacklist_entry(unsigned char *host, int flags)
{
	struct blacklist_entry *b;
	foreach(b, blacklist) if (!strcasecmp(host, b->host)) {
		b->flags &= ~flags;
		if (!b->flags) {
			del_from_list(b);
			mem_free(b);
		}
		return;
	}
}

int get_blacklist_flags(unsigned char *host)
{
	struct blacklist_entry *b;
	foreach(b, blacklist) if (!strcasecmp(host, b->host)) return b->flags;
	return 0;
}

void free_blacklist(void)
{
	free_list(blacklist);
}

struct s_msg_dsc msg_dsc[] = {
	{S_WAIT,		TEXT(T_WAITING_IN_QUEUE)},
	{S_DNS,			TEXT(T_LOOKING_UP_HOST)},
	{S_CONN,		TEXT(T_MAKING_CONNECTION)},
	{S_SSL_NEG,		TEXT(T_SSL_NEGOTIATION)},
	{S_SENT,		TEXT(T_REQUEST_SENT)},
	{S_LOGIN,		TEXT(T_LOGGING_IN)},
	{S_GETH,		TEXT(T_GETTING_HEADERS)},
	{S_PROC,		TEXT(T_SERVER_IS_PROCESSING_REQUEST)},
	{S_TRANS,		TEXT(T_TRANSFERRING)},

	{S_WAIT_REDIR,		TEXT(T_WAITING_FOR_REDIRECT_CONFIRMATION)},
	{S_OK,			TEXT(T_OK)},
	{S_INTERRUPTED,		TEXT(T_INTERRUPTED)},
	{S_EXCEPT,		TEXT(T_SOCKET_EXCEPTION)},
	{S_INTERNAL,		TEXT(T_INTERNAL_ERROR)},
	{S_OUT_OF_MEM,		TEXT(T_OUT_OF_MEMORY)},
	{S_NO_DNS,		TEXT(T_HOST_NOT_FOUND)},
	{S_CANT_WRITE,		TEXT(T_ERROR_WRITING_TO_SOCKET)},
	{S_CANT_READ,		TEXT(T_ERROR_READING_FROM_SOCKET)},
	{S_MODIFIED,		TEXT(T_DATA_MODIFIED)},
	{S_BAD_URL,		TEXT(T_BAD_URL_SYNTAX)},
	{S_TIMEOUT,		TEXT(T_RECEIVE_TIMEOUT)},
	{S_RESTART,		TEXT(T_REQUEST_MUST_BE_RESTARTED)},
	{S_STATE,		TEXT(T_CANT_GET_SOCKET_STATE)},
	{S_CYCLIC_REDIRECT,	TEXT(T_CYCLIC_REDIRECT)},
	{S_LARGE_FILE,		TEXT(T_TOO_LARGE_FILE)},

	{S_HTTP_ERROR,		TEXT(T_BAD_HTTP_RESPONSE)},
	{S_HTTP_100,		TEXT(T_HTTP_100)},
	{S_HTTP_204,		TEXT(T_NO_CONTENT)},

	{S_FILE_TYPE,		TEXT(T_UNKNOWN_FILE_TYPE)},
	{S_FILE_ERROR,		TEXT(T_ERROR_OPENING_FILE)},

	{S_FTP_ERROR,		TEXT(T_BAD_FTP_RESPONSE)},
	{S_FTP_UNAVAIL,		TEXT(T_FTP_SERVICE_UNAVAILABLE)},
	{S_FTP_LOGIN,		TEXT(T_BAD_FTP_LOGIN)},
	{S_FTP_PORT,		TEXT(T_FTP_PORT_COMMAND_FAILED)},
	{S_FTP_NO_FILE,		TEXT(T_FILE_NOT_FOUND)},
	{S_FTP_FILE_ERROR,	TEXT(T_FTP_FILE_ERROR)},

	{S_SSL_ERROR,		TEXT(T_SSL_ERROR)},
	{S_NO_SSL,		TEXT(T_NO_SSL)},
	/* Plain strings (not in the translation tables): _() passes them through. */
	{S_SSL_CERT_NAME,	(unsigned char *)"Secure connection refused: the certificate does not match the site name"},
	{S_SSL_CERT_UNTRUSTED,	(unsigned char *)"Secure connection refused: certificate not signed by a trusted authority"},
	{S_SSL_CERT_DATE,	(unsigned char *)"Secure connection refused: certificate expired or not yet valid (check the PSP clock)"},
	{S_SSL_PROTOCOL,	(unsigned char *)"Secure connection failed: no TLS version/cipher in common with the server"},
	{S_SSL_NO_WORKER,	(unsigned char *)"Secure connection failed: could not start the TLS handshake thread"},
	{S_SSL_PEER_CLOSED,	(unsigned char *)"Secure connection failed: the server closed the connection during handshake"},

	{S_BLOCKED_URL,		TEXT(T_BLOCKED_URL)},
	{S_NO_SMB_CLIENT,	TEXT(T_NO_SMB_CLIENT)},
	{0,			NULL}
};
