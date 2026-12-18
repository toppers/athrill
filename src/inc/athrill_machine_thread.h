#ifndef ATHRILL_MACHINE_THREAD_H
#define ATHRILL_MACHINE_THREAD_H

#ifdef __cplusplus
extern "C" {
#endif

void *athrill_current_thread_machine(void);
void *athrill_exchange_thread_machine(void *machine);
void athrill_bind_terminate_thread(void);
int athrill_machine_register_device_cleanup(void *machine, void (*cleanup)(void *), void *context);

#ifdef __cplusplus
}
#endif

#endif
