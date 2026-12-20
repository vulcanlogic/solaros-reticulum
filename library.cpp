#include <pthread.h>

#include "solar_os_lxmf.h"
#include "solar_os_reticulum.h"
extern "C" {
#include "solar_os_log.h"
}
#include "reticulum_control.h"
#include "reticulum_provider.h"
#include "reticulum_rrcp.h"
#include "solar_os_rrcp.h"
#include "solar_os_native_client.h"
#include "solar_os_native_message_provider_abi.h"
#include "solar_os_native_support.h"

extern "C" int solar_os_reticulum_services_bind(solar_os_native_lookup_fn lookup);
extern "C" int solar_os_espdl_port_bind(const solar_os_native_library_host_api_v1_t *host);
extern "C" void solar_os_espdl_port_cleanup(void);
extern "C" void solar_os_espdl_port_leave_task(void);
extern "C" void __register_frame_info(const void *, void *);
extern "C" void *__deregister_frame_info(const void *);
extern "C" void __cxa_finalize(void *);
extern "C" void *__dso_handle;
extern "C" unsigned char __module_eh_start[];
extern "C" void (*__module_ctor_start[])(), (*__module_ctor_end[])();
extern "C" void (*__module_dtor_start[])(), (*__module_dtor_end[])();
extern "C" esp_err_t solar_os_lxmf_shutdown(void);

namespace {

pthread_mutex_t init_lock = PTHREAD_MUTEX_INITIALIZER;
bool frames_registered;
bool initialized;
alignas(16) unsigned char exception_frames[128];

/* No exception or exception TLS state crosses a C ABI boundary. */
struct ExceptionScope {
    ~ExceptionScope() { solar_os_espdl_port_leave_task(); }
};

template <auto Function, typename Result, typename... Args>
Result error_call(Args... args)
{
    ExceptionScope scope;
    try {
        return Function(args...);
    } catch (...) {
        return static_cast<Result>(ESP_FAIL);
    }
}

template <auto Function, typename... Args>
void void_call(Args... args)
{
    ExceptionScope scope;
    try {
        Function(args...);
    } catch (...) {
        SOLAR_OS_LOGE("reticulum", "provider operation failed");
    }
}

int initialize()
{
    if (pthread_mutex_lock(&init_lock) != 0) return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
    if (!frames_registered) {
        ExceptionScope scope;
        __register_frame_info(__module_eh_start, exception_frames);
        frames_registered = true;
        try {
            for (auto ctor = __module_ctor_start; ctor < __module_ctor_end; ++ctor) {
                if (*ctor && reinterpret_cast<uintptr_t>(*ctor) != UINT32_MAX) (*ctor)();
            }
            initialized = true;
        } catch (...) {
            SOLAR_OS_LOGE("reticulum", "provider initialization failed");
        }
    }
    const int result = initialized ? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_FAILED;
    pthread_mutex_unlock(&init_lock);
    return result;
}

esp_err_t start(const solar_os_reticulum_config_t *config)
{
    const esp_err_t error = error_call<solar_os_lxmf_init, esp_err_t>();
    return error == ESP_OK ? error_call<solar_os_reticulum_start, esp_err_t>(config) : error;
}

int shutdown()
{
    if (initialized) {
        if (error_call<solar_os_reticulum_stop, esp_err_t>() != ESP_OK ||
            error_call<solar_os_lxmf_shutdown, esp_err_t>() != ESP_OK ||
            error_call<reticulum_node_unregister, esp_err_t>() != ESP_OK ||
            solar_os_lxmf_settings_close() != ESP_OK) {
            return SOLAR_OS_NATIVE_ERROR_BUSY;
        }
        for (auto dtor = __module_dtor_end; dtor != __module_dtor_start;) {
            --dtor;
            if (*dtor && reinterpret_cast<uintptr_t>(*dtor) != UINT32_MAX) (*dtor)();
        }
    }
    if (frames_registered) {
        __cxa_finalize(__dso_handle);
        __deregister_frame_info(__module_eh_start);
    }
    solar_os_espdl_port_cleanup();
    return SOLAR_OS_NATIVE_OK;
}

int command(const reticulum_console_t *console, int argc, char **argv)
{
    if (!initialized) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
    if (!console || !console->write || argc < 1 || !argv) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    ExceptionScope scope;
    try {
        solar_os_reticulum_command(console, argc, argv);
        return SOLAR_OS_NATIVE_OK;
    } catch (...) {
        return SOLAR_OS_NATIVE_ERROR_FAILED;
    }
}

int start_worker(const char *host, uint16_t port, const char *radio, const char *profile)
{
    if (!initialized) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
    const solar_os_reticulum_config_t config = {.host = host, .port = port, .radio = radio, .profile = profile};
    return solar_os_native_result_value(start(&config));
}

int stop_worker()
{
    return solar_os_native_result_value(error_call<solar_os_reticulum_stop, esp_err_t>());
}

int discover(solar_os_native_handle_t lease)
{
    const int result = initialize();
    return result == SOLAR_OS_NATIVE_OK ?
        solar_os_native_result_value(error_call<solar_os_lxmf_discover, esp_err_t>(lease)) : result;
}

const reticulum_control_v1_t control = {
    .abi_version = SOLAR_OS_RETICULUM_CONTROL_ABI, .struct_size = sizeof(control),
    .command = command, .start = start_worker,
    .step = void_call<solar_os_reticulum_loop_once>, .stop = stop_worker,
    .start_error = void_call<solar_os_reticulum_start_error>,
};

const solar_os_native_message_provider_discovery_v1_t discovery = {
    SOLAR_OS_NATIVE_MESSAGE_PROVIDER_DISCOVERY_ABI, sizeof(discovery), discover,
};

int rrcp_start_call(const solar_os_reticulum_rrcp_config_v1_t *config)
{
    if (!initialized) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
    const int result = solar_os_native_result_value(error_call<
        solar_os_rrcp_start, esp_err_t>(config));
    return result == ESP_ERR_INVALID_STATE ? SOLAR_OS_NATIVE_ERROR_INVALID_STATE : result;
}

int rrcp_stop_call()
{
    return solar_os_native_result_value(error_call<solar_os_rrcp_stop, esp_err_t>());
}

void rrcp_step_call()
{
    solar_os_rrcp_step();
}

int rrcp_status_call(char *buffer, size_t capacity)
{
    if (!initialized) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
    return solar_os_native_result_value(error_call<
        solar_os_rrcp_status, esp_err_t>(buffer, capacity));
}

int rrcp_ctl_call(const char *line)
{
    if (!initialized) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
    return solar_os_native_result_value(error_call<solar_os_rrcp_ctl, esp_err_t>(line));
}

const reticulum_rrcp_v1_t rrcp = {
    .abi_version = SOLAR_OS_RETICULUM_RRCP_ABI, .struct_size = sizeof(rrcp),
    .start = rrcp_start_call, .stop = rrcp_stop_call, .step = rrcp_step_call,
    .status = rrcp_status_call, .ctl = rrcp_ctl_call,
};

int select_api(uint32_t version, uint32_t size, const void **table)
{
    if (version == discovery.abi_version && size <= sizeof(discovery)) *table = &discovery;
    else if (version == control.abi_version && size <= sizeof(control)) *table = &control;
    else if (version == rrcp.abi_version && size <= sizeof(rrcp)) *table = &rrcp;
    else return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    return SOLAR_OS_NATIVE_OK;
}

} // namespace

extern "C" int app_main(int, char **)
{
    const auto *host = solar_os_native_library_host_v1();
    if (!host || solar_os_espdl_port_bind(host) != SOLAR_OS_NATIVE_OK ||
        solar_os_reticulum_services_bind(host->get_service) != SOLAR_OS_NATIVE_OK) {
        return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    }
    const solar_os_native_library_versioned_descriptor_v1_t descriptor = {
        {SOLAR_OS_NATIVE_LIBRARY_LIFECYCLE_ABI, sizeof(descriptor),
         SOLAR_OS_RETICULUM_PROVIDER_ID, "Reticulum and LXMF provider",
         reinterpret_cast<const solar_os_native_library_api_header_v1_t *>(&control), shutdown},
        select_api,
    };
    return host->register_library(&descriptor.base);
}
