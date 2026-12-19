#pragma once

#include "solar_os_native_service_abi.h"

#define SOLAR_OS_RETICULUM_PROVIDER_ID "messaging-reticulum"
#define SOLAR_OS_RETICULUM_CONTROL_ABI 0x524e5301U
#define SOLAR_OS_RETICULUM_JOB_ID "reticulum-worker"
#define SOLAR_OS_RETICULUM_JOB_NAME "reticulum"

typedef struct {
    int (*write)(const char *bytes, size_t size, void *user);
    void *user;
} reticulum_console_t;

/* The command borrows its output channel during this call. A worker retains
 * its library lease until stop has finished and the worker has been joined. */
typedef struct {
    uint32_t abi_version, struct_size;
    int (*command)(const reticulum_console_t *console, int argc, char **argv);
    int (*start)(const char *host, uint16_t port, const char *radio, const char *profile);
    void (*step)(void);
    int (*stop)(void);
    void (*start_error)(char *buffer, size_t size);
} reticulum_control_v1_t;

#ifdef __cplusplus
void solar_os_reticulum_command(const reticulum_console_t *console, int argc, char **argv);
#endif
