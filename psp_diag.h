#ifndef LINKS2_PSP_DIAG_H
#define LINKS2_PSP_DIAG_H

#ifdef __cplusplus
extern "C" {
#endif

/* Focused persistent diagnostics for DNS, sockets and PSP thread lifecycle. */
int psp_diag_init(void);
int psp_diag_redirect_stdio(void);
const char *psp_diag_path(void);
void psp_diag_log(const char *tag, const char *format, ...);
void psp_diag_close(void);

#ifdef __cplusplus
}
#endif

#endif /* LINKS2_PSP_DIAG_H */
