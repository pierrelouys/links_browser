#ifndef LINKS2_PSP_DIAG_H
#define LINKS2_PSP_DIAG_H

#ifdef __cplusplus
extern "C" {
#endif

/* Persistent PSP diagnostics for input, cursor, callbacks, rendering, and networking. */
int psp_diag_init(void);
int psp_diag_redirect_stdio(void);
const char *psp_diag_path(void);
void psp_diag_log(const char *tag, const char *format, ...);
/* Main-loop callback context used to correlate delayed controller samples. */
void psp_diag_context_begin(const char *kind, const char *name, const char *detail);
void psp_diag_context_end(void);
void psp_diag_context_get(char *buffer, unsigned int capacity);
unsigned long psp_diag_time_us(void);
void psp_diag_close(void);

#ifdef __cplusplus
}
#endif

#endif /* LINKS2_PSP_DIAG_H */
