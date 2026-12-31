#pragma once

#include <stddef.h>

/* RRCP spool control service — the SolarOS face of the vendored RRCP C++
 * engine (vendor/rrcp, SPEC.md). One RRCP node runs inside the Reticulum
 * library process: it shares the module's Reticulum stack and identity
 * (no second stack may claim the radio), and owns one spool directory
 * (RRCP SPEC.md §2) and one synced share (the embedded tier mounts a
 * single share, NodeOptions' design).
 *
 * Every function must be called after the Reticulum worker has started
 * (job start reticulum); start() fails otherwise. The config strings are
 * borrowed for the duration of the call; the engine copies what it
 * stores (the provisioning root in the status snapshot). */

#define SOLAR_OS_RETICULUM_RRCP_ABI 0x52524350U /* "RRCP" */

/* One mounted share: the daemon's ``[share:NAME]`` config section. One
 * node keeps one identity, one transport destination, and one spool;
 * every share mounts into the same handler map. */
typedef struct {
    const char *share;         /* share slug; Dacar object rrcp:sync:<share> */
    const char *share_root;    /* absolute synced directory */
    const char *peer;          /* per-share proactive peer hash; empty = the
                                * global --peer default, or passive */
} solar_os_reticulum_rrcp_share_v1_t;

typedef struct {
    const char *spool;         /* absolute spool root, e.g. /sys/spool/rrcp */
    const solar_os_reticulum_rrcp_share_v1_t *shares; /* at least one */
    size_t share_count;
    const char *node_name;     /* version-vector node name; empty = first share */
    const char *peer;          /* 64-hex global proactive peer; empty = passive */
    const char *max_grade;     /* RRCP §2.2 grade letter; empty = "z" */
    /* Provisioning: exactly one of the two modes below. With neither, the
     * node mints its own grants as the share owner (self-mint), and an
     * absent salt is generated once and persisted to <spool>/state/cap-salt. */
    const char *owner_key_hex; /* 128-hex full RNS private key: mint mode; empty = provision */
    const char *owner_pub_hex; /* 128-hex full RNS public key: provision mode owner */
    const char *salt_hex;      /* 64-hex namespace privacy salt; empty = fail closed (except self-mint) */
    const char *caps;          /* newline-separated provisioned cap tokens, or empty;
                                * entries may be share-labeled (notes/write=TOKEN) */
    /* Sneakernet CLA (RRCP SPEC §4.3): absolute path of the removable-media
     * tray, e.g. /sdcard/rrcp — envelopes are unloaded from and loaded onto
     * <media>/in. Empty disables the bearer. */
    const char *media;
    /* Provisioning root: where the out-of-band provisioning pair lives
     * (owner-key, owner-pub, caps, cap-salt). Empty keeps the RRCP spool
     * layout (<spool>/state). A caller with a removable default volume
     * pins this to internal flash, so private key material never rides
     * the share volume. */
    const char *provisioning;
} solar_os_reticulum_rrcp_config_v1_t;

typedef struct {
    uint32_t abi_version, struct_size;
    /* Build the spool tree, load the share index, and mount the node. */
    int (*start)(const solar_os_reticulum_rrcp_config_v1_t *config);
    /* Drop all RRCP state; the spool files remain. */
    int (*stop)(void);
    /* One daemon iteration: announce, prune, dial, scan, drain, custody. */
    void (*step)(void);
    /* Render the SPEC §7.1 ndb snapshot; 0 on success. */
    int (*status)(char *buffer, size_t capacity);
    /* Run one SPEC §7.2 control line: sync <share>, kick, grade <id> <g>,
     * cancel <id>. Unknown verbs return SOLAR_OS_NATIVE_ERROR_INVALID_ARG. */
    int (*ctl)(const char *line);
} reticulum_rrcp_v1_t;
