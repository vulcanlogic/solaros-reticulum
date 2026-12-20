#pragma once

#include <cstddef>
#include <filesystem>

#include "esp_err.h"
#include "reticulum_rrcp.h"

/* RRCP engine on the Reticulum library process. See include/reticulum_rrcp.h
 * for the ABI contract; this header is internal to the module. */

esp_err_t solar_os_rrcp_start(const solar_os_reticulum_rrcp_config_v1_t *config);
esp_err_t solar_os_rrcp_stop(void);
void solar_os_rrcp_step(void);
esp_err_t solar_os_rrcp_status(char *buffer, size_t capacity);
esp_err_t solar_os_rrcp_ctl(const char *line);

namespace Rrcp {
class FileSystem;
}

/* The spool/share filesystem seam over the SolarOS fs service; one
 * instance for the library's lifetime. */
Rrcp::FileSystem *solar_os_rrcp_filesystem(void);
