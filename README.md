# Reticulum for SolarOS

The ESP32-S3 bundle packages microReticulum, TCP and LoRa transports, the
LXMF messaging provider, and the RRCP spool and folder-sync engine for
SolarOS. Run `pkg install reticulum` from a matching SolarOS 5.0.0 catalog.
This installs the `reticulum` shell command, the worker for
`job start reticulum`, and the `messaging-reticulum` library. The worker
holds a provider lease through shutdown. The library uses the SolarOS TCP,
radio, contacts, credentials, filesystem, device identity, log, and
messaging services. LXMF classes and profiles use the native provider API.
Runtime and cryptographic operations use versioned SolarOS services. The
RRCP engine shares the worker's Reticulum stack and is operated with
`reticulum rrcp`; see [RRCP integration](docs/rrcp.md).

After installing a matching module, use **Messages → Add instance → LXMF
(Reticulum)** to configure an identity. Use **Start worker** in **Connections**
to configure and start the transport. The firmware manual covers shell commands
and transport configuration. [SolarOS Reticulum manual](https://github.com/nilseuropa/solar_os/blob/main/doc/manual/reticulum.md)

## Build

Place this checkout beside a SolarOS `dev/5.0.0` checkout configured for
ESP-IDF 6.1.1 and GCC 15.2.0. Build with the same SDK and board environment as
the target firmware.

Configure each directory under `packages/` using the matching SolarOS
toolchain on `PATH`. Build the `elf` target for `reticulum` and
`typed_elf` for `reticulum-worker` and `messaging-reticulum`. Pass
`SOLAROS_FIRMWARE_PROJECT_DIR` if the checkout is elsewhere.
The library build also accepts `SOLAROS_RETICULUM_ENVIRONMENT` and
`SOLAROS_RETICULUM_SDK_BUILD_DIR` to reuse a matching compile database.
Each build verifies the ELF's relocations and imports.

To include the signed bundle in a CID catalog build, pass
`--module-root ../solaros-reticulum/packages` to CID's
`deploy_modules.sh`.

## Source dependencies

The [microReticulum vendoring notes](vendor/microreticulum/README.solaros.md)
record the upstream revisions and SolarOS overlays. To regenerate that tree,
run `python3 scripts/vendor_microreticulum.py`. The [RRCP and Dacar
vendoring notes](vendor/rrcp/README.solaros.md) record their pinned revisions
and licences; regenerate with `python3 scripts/vendor_rrcp.py`.

The initial microReticulum source matches SolarOS `8f0de56e` on `dev/5.0.0`.
SolarOS code retains its [Apache 2.0 notice](LICENSE.md), and vendored
sources carry their respective licenses under `vendor/`.
