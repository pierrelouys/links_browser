#ifndef LINKS2_PSP_DIAG_H
#define LINKS2_PSP_DIAG_H

#ifdef __cplusplus
extern "C" {
#endif

/* Persistent PSP diagnostics for input, cursor, callbacks, rendering, and networking. */
int psp_diag_init(void);
/* Master logging switch (config option "logging", default on). */
extern int psp_logging;
/* Applies psp_logging at run time: closes the log when off, reopens it when on. */
void psp_diag_apply_setting(void);
int psp_diag_redirect_stdio(void);
const char *psp_diag_path(void);
void psp_diag_log(const char *tag, const char *format, ...);
/* Main-loop callback context used to correlate delayed controller samples. */
void psp_diag_context_begin(const char *kind, const char *name, const char *detail);
void psp_diag_context_end(void);
void psp_diag_context_get(char *buffer, unsigned int capacity);
unsigned long psp_diag_time_us(void);
/* Runtime-only network diagnostics; these observe but never alter connectivity. */
void psp_network_log_state(const char *reason);
void psp_network_diag_start(void);
void psp_network_diag_stop(void);
void psp_network_diag_http_success(const char *url);
void psp_network_diag_watchdog_start(void);
void psp_network_diag_watchdog_stop(void);
void psp_network_diag_dns_begin(const char *hostname);
void psp_network_diag_dns_end(const char *hostname, int result, unsigned long elapsed_us);
void psp_network_diag_socket_open(int fd, const char *url);
void psp_network_diag_socket_target(int fd, unsigned int address, int port, const char *url);
void psp_network_diag_socket_close(int fd);
void psp_network_diag_socket_probe(const char *operation, int fd, const char *url);
void psp_network_diag_socket_error(const char *operation, int fd, int io_result,
    int error, int stack_error, int requested, const char *url);
void psp_network_diag_socket_success(const char *operation, int fd, int bytes);
void psp_diag_close(void);

#ifdef __cplusplus
}
#endif

#endif /* LINKS2_PSP_DIAG_H */
