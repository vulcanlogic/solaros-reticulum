# RRCP in the SolarOS Reticulum module

This document describes the RRCP integration in this module and the operation commands. RRCP (Reticulum-to-Reticulum Copy, https://github.com/bergie/rrcp) is a delay-tolerant spool protocol for Reticulum. The normative protocol surface is the RRCP SPEC (https://github.com/bergie/rrcp/blob/main/SPEC.md). This document covers only the SolarOS integration.

Definitions: a spool is a set of job directories on disk. An envelope is one job in wire format. Custody holds an envelope at an intermediate node until the next node confirms receipt. A grant is a signed permission from a Dacar issuer. The xferlog is the dispatcher accounting file.

## What RRCP adds

RRCP jobs wait in a local spool. A job drains toward a peer when a bearer allows its priority grade. A node in custody holds an unacknowledged job until the next node confirms receipt. Dacar capability tokens authorize every job. There is no trust-the-sender fallback.

Two workloads ship:

- **Folder sync** (the `sync-manifest`, `sync-delta`, and `sync-pull` verbs, RRCP SPEC §6). A directory on the device volume stays in sync with a peer over LoRa, TCP, or the sneakernet tray. The sync uses per-file version vectors. A conflict keeps both versions. The incoming version keeps the original name. The local edit survives as `<stem>.sync-conflict-<stamp>-<node>`. Deletions apply only when the deleting side is strictly newer.
- **Grant sync** (the `cmd=lxm` sealed-paper handler, RRCP SPEC §9). Grants and revocations travel as sealed paper payloads over any bearer. The node unseals them with its own identity. The handler merges them into the same policy state the dispatcher evaluates. A revocation issued while the node was offline applies to the next envelope. No re-provisioning is necessary.

## Architecture

- One Reticulum stack and one radio owner. The RRCP engine (`Rrcp::Node`, vendored under `vendor/rrcp`) runs inside the `messaging-reticulum` library process. It shares the module Reticulum instance, node identity, and interfaces. There is no second stack, no second radio claim, no relay. The engine exposes one service table.
- The library ABI. `reticulum_rrcp_v1_t` is defined in `include/reticulum_rrcp.h`. Its ABI id is `SOLAR_OS_RETICULUM_RRCP_ABI`. The table offers `start`, `stop`, `step`, `status`, and `ctl`. The config is a plain struct of strings. Failures return `esp_err_t` codes, never exceptions.
- The worker drives the engine. `reticulum-worker` mounts a share when started with the RRCP arguments listed below. It runs one engine iteration on a power-aware cadence. The cadence is 1 second on the performance and balanced power profiles, 10 seconds on battery, and 60 seconds on low power. The worker tears the share down on stop. A failed RRCP mount degrades to messaging only. The transport keeps running.
- The spool is plain files on the default volume, in RRCP SPEC §2 layout. The directories are `tmp`, `tx`, `custody`, `rx`, `seen`, and `state` under the spool root. File names follow `<grade>-<timestamp>-<id>.rrcp`. All state transitions use atomic renames. The worker writes everything except the provisioning files. Those live in the provisioning root and arrive out of band. A self-mint node writes its generated salt to the provisioning root's `cap-salt` file.
- Status and control are files too (RRCP SPEC §7). `/sys/rrcp/status` is a read-only ndb snapshot. The worker refreshes it each maintenance pass. `/sys/rrcp/ctl` is a write-only control file. The worker reads it one verb per line and truncates it. On-device apps read the snapshot and write verbs. They do not touch the worker. A Uxn ROM or a spool-manager ROM can use the same grammar.

## Operation

A step-by-step walkthrough for the common deployment is in [file-sync.md](file-sync.md). It syncs a folder of documents between a SolarOS device and a laptop that runs the Python `rrcpd` reference daemon. It also covers bearer selection and peer addressing.

Start the worker with a share:

```text
job start reticulum example.example 4242 --share notes --share-dir /notes
```

`--share` and `--share-dir` define one mounted share. Repeat the pair to mount several shares. One worker keeps one identity, one transport destination, and one spool. The optional flags are:

| Flag | Meaning |
| --- | --- |
| `--spool <path>` | A different spool root. Defaults to `/sys/spool/rrcp`. |
| `--node-name <name>` | The version-vector node name. Defaults to the first share slug. |
| `--peer <hash>` | The 64-hex destination hash of the remote `rrcp.transport` destination, the default for every share. Without it, the node is passive. It still syncs when a peer connects. |
| `--share-peer <hash>` | A proactive peer for the most recent `--share` only. It overrides `--peer` for that share. |
| `--sync-manual` | No free-running sync. The worker consumes the control file and refreshes the status snapshot once per minute. The control verbs run the engine when they arrive. |
| `--grade <letter>` | The outbound ceiling on the RRCP grade scale `0/A/G/W`. Default `z`. |
| `--media <path>` | The removable-media sneakernet tray, for example `/sdcard/rrcp`. Envelopes load and unload at `<media>/rrcp/in` per SPEC §4.3. The bearer runs on every maintenance pass. |
| `--rrcp-state <path>` | The provisioning root: where the `cap-salt`, `owner-key`, `owner-pub`, and `caps` files live. Defaults to `/flash/reticulum/rrcp` when the internal flash volume is mounted, and to `<spool>/state` otherwise. See Provisioning. |

Then inspect and control:

```text
reticulum rrcp status
reticulum rrcp sync notes
reticulum rrcp grade 019a4f12 A
reticulum rrcp cancel 019a4f12
reticulum rrcp kick
```

`reticulum rrcp status` prints the same snapshot as the status file. The snapshot carries one `share=<name> peer=<hash|none>` line per mounted share, and each job line names its share. The verbs reach the engine at once. With several shares mounted, `sync <share>` targets one share. An unknown share name fails with a refusal. Both print `no share mounted` when no share is mounted.

## Provisioning

Capability enforcement has no bypass. Three modes exist. The provisioning root selects the mode (see the `--rrcp-state` flag):

| Mode | Material | Meaning |
| --- | --- | --- |
| Self-mint | nothing, or just `state/cap-salt` | The node identity is the share owner. If `cap-salt` is absent, the engine generates a salt and stores it. This is the day-one behavior. |
| Owner key | `state/owner-key` (128-hex full RNS private key) plus `state/cap-salt` | A dedicated owner identity signs grants. This is the `rrcp-provision` reference flow. All peers hold the same owner key and salt. |
| Provisioned | `state/caps` (one token per line), `state/owner-pub` (128-hex owner public key), `state/cap-salt` | The node holds grants from another party. It mints nothing. Unprovisioned shares never authorize. |

The provisioning root is separate from the spool when you pass `--rrcp-state`. Private key material must not sit on a removable share volume, so the default is `/flash/reticulum/rrcp`, the internal flash volume. Boards without that volume keep the RRCP spool layout (`<spool>/state`) and the worker records a resource note on the job. The SPEC §2 `state/` directory inside the spool keeps its operational contents (sync manifests, peer watermarks, and the xferlog) in every configuration. The status snapshot names the root in its `provisioning=` line.

Grant minting for peers happens out of band. The `dacar` CLI or an owner tool issues `read` and `write` tokens on the `rrcp:sync:<share>` object. Receivers verify tokens offline against the owner key and the replicated policy state. Capabilities travel with every envelope. A receiver that was offline when a grant was issued still authorizes arriving jobs. Revocations win by newest HLC.

## Compatibility and future use

- The wire format and the spool layout are byte-compatible with the Python reference (`rrcpd`) and the other ports. A provenance script (`scripts/vendor_rrcp.py`) pins the vendored C++ engine. The upstream test suites verify it.
- The integration has no Volvelle dependencies. It uses SolarOS services only: fs, power, time, and library. A Volvelle-style platform layer on SolarOS can build on these files later. It adapts the RRCP SPEC §7 paths. It does not fork them.
- The grade-to-bearer policy follows the Reticulum convergence layer capability. LoRa is a grade-A ceiling. TCP is unlimited. The scale is the same `0/A/G/W` scale the rest of the mesh tooling uses.

## Testing

- `scripts/vendor_rrcp.py` vendors at pinned revisions. It refuses to run against a stale pin list.
- Native oracle: the vendored upstream Unity suites run against the vendored trees. Commands are in `vendor/rrcp/README.solaros.md`.
- Host suite (`tests/`, `make test`): `rrcp_fs_test` covers the filesystem seam over the SolarOS fs service. `rrcp_sync_test` covers the sync verb loop. `rrcp-sneakernet-test` covers the sneakernet tray. `rrcp-grant-test` covers grant-sync revocation. `rrcp_command_test` covers the command surface. `worker_test` covers worker mount, teardown, and ctl maintenance. The pre-existing transport and LXMF format tests run too.
- The full ESP32-S3 cross-build (`python3 build.py`) is the remaining gate before device use. It needs the `../solar_os` checkout.

## Bring-up checkpoints

- Worker stack. The worker task runs the Reticulum loop, LXMF, and the RRCP engine. The stack is `RETICULUM_WORKER_STACK_BYTES` (16 KB today). The engine records the high-water mark with `solar_os_reticulum_note_stack_watermark`. Check the mark at first bring-up. Size the job before you trust LoRa-scale sync shares.
- Spool volume. The default spool root `/sys/spool/rrcp` sits on the default volume. SD holds that volume on SolarWriter-class boards. The §8 ingest bound and `max_file_bytes` (64 KB default) cap one job. Custody retries can hold several copies of one job. Budget the volume for the configured shares. The provisioning root rides internal flash (`/flash`, 128 KiB on the small layouts), so key material never rides the card; only the salt, keys, and cap tokens live there.
- Clock honesty. Dacar drops operations older than the deletion horizon (30 days) against the node clock. It refuses future-skewed operations beyond 24 hours. A device without a sane clock refuses its own provisioning until time is set. Grant HLCs use the node clock. Mesh time is the fix, not a re-provision.
