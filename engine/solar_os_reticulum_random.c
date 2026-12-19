#include "solar_os_reticulum_random.h"
#include "reticulum_host.h"
#include "solar_os_native_support.h"

esp_err_t solar_os_reticulum_random_reseed(void)
{
    return solar_os_native_callback_result(reticulum_crypto()->secure_random_reseed());
}

esp_err_t solar_os_reticulum_random(uint8_t *out, size_t len)
{
    return solar_os_native_callback_result(reticulum_crypto()->secure_random(out, len));
}
