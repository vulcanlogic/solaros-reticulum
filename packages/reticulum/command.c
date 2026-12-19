#include "reticulum_client.h"

static int write_console(const char *text, size_t size, void *user)
{
    const solar_os_native_host_api_v1_t *host = user;
    return host->write_utf8(text, size);
}

int app_main(int argc, char **argv)
{
    const solar_os_native_host_api_v1_t *host = solar_os_native_host_get(
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_host_api_v1_t, get_service));
    if (!host || !host->write_utf8) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    const solar_os_native_library_service_api_v1_t *libraries;
    const reticulum_control_v1_t *control;
    solar_os_native_handle_t lease;
    const int opened = reticulum_open_control(host->get_service, &libraries, &lease, &control);
    if (opened != SOLAR_OS_NATIVE_OK) {
        static const char message[] = "Reticulum provider unavailable. Install the reticulum package for this firmware.\n";
        host->write_utf8(message, sizeof(message) - 1);
        return opened;
    }
    const reticulum_console_t console = {write_console, (void *)host};
    const int result = control->command(&console, argc, argv);
    (void)libraries->release(lease);
    return result;
}
