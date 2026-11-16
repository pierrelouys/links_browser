#ifndef LINKS2_PSP_OOM_H
#define LINKS2_PSP_OOM_H

#ifdef PSP
#include <stddef.h>
#include <setjmp.h>

#ifdef __cplusplus
extern "C" {
#endif

struct session;

void psp_oom_init(void);
void psp_oom_shutdown(void);
void *psp_oom_malloc(size_t size, const char *file, int line);
void *psp_oom_calloc(size_t size, const char *file, int line);
void *psp_oom_realloc(void *ptr, size_t size, const char *file, int line);
void psp_oom_raise(const char *operation, size_t size, const char *file, int line);
void psp_oom_note_request(struct session *ses, const unsigned char *url,
                          unsigned long request_id);
int psp_oom_pending(void);
void psp_oom_set_loop_env(jmp_buf *env);
void psp_oom_jump_to_loop(void);
void psp_oom_loop_recovered(void);
void psp_oom_release_prot_frame(void);
void psp_oom_rethrow(void) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif
#endif /* PSP */
#endif /* LINKS2_PSP_OOM_H */
