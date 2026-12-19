#pragma once
#include "solar_os_native_crypto_abi.h"
#include "solar_os_native_fs_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

const solar_os_native_fs_api_v1_t *reticulum_fs(void);
const solar_os_native_crypto_api_v1_t *reticulum_crypto(void);
void reticulum_log_time(char *buffer, size_t capacity);

#ifdef __cplusplus
}
#endif
