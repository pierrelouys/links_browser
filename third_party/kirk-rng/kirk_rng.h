#ifndef LINKS2_KIRK_RNG_H
#define LINKS2_KIRK_RNG_H
#ifdef __cplusplus
extern "C" {
#endif
/* Kernel helper export (module "kirkrng"): one KIRK command 0x0F, 20 bytes. */
int kirk_trng_once(unsigned char *user_output);
#ifdef __cplusplus
}
#endif
#endif
