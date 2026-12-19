#pragma once

#include "reticulum_control.h"
#include "solar_os_native_client.h"
#include "solar_os_native_message_provider_abi.h"

static inline int reticulum_open_control(solar_os_native_lookup_fn lookup,
    const solar_os_native_library_service_api_v1_t **libraries,
    solar_os_native_handle_t *lease, const reticulum_control_v1_t **control)
{
    *control = NULL;
    *lease = 0;
    *libraries = solar_os_native_library_get(lookup, SOLAR_OS_NATIVE_THROUGH(
        solar_os_native_library_service_api_v1_t, release));
    if (!*libraries) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;

    solar_os_native_handle_t discovery_lease;
    const void *table = NULL;
    int result = (*libraries)->acquire(SOLAR_OS_RETICULUM_PROVIDER_ID,
        SOLAR_OS_NATIVE_MESSAGE_PROVIDER_DISCOVERY_ABI,
        sizeof(solar_os_native_message_provider_discovery_v1_t), &discovery_lease, &table);
    if (result != SOLAR_OS_NATIVE_OK) return result;
    const solar_os_native_message_provider_discovery_v1_t *discovery = table;
    result = discovery->discover(discovery_lease);
    if (result == SOLAR_OS_NATIVE_OK) {
        result = (*libraries)->acquire(SOLAR_OS_RETICULUM_PROVIDER_ID,
            SOLAR_OS_RETICULUM_CONTROL_ABI, sizeof(**control), lease, &table);
        if (result == SOLAR_OS_NATIVE_OK) *control = table;
    }
    (void)(*libraries)->release(discovery_lease);
    return result;
}
