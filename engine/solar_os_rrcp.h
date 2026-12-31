#pragma once

#include <cstddef>
#include <string>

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

/* Resources currently in flight across the RRCP transport, in either
 * direction. The reticulum loop reads this to yield proof-of-work stamp
 * mining while a bulk transfer owns the link. */
unsigned solar_os_rrcp_active_resources(void);

/* Resources currently in flight across the RRCP transport, in either
 * direction. The reticulum loop reads this to yield proof-of-work stamp
 * mining while a bulk transfer owns the link. */
unsigned solar_os_rrcp_active_resources(void);

/* The provisioning root: the directory that holds the out-of-band
 * provisioning pair (cap-salt, owner-key, owner-pub, caps). The explicit
 * config root wins; otherwise the RRCP spool layout applies
 * (<spool>/state). The worker pins the root to internal flash before
 * start() when the default volume is removable, so private key material
 * never rides the share volume. */
std::string solar_os_rrcp_provisioning_root(
    const solar_os_reticulum_rrcp_config_v1_t &config);
