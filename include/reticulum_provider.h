#pragma once

#include "esp_err.h"
#include "solar_os_native_message_provider_abi.h"

esp_err_t reticulum_node_register(const solar_os_native_message_provider_api_v1_t *provider,
                                 solar_os_native_handle_t lease);
esp_err_t reticulum_node_unregister(void);
