#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Reticulum reseeds the host generator at each start. */
esp_err_t solar_os_reticulum_random_reseed(void);

/* Fills out with len random bytes, seeding first if needed. */
esp_err_t solar_os_reticulum_random(uint8_t *out, size_t len);

#ifdef __cplusplus
}
#endif
