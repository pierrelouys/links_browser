/* select.c
 * Select Loop
 * (c) 2002 Mikulas Patocka
 * This file is a part of the Links program, released under GPL.
 */

#include "links.h"
#ifdef PSP
#include "psp_diag.h"
#include <pspnet_inet.h>
#include <pspkernel.h>
/* Keep the implementation functions as the unwrapped API targets. */
#undef register_bottom_half
#undef install_timer
#undef set_handlers


#endif

/*
#define DEBUG_CALLS
*/

struct thread {
	void (*read_func)(void *);
	void (*write_func)(void *);
	void (*error_func)(void *);
	void *data;
#ifdef PSP
	const char *read_name;
	const char *write_name;
	const char *error_name;
#endif
};

struct thread threads[FD_SETSIZE];

fd_set w_read;
fd_set w_write;
fd_set w_error;

fd_set x_read;
fd_set x_write;
fd_set x_error;

int w_max;

#ifdef PSP
/* The PSP socket API has its own poll implementation and millisecond timeout.
 * This avoids passing newlib's timeval layout through the PSP select shim
 * (PSP's socket timeval uses 32-bit seconds, newlib's timeval may not).
 * sceNetInetPoll accepts the socket descriptors used by Links' socket path. */
#define PSP_POLL_FD_CAPACITY 256
static struct SceNetInetPollfd psp_poll_fds[PSP_POLL_FD_CAPACITY];
static unsigned char psp_poll_interest[PSP_POLL_FD_CAPACITY];
/* Set by psp_map_poll_events(): this poll round produced a real readiness
 * event / only the POLLNVAL placeholder that this PSP poll returns for every
 * registered socket.  Used to avoid spinning the CPU at 100% (and starving the
 * input and render threads) when nothing is actually ready. */
static int psp_poll_saw_nval;
static int psp_poll_saw_real;

static int psp_map_poll_events(int fd, unsigned char interest, short revents,
                               fd_set *readfds, fd_set *writefds, fd_set *errorfds)
{
    int mapped = 0;
    if (!revents) return 0;

    /* For hard errors, select exactly one callback path. Connection callbacks
     * can free their data, so dispatching read+error for one fd is unsafe. */
    if (revents & (SCE_NET_INET_POLLNVAL | SCE_NET_INET_POLLERR)) {
        if (interest & 0x04) FD_SET(fd, errorfds);
        else if (interest & 0x01) FD_SET(fd, readfds);
        else if (interest & 0x02) FD_SET(fd, writefds);
        if (revents & SCE_NET_INET_POLLNVAL) {
            /* This fires on every pass for every idle socket.  Logging each
             * one produced >6000 lines per run and ~2.6 ms per write on
             * host0:, so only the first few and then powers of two are kept. */
            static unsigned int nval_count;
            ++nval_count;
            psp_poll_saw_nval = 1;
            if (nval_count <= 8 || !(nval_count & (nval_count - 1)))
                psp_diag_log("SELECT_POLL", "POLLNVAL fd=%d interest=0x%02x revents=0x%04x count=%u",
                             fd, interest, (unsigned int)revents, nval_count);
        } else {
            psp_poll_saw_real = 1;
        }
        return 1;
    }

    psp_poll_saw_real = 1;
    if ((interest & 0x04) && (revents & SCE_NET_INET_POLLPRI)) {
        FD_SET(fd, errorfds);
        return 1;
    }
    /* HUP is a terminal condition. Prefer the read callback (which normally
     * observes EOF) and dispatch exactly one callback for this fd; running
     * both read and write callbacks can use connection data after the first
     * callback has freed it. A write-only connecting socket is dispatched to
     * its write callback so it can inspect SO_ERROR. */
    if (revents & SCE_NET_INET_POLLHUP) {
        if (interest & 0x01) FD_SET(fd, readfds);
        else if (interest & 0x02) FD_SET(fd, writefds);
        else if (interest & 0x04) FD_SET(fd, errorfds);
        return 1;
    }
    if ((interest & 0x01) &&
        (revents & (SCE_NET_INET_POLLIN | SCE_NET_INET_POLLRDNORM))) {
        FD_SET(fd, readfds);
        mapped = 1;
    }
    if ((interest & 0x02) &&
        (revents & (SCE_NET_INET_POLLOUT | SCE_NET_INET_POLLWRNORM))) {
        FD_SET(fd, writefds);
        mapped = 1;
    }
    return mapped;
}

static int psp_socket_poll(int max_fd, fd_set *readfds, fd_set *writefds,
                           fd_set *errorfds, struct timeval *timeout)
{
    int fd, count = 0, result, ready = 0, timeout_ms = -1;
    int probed_ok = 0;
    unsigned long long timeout_total_ms;
    static unsigned int aggregate_failures;
    static unsigned int single_probe_failures;

    /* Preserve the incoming interest sets before clearing the output sets. */
    for (fd = 0; fd < max_fd; ++fd) {
        unsigned char interest = 0;
        short events = 0;
        if (FD_ISSET(fd, readfds)) {
            interest |= 0x01;
            events |= SCE_NET_INET_POLLIN;
        }
        if (FD_ISSET(fd, writefds)) {
            interest |= 0x02;
            events |= SCE_NET_INET_POLLOUT;
        }
        if (FD_ISSET(fd, errorfds)) {
            interest |= 0x04;
            events |= SCE_NET_INET_POLLPRI;
        }
        if (!interest) continue;
        if (count >= PSP_POLL_FD_CAPACITY) {
            psp_diag_log("SELECT_POLL", "registered descriptor count exceeds PSP poll capacity=%d max_fd=%d",
                         PSP_POLL_FD_CAPACITY, max_fd);
            errno = EMFILE;
            return -1;
        }
        psp_poll_fds[count].fd = fd;
        psp_poll_fds[count].events = events;
        psp_poll_fds[count].revents = 0;
        psp_poll_interest[count] = interest;
        ++count;
    }

    if (timeout) {
        timeout_total_ms = (unsigned long long)timeout->tv_sec * 1000ULL +
            ((unsigned long long)timeout->tv_usec + 999ULL) / 1000ULL;
        timeout_ms = timeout_total_ms > 0x7fffffffULL ? 0x7fffffff :
            (int)timeout_total_ms;
    }

    FD_ZERO(readfds);
    FD_ZERO(writefds);
    FD_ZERO(errorfds);

    psp_poll_saw_nval = 0;
    psp_poll_saw_real = 0;
    result = sceNetInetPoll(psp_poll_fds, (size_t)count, timeout_ms);
    if (result >= 0) {
        for (fd = 0; fd < count; ++fd)
            ready += psp_map_poll_events(psp_poll_fds[fd].fd,
                psp_poll_interest[fd], psp_poll_fds[fd].revents,
                readfds, writefds, errorfds);
        /* Only placeholder readiness: every idle TLS/HTTP socket is
         * "ready" and its handler immediately re-arms.  Yield briefly so the
         * input and GU threads keep running instead of being starved. */
        if (ready && psp_poll_saw_nval && !psp_poll_saw_real)
            sceKernelDelayThread(2000);
        return ready;
    }

    {
        int net_errno = sceNetInetGetErrno();
        int saved_errno = net_errno ? net_errno : (errno ? errno : EIO);
        ++aggregate_failures;
        if (aggregate_failures <= 8 ||
            !(aggregate_failures & (aggregate_failures - 1))) {
            psp_diag_log("SELECT_POLL", "aggregate poll failed raw=%d net_errno=%d libc_errno=%d nfds=%d max_fd=%d timeout_ms=%d count=%u; probing descriptors individually",
                result, net_errno, errno, count, max_fd, timeout_ms, aggregate_failures);
            for (fd = 0; fd < count; ++fd) {
                int member = psp_poll_fds[fd].fd;
                psp_diag_log("SELECT_POLL", "member fd=%d interest=0x%02x read=%s write=%s error=%s data=%p",
                    member, psp_poll_interest[fd],
                    threads[member].read_name ? threads[member].read_name : "-",
                    threads[member].write_name ? threads[member].write_name : "-",
                    threads[member].error_name ? threads[member].error_name : "-",
                    threads[member].data);
            }
        }

        /* A single bad socket must not poison every connection. Probe each
         * registered fd with a one-entry poll. Valid/ready sockets continue;
         * EBADF is sent through that fd's existing handler to trigger its
         * ordinary connection cleanup path. */
        for (fd = 0; fd < count; ++fd) {
            struct SceNetInetPollfd probe;
            int probe_result;
            int probe_errno;
            int member = psp_poll_fds[fd].fd;
            probe.fd = member;
            probe.events = psp_poll_fds[fd].events;
            probe.revents = 0;
            probe_result = sceNetInetPoll(&probe, 1, 0);
            if (probe_result >= 0) {
                ++probed_ok;
                ready += psp_map_poll_events(member, psp_poll_interest[fd],
                    probe.revents, readfds, writefds, errorfds);
                continue;
            }
            probe_errno = sceNetInetGetErrno();
            if (!probe_errno) probe_errno = errno;
            ++single_probe_failures;
            if (single_probe_failures <= 8 ||
                !(single_probe_failures & (single_probe_failures - 1)))
                psp_diag_log("SELECT_POLL", "single-fd probe failed fd=%d errno=%d interest=0x%02x read=%s write=%s error=%s count=%u",
                    member, probe_errno, psp_poll_interest[fd],
                    threads[member].read_name ? threads[member].read_name : "-",
                    threads[member].write_name ? threads[member].write_name : "-",
                    threads[member].error_name ? threads[member].error_name : "-",
                    single_probe_failures);
            if (probe_errno == EBADF)
                ready += psp_map_poll_events(member, psp_poll_interest[fd],
                    SCE_NET_INET_POLLNVAL, readfds, writefds, errorfds);
        }
        if (ready) {
            psp_diag_log("SELECT_POLL", "individual poll recovery dispatched=%d valid_probes=%d aggregate_errno=%d",
                ready, probed_ok, saved_errno);
            return ready;
        }
        /* Individual probes use timeout=0, so a successful probe with no
         * readiness is NOT a timeout for the caller. Continue to the native
         * blocking select fallback below; returning here would make the main
         * loop spin continuously while aggregate poll is failing. */
        if (probed_ok && aggregate_failures <= 8)
            psp_diag_log("SELECT_POLL", "individual probes found no ready fd; using native blocking select fallback valid_probes=%d",
                         probed_ok);

        /* Last-resort socket wait: bypass newlib's select() wrapper and pass
         * the PSP SDK's native 32-bit timeval layout explicitly. This is the
         * documented sceNetInetSelect ABI and is useful if poll itself is
         * temporarily unavailable on a particular firmware/emulator. */
        {
            struct SceNetInetTimeval native_timeout;
            struct SceNetInetTimeval *native_timeout_ptr = NULL;
            int native_result;
            int fd_ready = 0;
            if (timeout) {
                unsigned long long total_us =
                    (unsigned long long)timeout->tv_sec * 1000000ULL +
                    (unsigned long long)timeout->tv_usec;
                native_timeout.tv_sec = (unsigned int)(total_us / 1000000ULL);
                native_timeout.tv_usec = (unsigned int)(total_us % 1000000ULL);
                native_timeout_ptr = &native_timeout;
            }
            FD_ZERO(readfds);
            FD_ZERO(writefds);
            FD_ZERO(errorfds);
            for (fd = 0; fd < count; ++fd) {
                int member = psp_poll_fds[fd].fd;
                unsigned char interest = psp_poll_interest[fd];
                if (interest & 0x01) FD_SET(member, readfds);
                if (interest & 0x02) FD_SET(member, writefds);
                if (interest & 0x04) FD_SET(member, errorfds);
            }
            native_result = sceNetInetSelect(max_fd, readfds, writefds,
                errorfds, native_timeout_ptr);
            if (native_result >= 0) {
                if (native_result == 0) {
                    FD_ZERO(readfds);
                    FD_ZERO(writefds);
                    FD_ZERO(errorfds);
                    return 0;
                }
                for (fd = 0; fd < max_fd; ++fd)
                    if (FD_ISSET(fd, readfds) || FD_ISSET(fd, writefds) ||
                        FD_ISSET(fd, errorfds)) ++fd_ready;
                if (fd_ready != native_result)
                    psp_diag_log("SELECT_POLL", "native select ready count reported=%d mapped_fds=%d; using fd-set count",
                        native_result, fd_ready);
                return fd_ready;
            }
            {
                int native_errno = sceNetInetGetErrno();
                int native_probe_ready = 0;
                unsigned int native_probe_failures = 0;
                psp_diag_log("SELECT_POLL", "native sceNetInetSelect fallback failed raw=%d net_errno=%d libc_errno=%d aggregate_errno=%d; probing descriptors individually",
                    native_result, native_errno, errno, saved_errno);

                /* The native select fallback can itself report EBADF when a
                 * single stale descriptor poisons the combined fd sets. Probe
                 * each socket with a zero timeout so that one stale fd can be
                 * sent to its own cleanup callback without discarding ready
                 * events from unrelated connections. */
                for (fd = 0; fd < count; ++fd) {
                    fd_set probe_read, probe_write, probe_error;
                    struct SceNetInetTimeval probe_timeout;
                    int member = psp_poll_fds[fd].fd;
                    unsigned char interest = psp_poll_interest[fd];
                    int probe_result, probe_errno;
                    int mapped = 0;
                    FD_ZERO(&probe_read);
                    FD_ZERO(&probe_write);
                    FD_ZERO(&probe_error);
                    if (interest & 0x01) FD_SET(member, &probe_read);
                    if (interest & 0x02) FD_SET(member, &probe_write);
                    if (interest & 0x04) FD_SET(member, &probe_error);
                    probe_timeout.tv_sec = 0;
                    probe_timeout.tv_usec = 0;
                    probe_result = sceNetInetSelect(member + 1,
                        &probe_read, &probe_write, &probe_error,
                        &probe_timeout);
                    if (probe_result >= 0) {
                        if (FD_ISSET(member, &probe_read)) {
                            FD_SET(member, readfds);
                            mapped = 1;
                        }
                        if (FD_ISSET(member, &probe_write)) {
                            FD_SET(member, writefds);
                            mapped = 1;
                        }
                        if (FD_ISSET(member, &probe_error)) {
                            FD_SET(member, errorfds);
                            mapped = 1;
                        }
                        if (mapped) ++native_probe_ready;
                    } else {
                        probe_errno = sceNetInetGetErrno();
                        if (!probe_errno) probe_errno = errno;
                        ++native_probe_failures;
                        if (probe_errno == EBADF) {
                            ready += psp_map_poll_events(member, interest,
                                SCE_NET_INET_POLLNVAL, readfds, writefds,
                                errorfds);
                        }
                        if (native_probe_failures <= 8 ||
                            !(native_probe_failures & (native_probe_failures - 1)))
                            psp_diag_log("SELECT_POLL", "native single-fd select probe failed fd=%d errno=%d interest=0x%02x read=%s write=%s error=%s count=%u",
                                member, probe_errno, interest,
                                threads[member].read_name ? threads[member].read_name : "-",
                                threads[member].write_name ? threads[member].write_name : "-",
                                threads[member].error_name ? threads[member].error_name : "-",
                                native_probe_failures);
                    }
                }
                if (native_probe_ready || ready) {
                    psp_diag_log("SELECT_POLL", "native individual recovery dispatched=%d ready_valid=%d invalid=%d",
                        native_probe_ready + ready, native_probe_ready, ready);
                    return native_probe_ready + ready;
                }
                errno = native_errno ? native_errno : saved_errno;
            }
        }
        return -1;
    }
}
#endif

int timer_id = 0;

struct timer {
	struct timer *next;
	struct timer *prev;
	ttime interval;
#ifdef PSP
	ttime original_interval;
	ttime due_at;
#endif
	void (*func)(void *);
	void *data;
	int id;
#ifdef PSP
	const char *func_name;
#endif
};

struct list_head timers = {&timers, &timers};

/* prototypes */
void signal_break(void *);
void got_signal(int);
void sigchld(void *);
void check_timers(void);
int check_signals(void);


ttime get_time(void)
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

long select_info(int type)
{
	int i = 0, j;
	struct cache_entry *ce;
	switch (type) {
		case CI_FILES:
			for (j = 0; j < FD_SETSIZE; j++)
				if (threads[j].read_func || threads[j].write_func || threads[j].error_func) i++;
			return i;
		case CI_TIMERS:
			foreach(ce, timers) i++;
			return i;
		default:
			internal("cache_info: bad request");
	}
	return 0;
}

struct bottom_half {
	struct bottom_half *next;
	struct bottom_half *prev;
	void (*fn)(void *);
	void *data;
#ifdef PSP
	const char *fn_name;
#endif
};

struct list_head bottom_halves = { &bottom_halves, &bottom_halves };

int register_bottom_half(void (*fn)(void *), void *data)
{
	struct bottom_half *bh;
	foreach(bh, bottom_halves) if (bh->fn == fn && bh->data == data) return 0;
	bh = mem_alloc(sizeof(struct bottom_half));
	bh->fn = fn;
	bh->data = data;
#ifdef PSP
	bh->fn_name = "unlabelled";
#endif
	add_to_list(bottom_halves, bh);
	return 0;
}

#ifdef PSP
int register_bottom_half_traced(void (*fn)(void *), void *data, const char *fn_name)
{
	struct bottom_half *bh;
	foreach(bh, bottom_halves) if (bh->fn == fn && bh->data == data) {
		bh->fn_name = fn_name;
		return 0;
	}
	register_bottom_half(fn, data);
	foreach(bh, bottom_halves) if (bh->fn == fn && bh->data == data) {
		bh->fn_name = fn_name;
		break;
	}
	return 0;
}
#endif

void unregister_bottom_half(void (*fn)(void *), void *data)
{
	struct bottom_half *bh;
	retry:
	foreach(bh, bottom_halves) if (bh->fn == fn && bh->data == data) {
		del_from_list(bh);
		mem_free(bh);
		goto retry;
	}
}

void check_bottom_halves(void)
{
	struct bottom_half *bh;
	void (*fn)(void *);
	void *data;
#ifdef PSP
	const char *fn_name;
#endif
	rep:
	if (list_empty(bottom_halves)) return;
	bh = bottom_halves.prev;
	fn = bh->fn;
	data = bh->data;
#ifdef PSP
	fn_name = bh->fn_name;
#endif
	del_from_list(bh);
	mem_free(bh);
#ifdef DEBUG_CALLS
	fprintf(stderr, "call: bh %p\n", fn);
#endif
#ifdef PSP
	{
		char detail[72];
		snprintf(detail, sizeof(detail), "data=%p", data);
		psp_diag_context_begin("BOTTOM_HALF", fn_name ? fn_name : "unlabelled", detail);
	}
#endif
	pr(fn(data)) {
#ifdef PSP
		psp_diag_context_end();
#endif
		free_list(bottom_halves); return;
	};
#ifdef PSP
	psp_diag_context_end();
#endif
#ifdef DEBUG_CALLS
	fprintf(stderr, "bh done\n");
#endif
	goto rep;
}

#define CHK_BH if (!list_empty(bottom_halves)) check_bottom_halves()
		
ttime last_time;

void check_timers(void)
{
	ttime interval = get_time() - last_time;
	struct timer *t;
	foreach(t, timers) t->interval -= interval;
#ifdef PSP
	if (interval >= 20)
		psp_diag_log("SELECT_GAP", "main-loop timer check gap_ms=%ld timer_count=%ld",
			(long)interval, (long)select_info(CI_TIMERS));
#endif
	/*ch:*/
	foreach(t, timers) if (t->interval <= 0) {
		/*struct timer *tt = t;
		del_from_list(tt);
		tt->func(tt->data);
		mem_free(tt);
		CHK_BH;
		goto ch;*/

		struct timer *tt;
#ifdef DEBUG_CALLS
		fprintf(stderr, "call: timer %p\n", t->func);
#endif
#ifdef PSP
		{
			char detail[144];
			snprintf(detail, sizeof(detail), "timer_id=%d interval_ms=%ld remaining_ms=%ld overdue_ms=%ld data=%p",
				t->id, (long)t->original_interval, (long)t->interval,
				(long)(get_time() - t->due_at), t->data);
			psp_diag_context_begin("TIMER", t->func_name ? t->func_name : "unlabelled", detail);
		}
#endif
		pr(t->func(t->data)) {
#ifdef PSP
			psp_diag_context_end();
#endif
			del_from_list((struct timer *)timers.next);
			return;
		}
#ifdef PSP
		psp_diag_context_end();
#endif
#ifdef DEBUG_CALLS
		fprintf(stderr, "timer done\n");
#endif
		CHK_BH;
		tt = t->prev;
		del_from_list(t);
		mem_free(t);
		t = tt;
	} else break;
	last_time += interval;
}

static int install_timer_internal(ttime t, void (*func)(void *), void *data,
#ifdef PSP
	const char *func_name
#else
	int unused_name
#endif
)
{
	struct timer *tm, *tt;
	tm = mem_alloc(sizeof(struct timer));
	tm->interval = t;
#ifdef PSP
	tm->original_interval = t;
	tm->due_at = get_time() + t;
#endif
	tm->func = func;
	tm->data = data;
	tm->id = timer_id++;
#ifdef PSP
	tm->func_name = func_name ? func_name : "unlabelled";
#else
	(void)unused_name;
#endif
	foreach(tt, timers) if (tt->interval >= t) break;
	add_at_pos(tt->prev, tm);
	return tm->id;
}

int install_timer(ttime t, void (*func)(void *), void *data)
{
#ifdef PSP
	return install_timer_internal(t, func, data, "unlabelled");
#else
	return install_timer_internal(t, func, data, 0);
#endif
}

#ifdef PSP
int install_timer_traced(ttime t, void (*func)(void *), void *data, const char *func_name)
{
	return install_timer_internal(t, func, data, func_name);
}
#endif

void kill_timer(int id)
{
	struct timer *tm;
	int k = 0;
	foreach(tm, timers) if (tm->id == id) {
		struct timer *tt = tm;
		del_from_list(tm);
		tm = tm->prev;
		mem_free(tt);
		k++;
	}
	if (!k) internal("trying to kill nonexisting timer");
	if (k >= 2) internal("more timers with same id");
}

void *get_handler(int fd, int tp)
{
	if (fd < 0 || fd >= FD_SETSIZE) {
		internal("get_handler: handle %d >= FD_SETSIZE %d", fd, FD_SETSIZE);
		return NULL;
	}
	switch (tp) {
		case H_READ:	return threads[fd].read_func;
		case H_WRITE:	return threads[fd].write_func;
		case H_ERROR:	return threads[fd].error_func;
		case H_DATA:	return threads[fd].data;
	}
	internal("get_handler: bad type %d", tp);
	return NULL;
}

void set_handlers(int fd, void (*read_func)(void *), void (*write_func)(void *), void (*error_func)(void *), void *data)
{
	if (fd < 0 || fd >= FD_SETSIZE) {
		internal("set_handlers: handle %d >= FD_SETSIZE %d", fd, FD_SETSIZE);
		return;
	}
	threads[fd].read_func = read_func;
	threads[fd].write_func = write_func;
	threads[fd].error_func = error_func;
	threads[fd].data = data;
#ifdef PSP
	threads[fd].read_name = read_func ? "unlabelled" : NULL;
	threads[fd].write_name = write_func ? "unlabelled" : NULL;
	threads[fd].error_name = error_func ? "unlabelled" : NULL;
#endif
	if (read_func) FD_SET(fd, &w_read);
	else {
		FD_CLR(fd, &w_read);
		FD_CLR(fd, &x_read);
	}
	if (write_func) FD_SET(fd, &w_write);
	else {
		FD_CLR(fd, &w_write);
		FD_CLR(fd, &x_write);
	}
	if (error_func) FD_SET(fd, &w_error);
	else {
		FD_CLR(fd, &w_error);
		FD_CLR(fd, &x_error);
	}
	if (read_func || write_func || error_func) {
		if (fd >= w_max) w_max = fd + 1;
	} else if (fd == w_max - 1) {
		int i;
		for (i = fd - 1; i >= 0; i--)
			if (FD_ISSET(i, &w_read) || FD_ISSET(i, &w_write) ||
			    FD_ISSET(i, &w_error)) break;
		w_max = i + 1;
	}
}

#ifdef PSP
void set_handlers_traced(int fd, void (*read_func)(void *),
	void (*write_func)(void *), void (*error_func)(void *), void *data,
	const char *read_name, const char *write_name, const char *error_name)
{
	set_handlers(fd, read_func, write_func, error_func, data);
	if (fd < 0 || fd >= FD_SETSIZE) return;
	threads[fd].read_name = read_func ? read_name : NULL;
	threads[fd].write_name = write_func ? write_name : NULL;
	threads[fd].error_name = error_func ? error_name : NULL;
}
#endif

#define NUM_SIGNALS	32

struct signal_handler {
	void (*fn)(void *);
	void *data;
	int critical;
};

int signal_mask[NUM_SIGNALS];
struct signal_handler signal_handlers[NUM_SIGNALS];

int signal_pipe[2];

void signal_break(void *data)
{
	char c;
	while (can_read(signal_pipe[0])) read(signal_pipe[0], &c, 1);
}

void got_signal(int sig)
{
	int sv_errno = errno;
		/*fprintf(stderr, "ERROR: signal number: %d", sig);*/
	if (sig >= NUM_SIGNALS || sig < 0) {
		/*error("ERROR: bad signal number: %d", sig);*/
		goto ret;
	}
	if (!signal_handlers[sig].fn) goto ret;
	if (signal_handlers[sig].critical) {
		signal_handlers[sig].fn(signal_handlers[sig].data);
		goto ret;
	}
	signal_mask[sig] = 1;
	ret:
#ifdef PSP
	/* PSP signal handlers are not installed in this port; no wakeup pipe is
	 * created. Keep the guard for any future direct got_signal() caller. */
	if (signal_pipe[1] >= 0 && can_write(signal_pipe[1]))
		write(signal_pipe[1], "x", 1);
#else
	if (can_write(signal_pipe[1])) write(signal_pipe[1], "x", 1);
#endif
	errno = sv_errno;
}

struct sigaction sa_zero;

void install_signal_handler(int sig, void (*fn)(void *), void *data, int critical)
{
	struct sigaction sa = sa_zero;
	if (sig >= NUM_SIGNALS || sig < 0) {
		internal("bad signal number: %d", sig);
		return;
	}
	if (!fn) sa.sa_handler = SIG_IGN;
	else sa.sa_handler = got_signal;
#ifndef PSP 
	sigfillset(&sa.sa_mask);
	sa.sa_flags = SA_RESTART;
	if (!fn) sigaction(sig, &sa, NULL);
	signal_handlers[sig].fn = fn;
	signal_handlers[sig].data = data;
	signal_handlers[sig].critical = critical;
	if (fn) sigaction(sig, &sa, NULL);
#endif
}

void interruptible_signal(int sig, int in)
{
	struct sigaction sa = sa_zero;
	if (sig >= NUM_SIGNALS || sig < 0) {
		internal("bad signal number: %d", sig);
		return;
	}
	if (!signal_handlers[sig].fn) return;
	sa.sa_handler = got_signal;
#ifndef PSP 
	sigfillset(&sa.sa_mask);
	if (!in) sa.sa_flags = SA_RESTART;
	sigaction(sig, &sa, NULL);
#endif
}

int check_signals(void)
{
	int i, r = 0;
	for (i = 0; i < NUM_SIGNALS; i++)
		if (signal_mask[i]) {
			signal_mask[i] = 0;
			if (signal_handlers[i].fn) {
#ifdef DEBUG_CALLS
				fprintf(stderr, "call: signal %d -> %p\n", i, signal_handlers[i].fn);
#endif
				pr(signal_handlers[i].fn(signal_handlers[i].data)) return 1;
#ifdef DEBUG_CALLS
				fprintf(stderr, "signal done\n");
#endif
			}
			CHK_BH;
			r = 1;
		}
	return r;
}

void sigchld(void *p)
{
#ifndef WNOHANG
	wait(NULL);
#else
#ifndef PSP
	while (waitpid(-1, NULL, WNOHANG) > 0) ;
#endif
#endif
}

void set_sigcld(void)
{
	install_signal_handler(SIGCHLD, sigchld, NULL, 1);
}

int terminate_loop = 0;

void select_loop(void (*init)(void))
{
	struct stat st;
#ifndef PSP
	if (stat(".", &st) && getenv("HOME")) chdir(getenv("HOME"));
#endif
	memset(&sa_zero, 0, sizeof sa_zero);
	memset(signal_mask, 0, sizeof signal_mask);
	memset(signal_handlers, 0, sizeof signal_handlers);
	FD_ZERO(&w_read);
	FD_ZERO(&w_write);
	FD_ZERO(&w_error);
	w_max = 0;
	last_time = get_time();
	signal(SIGPIPE, SIG_IGN);
#ifdef PSP
	/* install_signal_handler() intentionally does not install POSIX signal
	 * handlers on PSP, so the wakeup pipe can never be written. Do not register
	 * a non-socket pipe in the PSP socket poll set. */
	signal_pipe[0] = signal_pipe[1] = -1;
#else
	if (c_pipe(signal_pipe)) {
		error("ERROR: can't create pipe for signal handling");
		retval = RET_FATAL;
		return;
	}
	fcntl(signal_pipe[0], F_SETFL, O_NONBLOCK);
	fcntl(signal_pipe[1], F_SETFL, O_NONBLOCK);
	set_handlers(signal_pipe[0], signal_break, NULL, NULL, NULL);
#endif
	
	init();
	CHK_BH;
	while (!terminate_loop) {
#ifdef PSP
		jmp_buf oom_env;
		int oom_jump;
#endif
		int n, i;
		struct timeval tv;
		struct timeval *tm = NULL;
#ifdef PSP
		oom_jump = setjmp(oom_env);
		if (oom_jump) {
			nopr();
			psp_oom_loop_recovered();
			psp_oom_set_loop_env(NULL);
			continue;
		}
		psp_oom_set_loop_env(&oom_env);
#endif
		check_signals();
		check_timers();
		check_timers();
		check_timers();
		check_timers();
		if (!F) {
#ifdef PSP
			psp_diag_context_begin("MAIN_LOOP", "redraw_all_terminals", "select-loop terminal redraw");
#endif
			redraw_all_terminals();
#ifdef PSP
			psp_diag_context_end();
#endif
		}
		if (!list_empty(timers)) {
			ttime tt = ((struct timer *)timers.next)->interval + 1;
			if (tt < 0) tt = 0;
			tv.tv_sec = tt / 1000;
			tv.tv_usec = (tt % 1000) * 1000;
			tm = &tv;
		}
		memcpy(&x_read, &w_read, sizeof(fd_set));
		memcpy(&x_write, &w_write, sizeof(fd_set));
		memcpy(&x_error, &w_error, sizeof(fd_set));
		/*rep_sel:*/
		if (terminate_loop) break;
		if (!w_max && list_empty(timers)) {
			/*internal("select_loop: no more events to wait for");*/
			break;
		}
		if (check_signals()) {
			continue;
		}
			/*{
				int i;
				printf("\nR:");
				for (i = 0; i < 256; i++) if (FD_ISSET(i, &x_read)) printf("%d,", i);
				printf("\nW:");
				for (i = 0; i < 256; i++) if (FD_ISSET(i, &x_write)) printf("%d,", i);
				printf("\nE:");
				for (i = 0; i < 256; i++) if (FD_ISSET(i, &x_error)) printf("%d,", i);
				fflush(stdout);
			}*/
#ifdef DEBUG_CALLS
		fprintf(stderr, "select\n");
#endif
#ifdef PSP
		{
			unsigned long poll_started_us = psp_diag_time_us();
			n = psp_socket_poll(w_max, &x_read, &x_write, &x_error, tm);
			if ((unsigned long)(psp_diag_time_us() - poll_started_us) >= 20000UL)
				psp_diag_log("SELECT_WAIT", "sceNetInetPoll duration_us=%lu result=%d max_fd=%d timeout_ms=%ld",
					(unsigned long)(psp_diag_time_us() - poll_started_us), n,
					w_max, tm ? (long)(tv.tv_sec * 1000 + tv.tv_usec / 1000) : -1L);
		}
#else
		n = loop_select(w_max, &x_read, &x_write, &x_error, tm);
#endif
		if (n < 0) {
#ifdef DEBUG_CALLS
			fprintf(stderr, "select intr\n");
#endif
#ifdef PSP
			{
				static unsigned int poll_failures;
				int saved_errno = errno;
				++poll_failures;
				if (poll_failures <= 8 ||
				    !(poll_failures & (poll_failures - 1)))
					psp_diag_log("SELECT_POLL", "socket poll failure errno=%d count=%u; timers retained and loop will retry",
						saved_errno, poll_failures);
				/* A failed wait invalidates its returned fd sets. Never dispatch
				 * them. Back off briefly rather than spinning or abandoning sockets. */
				sceKernelDelayThread(1000);
				continue;
			}
#else
			if (errno != EINTR) error("ERROR: select failed: %d", errno);
			continue;
#endif
		}
#ifdef DEBUG_CALLS
		fprintf(stderr, "select done\n");
#endif
		check_signals();
		/*printf("sel: %d\n", n);*/
		check_timers();
		i = -1;
		while (n > 0 && ++i < w_max) {
			//printf("After select. n>0 returns %d", n);
			int k = 0;
			/*printf("C %d : %d,%d,%d\n",i,FD_ISSET(i, &w_read),FD_ISSET(i, &w_write),FD_ISSET(i, &w_error));
			printf("A %d : %d,%d,%d\n",i,FD_ISSET(i, &x_read),FD_ISSET(i, &x_write),FD_ISSET(i, &x_error));*/
			if (FD_ISSET(i, &x_read)) {
				if (threads[i].read_func) {
#ifdef DEBUG_CALLS
					fprintf(stderr, "call: read %d -> %p\n", i, threads[i].read_func);
#endif
#ifdef PSP
					{
						char detail[72];
						snprintf(detail, sizeof(detail), "fd=%d data=%p", i, threads[i].data);
						psp_diag_context_begin("FD_READ", threads[i].read_name ? threads[i].read_name : "unlabelled", detail);
					}
#endif
					pr(threads[i].read_func(threads[i].data)) {
#ifdef PSP
						psp_diag_context_end();
#endif
						continue;
					}
#ifdef PSP
					psp_diag_context_end();
#endif
#ifdef DEBUG_CALLS
					fprintf(stderr, "read done\n");
#endif
					CHK_BH;
				}
				k = 1;
			}
			if (FD_ISSET(i, &x_write)) {
				if (threads[i].write_func) {
#ifdef DEBUG_CALLS
					fprintf(stderr, "call: write %d -> %p\n", i, threads[i].write_func);
#endif
#ifdef PSP
					{
						char detail[72];
						snprintf(detail, sizeof(detail), "fd=%d data=%p", i, threads[i].data);
						psp_diag_context_begin("FD_WRITE", threads[i].write_name ? threads[i].write_name : "unlabelled", detail);
					}
#endif
					pr(threads[i].write_func(threads[i].data)) {
#ifdef PSP
						psp_diag_context_end();
#endif
						continue;
					}
#ifdef PSP
					psp_diag_context_end();
#endif
#ifdef DEBUG_CALLS
					fprintf(stderr, "write done\n");
#endif
					CHK_BH;
				}
				k = 1;
			}
			if (FD_ISSET(i, &x_error)) {
				if (threads[i].error_func) {
#ifdef DEBUG_CALLS
					fprintf(stderr, "call: error %d -> %p\n", i, threads[i].error_func);
#endif
#ifdef PSP
					{
						char detail[72];
						snprintf(detail, sizeof(detail), "fd=%d data=%p", i, threads[i].data);
						psp_diag_context_begin("FD_ERROR", threads[i].error_name ? threads[i].error_name : "unlabelled", detail);
					}
#endif
					pr(threads[i].error_func(threads[i].data)) {
#ifdef PSP
						psp_diag_context_end();
#endif
						continue;
					}
#ifdef PSP
					psp_diag_context_end();
#endif
#ifdef DEBUG_CALLS
					fprintf(stderr, "error done\n");
#endif
					CHK_BH;
				}
				k = 1;
			}
			n -= k;
		}
		nopr();
	}
#ifdef PSP
	psp_oom_set_loop_env(NULL);
#endif
#ifdef DEBUG_CALLS
	fprintf(stderr, "exit loop\n");
#endif
	nopr();
}
