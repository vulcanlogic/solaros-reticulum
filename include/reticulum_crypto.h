#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define RETICULUM_SHA256_SIZE 32U

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uintptr_t handle;
} reticulum_sha256_t;

esp_err_t reticulum_random_bytes(uint8_t *out, size_t size);

void reticulum_sha256_init(reticulum_sha256_t *state);
void reticulum_sha256_free(reticulum_sha256_t *state);
esp_err_t reticulum_sha256_start(reticulum_sha256_t *state);
esp_err_t reticulum_sha256_update(reticulum_sha256_t *state, const void *bytes, size_t size);
esp_err_t reticulum_sha256_finish(reticulum_sha256_t *state, uint8_t digest[32]);
esp_err_t reticulum_sha256_clone(reticulum_sha256_t *target, const reticulum_sha256_t *source);

#ifdef __cplusplus
}
#endif
