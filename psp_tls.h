#ifndef LINKS2_PSP_TLS_H
#define LINKS2_PSP_TLS_H

#include <time.h>

/* Links' existing SSL-facing code is kept, but PSP uses wolfSSL's native API
 * and PSP socket callbacks instead of OpenSSL/BSD BIOs. */
/* Links config.h defines G for its graphics backend. wolfSSL's ECC headers
 * use G as a parameter name, so keep that macro out of wolfSSL's declarations. */
#ifdef G
#pragma push_macro("G")
#undef G
#define LINKS2_RESTORE_GRAPHICS_G
#endif
#include <wolfssl/options.h>
/*
 * Allegrex uses the o32 ABI: long is 32-bit and long long is 64-bit.
 * wolfSSL's generated options.h can undefine configure-time SIZEOF_* values
 * when this header is consumed by the application (rather than while building
 * wolfSSL itself). Reassert the target ABI after options.h and before ssl.h
 * pulls in wolfcrypt/types.h, which validates CTC_SETTINGS at preprocessing
 * time. Do not use the host compiler's sizes here.
 */
#ifdef SIZEOF_LONG
#undef SIZEOF_LONG
#endif
#define SIZEOF_LONG 4
#ifdef SIZEOF_LONG_LONG
#undef SIZEOF_LONG_LONG
#endif
#define SIZEOF_LONG_LONG 8
#include <wolfssl/ssl.h>
#ifdef LINKS2_RESTORE_GRAPHICS_G
#pragma pop_macro("G")
#undef LINKS2_RESTORE_GRAPHICS_G
#endif

typedef WOLFSSL SSL;

#define SSL_read wolfSSL_read
#define SSL_write wolfSSL_write
#define SSL_get_error wolfSSL_get_error
#define SSL_free wolfSSL_free
#define SSL_ERROR_NONE WOLFSSL_ERROR_NONE
#define SSL_ERROR_WANT_READ WOLFSSL_ERROR_WANT_READ
#define SSL_ERROR_WANT_WRITE WOLFSSL_ERROR_WANT_WRITE
#define SSL_ERROR_SYSCALL WOLFSSL_ERROR_SYSCALL
#define SSL_ERROR_ZERO_RETURN WOLFSSL_ERROR_ZERO_RETURN

#ifdef __cplusplus
extern "C" {
#endif

/* Called once by the EBOOT main thread before network use. A small PSP-local
 * seed mixer feeds wolfSSL's own DRBG; no controller sweep or extra worker. */
int psp_tls_init(void);
void psp_tls_finish(void);
/* socket_fd is passed by value; wolfSSL keeps it as an opaque session context. */
SSL *psp_tls_new_client(const char *hostname, int socket_fd);

/* wolfSSL XTIME hook: UTC Unix time from the PSP RTC for X.509 validity
 * checks. USER_TICKS timeout/ticket hooks below remain monotonic. */
time_t links2_tls_time(time_t *timer);
unsigned int LowResTimer(void);
long long TimeNowInMilliseconds(void);

#ifdef __cplusplus
}
#endif

#endif /* LINKS2_PSP_TLS_H */
