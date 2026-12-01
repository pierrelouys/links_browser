#ifndef PSP_KIRK_H
#define PSP_KIRK_H
/* Loads the embedded KIRK kernel helper. Returns 0 on success. */
int psp_kirk_init(void);
/* Fills out[0..size) from KIRK command 0x0F. Returns 0 on success. */
int psp_kirk_random(unsigned char *out, unsigned int size);
#endif
