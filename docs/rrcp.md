# RRCP in the SolarOS Reticulum module

How the RRCP store-and-forward spool and folder-sync protocol is integrated into this module, and how to operate it. RRCP (Reticulum-to-Reticulum Copy, https://github.com/bergie/rrcp) is a delay-tolerant, priority-graded store-and-forward spooling and remote-execution protocol for Reticulum. The normative protocol surface is the RRCP SPEC (https://github.com/bergie/rrcp/blob/main/SPEC.md); this document covers only the SolarOS integration.

## What RRCP adds

RRCP jobs (`.rrcp` envelopes) wait in a local spool, drain toward a peer when a bearer allows their priority grade, survive unacknowledged sends in custody, and are authorized by Dacar (https://github.com/bergie/dacar) capability tokens — there is no trust-the-sender fallback. Two workloads ship:

- **Folder sync** (the `sync-manifest`, `sync-delta` and `sync-pull` verbs, RRCP SPEC §6): a directory on the device's volume stays in sync with a peer over LoRa, TCP or the sneakernet tray, with per-file version vectors, Syncthing-style conflict preservation (`<name>.sync-conflict-<stamp>-<node>`), and strictly-newer-only deletions.
- **Grant sync** (the `cmd=lxm` sealed-paper handler, RRCP SPEC §9): capability grants and revocations travel as sealed paper payloads over any bearer, are unsealed with the node's own identity, and merge into the same policy state the dispatcher evaluates — a revocation issued while the node was offline takes effect on the next envelope, with no re-provisioning.

## Architecture

- One Reticulum stack, one radio owner. The RRCP engine (`Rrcp::Node`, vendored under `vendor/rrcp`) runs inside the `messaging-reticulum` library process, sharing the module's `RNS::Reticulum` instance, node identity, and interfaces. There is no second stack, no second radio claim, no relay. The engine exposes exactly one service table.
- The library ABI. `reticulum_rrcp_v1_t` (defined in `include/reticulum_rrcp.h`, ABI id `SOLAR_OS_RETICULUM_RRCP_ABI`) offers `start`, `stop`, `step`, `status` and `ctl`. Config is a plain struct of strings; failures return `esp_err_t` codes, never exceptions.
- The worker drives it. `reticulum-worker` mounts a share when started with the RRCP arguments listed below, runs one daemon iteration on a power-aware cadence (1 s on the performance and balanced power profiles, 10 s on battery, 60 s on low power), and tears the share down on stop. A failed RRCP mount degrades to messaging-only; the transport keeps running.
- The spool is plain files on the default volume, RRCP SPEC §2 layout: the `tmp`, `tx`, `custody`, `rx`, `seen` and `state` directories under the spool root, filenames `<grade>-<timestamp>-<id>.rrcp`. All state transitions are atomic renames. The worker is the only writer of everything except the `state/` provisioning files, which are written out of band.
- Status and control are files too (RRCP SPEC §7): `/sys/rrcp/status` is a read-only ndb snapshot the worker refreshes each maintenance pass, and `/sys/rrcp/ctl` is a write-only control file the worker consumes one verb per line and truncates. On-device apps can read the snapshot and queue verbs without touching the worker; the same grammar a Uxn ROM or a Volvelle-style spool manager would speak.

## Operating it

A step-by-step walkthrough for the common deployment — a folder of documents synced between a SolarOS device and a laptop running the Python `rrcpd` reference daemon — is in [file-sync.md](file-sync.md).

Start the worker with a share (the peer/hash and bearer choices — including the discovery-native LoRa case and why TCP currently needs one pointed endpoint — are covered in [file-sync.md](file-sync.md)):

```text
job start reticulum example.example 4242 --share notes --share-dir /notes
```

Arguments: `--share` is the sync slug, `--share-dir` the absolute directory to sync, and the optional flags are `--spool` (defaults to the SPEC's `/sys/spool/rrcp`), `--node-name` (version-vector name, defaults to the share), `--peer` (64-hex destination hash of the remote `rrcp.transport` destination; without it the node is passive — it still syncs whenever a peer connects), `--grade` (the outbound ceiling on the RRCP grade scale `0/A/G/W`, default `z`), and `--media` (absolute path of the removable-media sneakernet tray, e.g. `/sdcard/rrcp`; envelopes are unloaded from and loaded onto `<media>/rrcp/in` per SPEC §4.3, and the bearer runs on every maintenance pass).

Then inspect and control:

```text
reticulum rrcp status
reticulum rrcp sync notes
reticulum rrcp grade 019a4f12 A
reticulum rrcp cancel 019a4f12
reticulum rrcp kick
```

`reticulum rrcp status` prints the same snapshot the status file carries; the verbs reach the engine immediately. Both render an honest `no share mounted` message when no share is mounted.

## Provisioning

There is no bypass of capability enforcement. Three modes, selected by what provisioning material sits in the spool's `state/` directory:

| Mode | Material | Meaning |
| --- | --- | --- |
| Self-mint | nothing, or just `state/cap-salt` | The node's own Reticulum identity is the share owner. If `cap-salt` is absent the engine generates one and persists it. Day-one behavior. |
| Owner key | `state/owner-key` (128-hex full RNS private key) plus `state/cap-salt` | A dedicated owner identity signs grants (the `rrcp-provision` reference flow); all peers of the share hold the same owner key and salt. |
| Provisioned | `state/caps` (one token per line), `state/owner-pub` (128-hex owner public key), `state/cap-salt` | The node holds grants someone else issued; it mints nothing. Fail-closed: unprovisioned shares never authorize. |

Grants for peers are minted out of band: the `dacar` CLI or an owner's tooling issues `read` and `write` tokens on the `rrcp:sync:<share>` object, and receivers verify tokens offline against the owner key and replicated policy state. Capabilities travel with every envelope, so a receiver that was offline when a grant was issued still authorizes arriving jobs — and revocations win by newest HLC.

## Compatibility and future use

- Everything on the wire and in the spool is byte-compatible with the Python reference (`rrcpd`) and the other ports; the vendored C++ engine is pinned by a provenance script (`scripts/vendor_rrcp.py`) and verified against the upstream test suites.
- The integration deliberately has no Volvelle dependencies: only SolarOS services (fs, power, time, library) and the stock engine. A Volvelle-style platform layer on SolarOS — per-ROM synthesized views of `sys/`, a spool-manager ROM — can be built on exactly these files later, adapting the RRCP SPEC §7 paths rather than forking them.
- Grade-to-bearer policy follows the Reticulum convergence layer's capability (LoRa is a grade-A ceiling; TCP is unlimited) — the same `0/A/G/W` scale the rest of the mesh tooling uses.

## Testing

- `scripts/vendor_rrcp.py` re-vendors at pinned revisions and refuses to run against a stale pin list.
- Native oracle: the vendored upstream Unity suites, run against the vendored trees; commands are in `vendor/rrcp/README.solaros.md`.
- Host suite (`tests/`, `make test`): the filesystem seam over the SolarOS fs service (`rrcp_fs_test`), the sync verb loop (`rrcp_sync_test`), the sneakernet tray (`rrcp-sneakernet-test`), grant-sync revocation (`rrcp-grant-test`), the command surface (`rrcp_command_test`), worker mount/teardown/ctl maintenance (`worker_test`), plus the pre-existing transport and LXMF format tests.
- The full ESP32-S3 cross-build (`python3 build.py`) is the remaining gate before device use; it needs the `../solar_os` checkout.

## Bring-up checkpoints

- **Worker stack.** The worker task runs the Reticulum loop, LXMF and the RRCP engine (sync scan, dispatcher, Dacar evaluation) on `RETICULUM_WORKER_STACK_BYTES` (16 KB today). The engine records the high-water mark via `solar_os_reticulum_note_stack_watermark`; check it on first bring-up and size the job accordingly before trusting LoRa-scale sync shares.
- **Spool volume.** The default spool root `/sys/spool/rrcp` sits on the default volume (SD on SolarWriter-class boards). The §8 ingest bound and `max_file_bytes` (64 KB default) cap individual jobs, but custody retries can hold several copies of one job — budget the volume for the shares configured.
- **Clock honesty.** Dacar drops operations older than the deletion horizon (30 days) measured against the node's own clock, and rejects future-skewed ones beyond 24 h — a device with no sane clock denies its own provisioning until time is set. Grant HLCs inherit whatever clock the node holds; mesh time (RRCP profile model, SPEC §2.3 of the platform docs) is the fix, not a re-provision.
