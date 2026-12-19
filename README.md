# Reticulum for SolarOS

The ESP32-S3 native library packages microReticulum, TCP and LoRa transports,
and the LXMF messaging provider for SolarOS. Use a matching SolarOS 5.0.0
firmware build with the Reticulum adapter. The firmware provides the
`reticulum` command, the worker, and the platform services that the library
uses to access networking, radios, storage, and Messages.

After installing a matching module, use **Messages → Add instance → LXMF
(Reticulum)** to configure an identity. Use **Start worker** in **Connections**
to configure and start the transport. The firmware manual covers shell commands
and transport configuration. [SolarOS Reticulum manual](https://github.com/nilseuropa/solar_os/blob/main/doc/manual/reticulum.md)

## Build

Place this checkout beside a SolarOS `dev/5.0.0` checkout configured for
ESP-IDF 6.1.1 and GCC 15.2.0. Build with the same SDK and board environment as
the target firmware.

```sh
python3 build.py --firmware-project ../solar_os --environment thinknode_m9
```

The builder creates `build/reticulum.library.elf` and verifies its relocations
and imports. Pass `--sdk-build-dir` to reuse a matching directory containing
`compile_commands.json`. The library uses the SolarOS checkout's SDK headers,
shared C++ runtime, and shared Ed25519 and X25519 sources.

The `typed_elf` CMake target accepts `SOLAROS_FIRMWARE_PROJECT_DIR`,
`SOLAROS_RETICULUM_ENVIRONMENT`, and the optional
`SOLAROS_RETICULUM_SDK_BUILD_DIR` setting. It writes the ELF to the CMake build
directory.

## Source dependencies

The [vendoring notes](vendor/microreticulum/README.solaros.md) record the
upstream revisions and SolarOS overlays. To regenerate the source tree, run
`python3 scripts/vendor_microreticulum.py`. The initial source matches SolarOS
`8f0de56e` on `dev/5.0.0`. SolarOS code retains its
[Apache 2.0 notice](LICENSE.md), and vendored sources carry their respective
licenses under `vendor/microreticulum/`.
