#ifndef LINKS2_PSP_MEMORY_H
#define LINKS2_PSP_MEMORY_H

#ifdef __cplusplus
extern "C" {
#endif

void psp_memory_init(void);
void psp_memory_shutdown(void);
int psp_memory_get_available(unsigned int *bytes);
unsigned int psp_memory_generation(void);
void psp_memory_status_poll_init(void);

#ifdef __cplusplus
}
#endif

#endif /* LINKS2_PSP_MEMORY_H */
