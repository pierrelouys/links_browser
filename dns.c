/* dns.c
 * (c) 2002 Mikulas Patocka
 * This file is a part of the Links program, released under GPL
 */

#include "links.h"
#ifdef PSP
#include <pspdebug.h>
#include "psp_diag.h"
#define PSP_DNS_LOG(...) do { pspDebugScreenPrintf(__VA_ARGS__); psp_diag_log("DNS", __VA_ARGS__); } while (0)
#else
#define PSP_DNS_LOG(...) do { } while (0)
#endif

struct dnsentry {
	struct dnsentry *next;
	struct dnsentry *prev;
	ttime get_time;
	ip__address addr;
	char name[1];
};

#define DNS_PIPE_BUFFER	32

#ifndef THREAD_SAFE_LOOKUP
struct dnsquery *dns_queue = NULL;
#endif

struct dnsquery {
#ifndef THREAD_SAFE_LOOKUP
	struct dnsquery *next_in_queue;
#endif
	void (*fn)(void *, int);
	void *data;
	void (*xfn)(struct dnsquery *, int);
	int h;
	struct dnsquery **s;
	ip__address *addr;
	char name[1];
};

struct list_head dns_cache = {&dns_cache, &dns_cache};

static inline int get_addr_byte(unsigned char **ptr, unsigned char *res, char stp)
{
	unsigned u = 0;
	if (!(**ptr >= '0' && **ptr <= '9')) return -1;
	while (**ptr >= '0' && **ptr <= '9') {
		u = u * 10 + **ptr - '0';
		if (u >= 256) return -1;
		(*ptr)++;
	}
	if (**ptr != stp) return -1;
	(*ptr)++;
	*res = u;
	return 0;
}

/* prototypes */
void lookup_fn(unsigned char *, int);
void end_real_lookup(struct dnsquery *);
int do_lookup(struct dnsquery *, int);
int do_queued_lookup(struct dnsquery *);
int find_in_dns_cache(char *, struct dnsentry **);
void end_dns_lookup(struct dnsquery *, int);
int shrink_dns_cache(int);
void failed_real_lookup(struct dnsquery *);
#ifdef PSP
void psp_reap_background_thread(int);
int psp_resolve_hostname(const char *, unsigned int *);
#endif


int do_real_lookup(unsigned char *name, ip__address *host)
{
	unsigned char *n;
#ifndef PSP
	struct hostent *hst;
#endif
	if (!*name) return -1;
	for (n = name; *n; n++) if (*n != '.' && (*n < '0' || *n > '9')) goto nogethostbyaddr;
	n = name;
	if (get_addr_byte(&n, ((unsigned char *)host + 0), '.')) goto skip_addr;
	if (get_addr_byte(&n, ((unsigned char *)host + 1), '.')) goto skip_addr;
	if (get_addr_byte(&n, ((unsigned char *)host + 2), '.')) goto skip_addr;
	if (get_addr_byte(&n, ((unsigned char *)host + 3), 0)) goto skip_addr;
	if (!*host) return -1; /* 0.0.0.0 is not a usable remote host. */
	return 0;
	skip_addr:
#ifndef PSP
#ifdef HAVE_GETHOSTBYADDR
	if (!(hst = gethostbyaddr (name, strlen(name), AF_INET)))
		goto nogethostbyaddr;
#else
	goto nogethostbyaddr;
#endif
	goto got_host;
#else
	goto nogethostbyaddr;
#endif

	nogethostbyaddr:
#ifdef PSP
	/* Use the explicitly-created PSP resolver context.  On this target,
	 * libc gethostbyname() returned success with 0.0.0.0 in h_addr_list[0],
	 * which led Links to call connect() on the unspecified address.
	 */
	return psp_resolve_hostname((const char *)name, host);
#else
	hst = gethostbyname(name);
	if (!hst || !hst->h_addr_list || !hst->h_addr_list[0]) {
		int lookup_errno = errno;
		PSP_DNS_LOG("[Links2 DNS] gethostbyname failed name=%s errno=%d\n",
			name, lookup_errno);
		return -1;
	}

	got_host:
	PSP_DNS_LOG("[Links2 DNS] resolved name=%s addr=%u.%u.%u.%u\n", name,
		((unsigned char *)hst->h_addr_list[0])[0],
		((unsigned char *)hst->h_addr_list[0])[1],
		((unsigned char *)hst->h_addr_list[0])[2],
		((unsigned char *)hst->h_addr_list[0])[3]);
	memcpy(host, hst->h_addr_list[0], sizeof(ip__address));
	return 0;
#endif
}

void lookup_fn(unsigned char *name, int h)
{
	ip__address host;
	PSP_DNS_LOG("[Links2 DNS] worker lookup name=%s\n", name);
	if (do_real_lookup(name, &host)) return;
	write(h, &host, sizeof(ip__address));
}

void end_real_lookup(struct dnsquery *q)
{
	int r = 1;
	if (!q->addr || read(q->h, q->addr, sizeof(ip__address)) != sizeof(ip__address)) goto end;
	r = 0;

	end:
#ifdef PSP
	psp_reap_background_thread(q->h);
#endif
	set_handlers(q->h, NULL, NULL, NULL, NULL);
	close(q->h);
	q->xfn(q, r);
}

void failed_real_lookup(struct dnsquery *q)
{
#ifdef PSP
	psp_reap_background_thread(q->h);
#endif
	set_handlers(q->h, NULL, NULL, NULL, NULL);
	close(q->h);
	q->xfn(q, -1);
}

int do_lookup(struct dnsquery *q, int force_async)
{
	/*debug("starting lookup for %s", q->name);*/
#ifndef NO_ASYNC_LOOKUP
	PSP_DNS_LOG("[Links2 DNS] request name=%s async=%d forced=%d\n",
		q->name, async_lookup, force_async);
	if (!async_lookup && !force_async) {
#endif
		int r;
		sync_lookup:
		PSP_DNS_LOG("[Links2 DNS] synchronous lookup name=%s\n", q->name);
		r = do_real_lookup(q->name, q->addr);
#ifdef PSP
		PSP_DNS_LOG("[Links2 DNS] synchronous result name=%s result=%d addr=%u.%u.%u.%u raw=%08X\n",
			q->name, r,
			((unsigned char *)q->addr)[0], ((unsigned char *)q->addr)[1],
			((unsigned char *)q->addr)[2], ((unsigned char *)q->addr)[3],
			(unsigned int)*q->addr);
#else
		PSP_DNS_LOG("[Links2 DNS] synchronous result name=%s result=%d errno=%d\n",
			q->name, r, errno);
#endif
		q->xfn(q, r);
		return 0;
#ifndef NO_ASYNC_LOOKUP
	} else {
		if ((q->h = start_thread((void (*)(void *, int))lookup_fn, q->name, strlen(q->name) + 1)) == -1) {
			PSP_DNS_LOG("[Links2 DNS] async worker unavailable; synchronous fallback\n");
			goto sync_lookup;
		}
		set_handlers(q->h, (void (*)(void *))end_real_lookup, NULL, (void (*)(void *))failed_real_lookup, q);
		return 1;
	}
#endif
}

int do_queued_lookup(struct dnsquery *q)
{
#ifndef THREAD_SAFE_LOOKUP
	q->next_in_queue = NULL;
	if (!dns_queue) {
		dns_queue = q;
		/*debug("direct lookup");*/
#endif
		return do_lookup(q, 0);
#ifndef THREAD_SAFE_LOOKUP
	} else {
		/*debug("queuing lookup for %s", q->name);*/
		if (dns_queue->next_in_queue) internal("DNS queue corrupted");
		dns_queue->next_in_queue = q;
		dns_queue = q;
		return 1;
	}
#endif
}

int find_in_dns_cache(char *name, struct dnsentry **dnsentry)
{
	struct dnsentry *e;
	foreach(e, dns_cache)
		if (!strcasecmp(e->name, name)) {
			del_from_list(e);
			add_to_list(dns_cache, e);
			*dnsentry=e;
			return 0;
		}
	return -1;
}

void end_dns_lookup(struct dnsquery *q, int a)
{
	struct dnsentry *dnsentry;
	void (*fn)(void *, int);
	void *data;
	/*debug("end lookup %s", q->name);*/
#ifndef THREAD_SAFE_LOOKUP
	if (q->next_in_queue) {
		/*debug("processing next in queue: %s", q->next_in_queue->name);*/
		do_lookup(q->next_in_queue, 1);
	} else dns_queue = NULL;
#endif
	if (!q->fn || !q->addr) {
		free(q);
		return;
	}
	if (!find_in_dns_cache(q->name, &dnsentry)) {
		if (a) {
			memcpy(q->addr, &dnsentry->addr, sizeof(ip__address));
			a = 0;
			goto e;
		}
		del_from_list(dnsentry);
		mem_free(dnsentry);
	}
	if (a) goto e;
	dnsentry = mem_alloc(sizeof(struct dnsentry) + strlen(q->name) + 1);
	strcpy(dnsentry->name, q->name);
	memcpy(&dnsentry->addr, q->addr, sizeof(ip__address));
	dnsentry->get_time = get_time();
	add_to_list(dns_cache, dnsentry);
	e:
	if (q->s) *q->s = NULL;
	fn = q->fn;
	data = q->data;
	free(q);
	fn(data, a);
}

int find_host_no_cache(unsigned char *name, ip__address *addr, void **qp, void (*fn)(void *, int), void *data)
{
	struct dnsquery *q;
	if (!(q = malloc(sizeof(struct dnsquery) + strlen(name) + 1))) {
		fn(data, -1);
		return 0;
	}
	q->fn = fn;
	q->data = data;
	q->s = (struct dnsquery **)qp;
	q->addr = addr;
	strcpy(q->name, name);
	if (qp) *(struct dnsquery **) qp = q;
	q->xfn = end_dns_lookup;
	return do_queued_lookup(q);
}

int find_host(unsigned char *name, ip__address *addr, void **qp, void (*fn)(void *, int), void *data)
{
	struct dnsentry *dnsentry;
	if (qp) *qp = NULL;
	if (!find_in_dns_cache(name, &dnsentry)) {
		if ((uttime)get_time() - (uttime)dnsentry->get_time > DNS_TIMEOUT) goto timeout;
		memcpy(addr, &dnsentry->addr, sizeof(ip__address));
		fn(data, 0);
		return 0;
	}
	timeout:
	return find_host_no_cache(name, addr, qp, fn, data);
}

void kill_dns_request(void **qp)
{
	struct dnsquery *q = *qp;
	/*set_handlers(q->h, NULL, NULL, NULL, NULL);
	close(q->h);
	mem_free(q);*/
	q->fn = NULL;
	q->addr = NULL;
	*qp = NULL;
}

int shrink_dns_cache(int u)
{
	struct dnsentry *d, *e;
	int f = 0;
	if (u == SH_FREE_SOMETHING && !list_empty(dns_cache)) {
		d = dns_cache.prev;
		goto free_e;
	}
	foreach(d, dns_cache) if (u == SH_FREE_ALL || (uttime)get_time() - (uttime)d->get_time > DNS_TIMEOUT) {
		free_e:
		e = d;
		d = d->prev;
		del_from_list(e);
		mem_free(e);
		f = ST_SOMETHING_FREED;
	}
	return f | list_empty(dns_cache) * ST_CACHE_EMPTY;
}

void init_dns(void)
{
	register_cache_upcall(shrink_dns_cache, "dns");
}
