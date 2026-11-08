#ifndef LINKS2_WOLFSSL_SEED_H
#define LINKS2_WOLFSSL_SEED_H

/* Included before wolfSSL translation units by tools/build-wolfssl. */
#if defined(__PSP__) || defined(PSP)
#include <pspkernel.h>
/*
 * wolfSSL's RNG uses getpid() to detect a fork and reseed. PSP has no POSIX
 * process model; a kernel thread ID is the closest equivalent. The PSP build
 * is SINGLE_THREADED, so this remains stable for the lifetime of the RNG.
 */
#ifndef getpid
#define getpid sceKernelGetThreadId
#endif
#endif
extern int links2_tls_seed(unsigned char *out, unsigned int size);
extern long long links2_tls_time(void);
#ifndef XTIME
#define XTIME(t) ((time_t)links2_tls_time())
#endif

#endif
