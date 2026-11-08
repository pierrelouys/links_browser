/* connect.c
 * (c) 2002 Mikulas Patocka
 * This file is a part of the Links program, released under GPL.
 */

#include "links.h"
#ifdef PSP
#include "psp_diag.h"
#include "psp_net_compat.h"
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
/* wolfSSL's callbacks are driven by Links' existing fd event loop.  Do not
 * retry a failed TLS handshake by silently falling back to plaintext. */
static void psp_ssl_handshake_step(struct connection *c);

static void psp_ssl_handshake_step(struct connection *c)
{
    struct conn_info *b = (struct conn_info *)c->buffer;
    int fd, result, error;
    if (!b || !b->sock || !c->ssl || c->ssl == (SSL *)-1) {
        psp_diag_log("TLS_HANDSHAKE", "invalid handshake state c=%p ssl=%p buffer=%p",
            c, c ? c->ssl : NULL, c ? c->buffer : NULL);
        setcstate(c, S_SSL_ERROR);
        abort_connection(c);
        return;
    }
    fd = *b->sock;
    set_handlers(fd, NULL, NULL, NULL, NULL);
    result = wolfSSL_connect(c->ssl);
    if (result == WOLFSSL_SUCCESS) {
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
    error = wolfSSL_get_error(c->ssl, result);
    if (error == WOLFSSL_ERROR_WANT_READ) {
        psp_diag_log("TLS_HANDSHAKE", "pending WANT_READ fd=%d wolfssl_error=%d", fd, error);
        setcstate(c, S_SSL_NEG);
        /* Only read readiness drives a WANT_READ handshake retry. Socket
         * errors are surfaced by the actual recv() call inside wolfSSL. */
        set_handlers(fd, (void (*)(void *))psp_ssl_handshake_step, NULL, NULL, c);
        return;
    }
    if (error == WOLFSSL_ERROR_WANT_WRITE) {
        psp_diag_log("TLS_HANDSHAKE", "pending WANT_WRITE fd=%d wolfssl_error=%d", fd, error);
        setcstate(c, S_SSL_NEG);
        /* Do not arm exceptfds: PPSSPP can report it spuriously alongside
         * readable data, and SO_ERROR=0 is not a TLS failure. */
        set_handlers(fd, NULL, (void (*)(void *))psp_ssl_handshake_step, NULL, c);
        return;
    }
    psp_diag_log("TLS_HANDSHAKE", "failed host=%s fd=%d result=%d wolfssl_error=%d",
        c->url, fd, result, error);
    setcstate(c, S_SSL_ERROR);
    abort_connection(c);
}

static void psp_ssl_begin(struct connection *c)
{
    struct conn_info *b = (struct conn_info *)c->buffer;
    unsigned char *host;
    if (!b || !b->sock) {
        psp_diag_log("TLS_HANDSHAKE", "cannot start without connection info");
        setcstate(c, S_SSL_ERROR);
        abort_connection(c);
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
	{
		int flags = fcntl(s, F_GETFL, 0);
		int nonblock_result = (flags < 0) ? -1 : fcntl(s, F_SETFL, flags | O_NONBLOCK);
#ifdef PSP
		PSP_NET_LOG("[Links2 NET] nonblock setup fd=%d flags=%d result=%d errno=%d url=%s\n",
			s, flags, nonblock_result, errno, c->url);
#else
		(void)nonblock_result;
#endif
	}
	memset(&b->sa, 0, sizeof(struct sockaddr_in));
	b->sa.sin_family = PF_INET;
	b->sa.sin_addr.s_addr = b->addr;
	b->sa.sin_port = htons(b->port);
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
	if (err > 0) {
		PSP_NET_LOG("[Links2 NET] asynchronous connect failed fd=%d error=%d (%s) url=%s\n",
			fd, err, strerror(err), c->url);
		setcstate(c, -err);
		retry_connection(c);
	}
	else {
		PSP_NET_LOG("[Links2 NET] TCP connect completed fd=%d url=%s\n",
			fd, c->url);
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
	if (!(wb = c->buffer)) {
		internal("write socket has no buffer");
		setcstate(c, S_INTERNAL);
		abort_connection(c);
		return;
	}
	set_timeout(c);
	/*printf("ws: %d\n",wb->len-wb->pos);
	for (wr = wb->pos; wr < wb->len; wr++) printf("%c", wb->data[wr]);
	printf("-\n");*/

#ifdef HAVE_SSL
	if(c->ssl) {
		if ((wr = SSL_write(c->ssl, wb->data + wb->pos, wb->len - wb->pos)) <= 0) {
			int err = SSL_get_error(c->ssl, wr);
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
				psp_diag_log("TLS_IO", "SSL_write failed fd=%d result=%d wolfssl_error=%d host_url=%s",
					wb->sock, wr, err, c->url ? (const char *)c->url : "(null)");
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
			setcstate(c, wr ? -write_errno : S_CANT_WRITE);
			retry_connection(c);
			return;
		}

	/*printf("wr: %d\n", wr);*/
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
	if (!(rb = c->buffer)) {
		internal("read socket has no buffer");
		setcstate(c, S_INTERNAL);
		abort_connection(c);
		return;
	}
	set_handlers(rb->sock, NULL, NULL, NULL, NULL);
	if ((unsigned)rb->len > MAXINT - sizeof(struct read_buffer) - READ_SIZE) overalloc();
	rb = mem_realloc(rb, sizeof(struct read_buffer) + rb->len + READ_SIZE);
	c->buffer = rb;

#ifdef HAVE_SSL
	if(c->ssl) {
		if ((rd = SSL_read(c->ssl, rb->data + rb->len, READ_SIZE)) <= 0) {
			int err = SSL_get_error(c->ssl, rd);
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
			psp_diag_log("TLS_IO", "SSL_read failed fd=%d result=%d wolfssl_error=%d host_url=%s",
				rb->sock, rd, err, c->url ? (const char *)c->url : "(null)");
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
			setcstate(c, rd ? -read_errno : S_CANT_READ);
			/*mem_free(rb);*/
			retry_connection(c);
			return;
		}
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
