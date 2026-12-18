#ifndef ATHRILL_MACHINE_THREAD_H
#define ATHRILL_MACHINE_THREAD_H

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

void *athrill_current_thread_machine(void);
void *athrill_exchange_thread_machine(void *machine);
void athrill_bind_terminate_thread(void);
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
int athrill_machine_is_process(void *machine);
int athrill_machine_stop_requested(void *machine);
FILE *athrill_machine_diagnostics(void *machine);
int target_machine_validate_config(void *machine, void *process_state_plugin);
void target_machine_finish(void);
void target_machine_destroy(void);
#endif
int athrill_machine_console_write(void *machine, unsigned int channel, unsigned char data);
int athrill_machine_register_device_cleanup(void *machine, void (*cleanup)(void *), void *context);

#ifdef __cplusplus
}
#endif

#endif
