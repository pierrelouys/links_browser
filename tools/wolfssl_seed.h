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
#include <time.h>
extern int links2_tls_seed(unsigned char *out, unsigned int size);
/* XTIME follows the standard time_t XTIME(time_t *) contract. The PSP
 * implementation obtains UTC wall-clock time from sceRtc, not kernel uptime. */
extern time_t links2_tls_time(time_t *timer);
#ifndef XTIME
#define XTIME(t) links2_tls_time(t)
#endif

#endif
