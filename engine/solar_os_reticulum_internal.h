#pragma once

#include <microReticulum.h>

#include <stdbool.h>

/* Internal accessors to the Reticulum engine state for sibling engine
 * files (solar_os_rrcp). The instances live in solar_os_reticulum.cpp's
 * anonymous namespace; the pointers are stable for the library's
 * lifetime but the Reticulum object is only usable between start() and
 * stop(). */

#ifdef __cplusplus
extern "C" {
#endif

RNS::Reticulum *solar_os_reticulum_rns(void);
RNS::Identity *solar_os_reticulum_identity(void);
bool solar_os_reticulum_identity_ready(void);
bool solar_os_reticulum_running(void);

#ifdef __cplusplus
}
#endif
