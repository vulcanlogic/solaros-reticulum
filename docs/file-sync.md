# Folder sync between SolarOS and a Python rrcpd peer

This guide sets up folder sync between a SolarOS device and a computer that runs the Python `rrcpd` reference implementation. The example share is `notes`, a folder of Markdown files. The procedure works for any folder.

The setup is asymmetric. The laptop owns the share. It runs the Python tools and holds the owner key. The SolarOS device holds no owner key. It holds the owner public key, the namespace salt, and two grant tokens for the device. The device stores these three files in the spool `state/` directory.

The provisioning pair travels out of band. Use an SD card, the sneakernet tray, or SCP. Do not send provisioning files through the spool. A node without anchors refuses all jobs, and the initial anchor set never travels in-band (RRCP SPEC §9.4).

## What you need

- A SolarOS device on an ESP32-S3 board with PSRAM and SD, with SolarOS 5.0.0 and the `reticulum` module installed.
- A laptop or server with Python 3.9 or later. Install the reference tools from PyPI:
  ```sh
  pip install rrcp
  ```
  This installs `rrcpd`, `rrcp-provision`, and the `dacar` CLI. It also installs `rns` and `dacar`, which `rrcp` needs.
- Network reach between the device and the laptop. See "Bearers and discovery" for the options.

## 1. Laptop: provision the share

Create the owner identity:

```sh
cd ~/rrcp-work
rrcp-provision owner owner.identity
```

The tool prints the trust-anchor hash. Example output:

```text
owner: 8f3a1c9b2e4d7011aabbccddeeff0011
```

Create the Dacar store. The store generates the namespace salt:

```sh
dacar init --store dacar-owner --identity owner.identity
dacar config show --store dacar-owner --reveal
```

Record the salt. Both ends must hold the same 32 bytes.

Create the node identity for the laptop. The daemon runs under it:

```sh
rrcp-provision identity laptop.identity
```

The tool prints the identity hash and the destination hash. Record the destination hash. Remote nodes use it as their `--peer` value.

Create the share directory and the RNS configuration:

```sh
mkdir -p ~/notes-laptop rns-laptop
```

Write this file to `rns-laptop/config`. It makes the laptop the TCP listener:

```ini
[reticulum]
enable_transport = False
share_instance = No

[interfaces]

  [[Loop Server]]
    type = TCPServerInterface
    interface_enabled = True
    listen_ip = 0.0.0.0
    listen_port = 4242
```

For other bearers, use the RNS configuration your network needs. RRCP works over any RNS bearer.

Start the daemon. It prints its transport destination hash:

```sh
rrcpd --spool spool-laptop --share notes --share-root ~/notes-laptop \
      --node laptop --identity laptop.identity \
      --owner-key owner.identity --salt <salt-hex> \
      --rns-config rns-laptop --interval 15
```

Example output:

```text
rrcpd: announcing 096f0e32eff4d7d050690ce5a29eec70
```

The first start creates `spool-laptop/state/`. The xferlog at `spool-laptop/state/xferlog` records all dispatch activity.

## 2. Laptop: mint the device grants

Get the device identity hash. On the device:

```text
reticulum identity show
Identity: <32 hex chars>
```

On the laptop, mint a `write` grant and a `read` grant for that hash. The grants authorize the device on the share object `rrcp:sync:notes`:

```sh
dacar grant <device-identity-hash> write rrcp:sync:notes --no-apply > write.grant
dacar grant <device-identity-hash> read  rrcp:sync:notes --no-apply > read.grant
```

The grants print as hex. The device uses them as provisioning tokens.

Get the owner public key. The device pins it to verify grants offline:

```sh
python3 -c "import RNS; print(RNS.Identity.from_file('owner.identity').get_public_key().hex())"
```

## 3. Device: install the provisioning pair

Write three files to `/sys/spool/rrcp/state/` on the device:

| File | Contents |
| --- | --- |
| `cap-salt` | the 64-hex salt from `dacar config show --reveal` |
| `owner-pub` | the 128-hex owner public key |
| `caps` | two lines: `write=<contents of write.grant>` and `read=<contents of read.grant>` |

Move the files to the device with SCP/SFTP, the sneakernet tray, or the shell. Whoever writes `state/` decides what the device trusts. Keep the card safe.

## 4. Device: start the sync

Set the clock first. Announces carry timestamps, and peers reject bad timestamps. Dacar rejects grants outside its horizon. See "Clock honesty" in [rrcp.md](rrcp.md).

Start the worker:

```text
job start reticulum <transport node ip> 4242 --share notes --share-dir /notes \
    --peer 096f0e32eff4d7d050690ce5a29eec70
```

`<transport node ip>` is any Reticulum transport node reachable over TCP. It does not have to be the laptop. Both computers must be routable via that transport node for the sync to work. Its announces carry each end's destination to the other. The `--peer` value is the hash rrcpd printed at start. The device resolves that hash through normal RNS path finding.

A second folder mounts with another `--share`/`--share-dir` pair in the same job. Optional flags:

| Flag | Meaning |
| --- | --- |
| `--node-name <name>` | The version-vector name. Defaults to the share slug. Give each device a distinct name. |
| `--grade <letter>` | The outbound priority ceiling. Grades are `0/A/G/W`. Default `z`. |
| `--spool <path>` | A different spool root. Defaults to `/sys/spool/rrcp`. |

With `--peer` set, the device dials the laptop and pushes changes. Without it, the device is passive. A passive device still syncs when the laptop connects to it.

Check the state:

```text
reticulum rrcp status
```

Example output:

```text
link=reticulum state=up max_grade=z
dest=<the device rrcp transport destination>
share=notes peer=<the laptop destination hash>
share=docs peer=none
tx_count=1 tx_bytes=510 custody_count=0
job=019a4f15 grade=A cmd=sync-manifest share=notes bytes=510 state=queued
```

Put a Markdown file into `/notes` on the device. The file appears in `~/notes-laptop` on the laptop within one scan interval. The device xferlog shows the verb loop:

```text
<ts> <id> <size> <ms> A sync-manifest delivered
<ts> <id> <size> <ms> G sync-delta delivered
```

The laptop xferlog shows the same verbs in the other direction. Edits on the laptop flow back to the device the same way. Each manifest exchange finds one-sided edits on both ends.

## Operating

Control the sync with these commands on the device:

| Command | Effect |
| --- | --- |
| `reticulum rrcp status` | Print the queue state. The same snapshot is at `/sys/rrcp/status`. |
| `reticulum rrcp sync notes` | Scan the share and queue sync jobs now. |
| `reticulum rrcp kick` | Run one drain cycle now. |
| `reticulum rrcp grade <job-id> A|G|W` | Promote or demote a queued job. |
| `reticulum rrcp cancel <job-id>` | Remove a queued job. |

On-device apps can write the same verbs into `/sys/rrcp/ctl`.

Conflict rules: two ends edit the same file while offline from each other. The incoming version keeps the original name. The local edit survives as `<stem>.sync-conflict-<YYYYMMDD>-<HHMMSS>-<node>.<ext>`. Merge the two files by hand, then delete the conflict copy.

Grade rules: TCP carries all grades. A LoRa path carries grades up to `A`. Bulk work waits for a better bearer. Set `--grade A` on the device to make this explicit.

Revoke a device: on the laptop, run `dacar revoke <device-identity-hash> write rrcp:sync:notes`, then `dacar --store dacar-owner spool publish spool-laptop --outbox`. The revocation travels as a sealed paper job (`cmd=lxm`). The device handler unseals it and merges it into its policy state. The next envelope from the device with the old grant gets a refusal. No re-provisioning is necessary.

## Starting it for keeps

On the device, put the job start line into the startup script. SolarOS runs one shell script at boot. The path is `/.shell/startup` on flash-root boards, or `/flash/.shell/startup` or `/sdcard/.shell/startup` on SD-backed boards. Select it with `setterm startup`. The default `auto` uses the mounted SD card.

Add the tested job start line to the startup script. The TCP interface connects in the background and retries every 2 to 60 seconds. A boot before Wi-Fi is up is safe. The RRCP share mounts when the transport starts, and sync begins when a link forms.

Verify after a reboot:

```text
job status
reticulum rrcp status
```

The same procedure works for the LoRa form: `job start reticulum lora radio0 <profile> ...`.

On the laptop, run `rrcpd` under the per-user service manager. The upstream autostart guide covers this in full: macOS LaunchAgents, Linux systemd user units, executable paths inside pip or venv installs, log destinations, restart throttling, and `loginctl enable-linger` for headless nodes. See [autostart.md](https://github.com/bergie/rrcp/blob/main/docs/autostart.md).

Both ends re-learn paths from announces after a restart. Boot order does not matter.

## Bearers and discovery

| Bearer | Discovery | Device configuration |
| --- | --- | --- |
| LoRa (RNode) | Announces propagate over the air. Paths resolve. `--peer` dials by destination hash. | `job start reticulum lora radio0 <profile> --share notes ...`. No addresses. |
| Wi-Fi and Ethernet (TCP) | One pointed endpoint. RNS uses a listener and a client. microReticulum has no AutoInterface. | `job start reticulum <transport node ip> 4242 --share notes ...`. Both ends must be routable via that transport node. |
| Sneakernet tray | The courier is the discovery. | `--media /sdcard/rrcp`. No network. |

The LoRa case is fully discovery-native. Both ends announce. `--peer <destination-hash>` resolves through normal RNS path finding. No IP address, port, or hostname appears in the setup. Use this form for device-to-device meshes.

The TCP case needs one pointed endpoint. Stock RNS uses AutoInterface link-local discovery on a LAN. microReticulum has no AutoInterface implementation, so it cannot hear LAN announces. It needs one TCP endpoint. Adding AutoInterface to microReticulum is the standing fix. The fix removes the pointed endpoint from this table.

Start the laptop listener first. Give the device its printed destination hash as `--peer`. All RRCP decisions use destination hashes, not addresses.

The LoRa procedure is the same as the TCP procedure, except the transport line. The laptop uses an RNode interface in `rns-laptop/config`. Radio profiles are mandatory. SolarOS never selects a region silently.

## Battery-frugal operation

The worker task must run in every mode: it is the Reticulum transport for messaging too, not only for sync. Four standing costs exist in every mode, and only the last one disappears with sync pacing:

- The Reticulum loop. The worker pumps the stack on a profile-scaled interval: 5 ms on the performance and balanced profiles, 20 ms on battery, 100 ms on low power. The interval is the wakeup driver on a battery device. It bounds receive latency: a frame waits at most one interval before processing.
- Arriving announces. Over a busy TCP transport node, announces can arrive every second. Each one wakes the CPU once for a short processing pass. The scaled loop interval bounds the baseline. The stack drops replayed announces at once.
- The radio and the endpoint. A claimed LoRa radio listens continuously. A configured TCP endpoint holds its retry backoff. These are transport costs, not sync costs.
- The sync iteration. The engine scan and dial run on the sync cadence: 1 second on the performance and balanced profiles, 10 seconds on battery, 60 seconds on low power. Each iteration scans the share and may dial the peer.

The pacing levels below control only the last item. Mode 4 stops the first three as well.

Four levels of pacing exist:

1. **Power profile.** The default. SolarOS selects the cadence. No extra flags.
2. **Manual sync.** Start the worker with `--sync-manual`. The timer never steps the engine. The control verbs run it when they arrive. Run `reticulum rrcp kick` by hand, or let a schedule run it:
   ```text
   schedule add rrcp-kick every 6h run /.shell/rrcp-kick
   ```
   where `/.shell/rrcp-kick` contains one line:
   ```text
   reticulum rrcp kick
   ```
   The worker still checks the control file and refreshes `/sys/rrcp/status` once per minute. On-device apps can write `kick` or `sync notes` into `/sys/rrcp/ctl` at any time.
3. **Passive node.** Start without `--peer`. The device never dials and never pushes. It syncs only when the peer dials it.

Inbound sync needs no timer in any mode. A peer that dials the device delivers manifests and deltas at arrival, because arrival dispatch runs from the transport callbacks. Only outbound work (scan, dial, drain) waits for a kick. A fully idle device holds its radios down and pays only the one-minute status check.

4. **Duty cycle the whole transport.** With `--sync-manual` the sync sleeps, but the Reticulum stack keeps standing: the LoRa radio stays claimed and listening, a configured TCP endpoint keeps its retry backoff, and the worker loop pumps for messaging. To have Reticulum off in between, stop the job. `job stop reticulum` releases the radio, closes TCP, and drops the share. LXMF recovers through propagation nodes: messages that arrive while the stack is down wait there, and the LXMF sync fetches them on the next start. The spool and custody hold sync work on disk, so a stopped job loses nothing.

   Run the duty cycle with schedules and scripts. Schedules persist, so this is registered once:

   ```text
   schedule add rrcp-cycle every 6h run /.shell/rrcp-cycle
   ```

   Three scripts make one cycle:

   ```text
   /.shell/rrcp-cycle:
   job start reticulum lora radio0 <profile> --share notes --share-dir /notes --sync-manual
   schedule add rrcp-kick in 2m run /.shell/rrcp-kick

   /.shell/rrcp-kick:
   reticulum rrcp kick
   schedule add rrcp-stop in 8m run /.shell/rrcp-stop

   /.shell/rrcp-stop:
   job stop reticulum
   ```

   The 2-minute delay lets announces propagate and paths resolve after the start. The kick dials the peer, scans, and drains within its own timeouts. The 8-minute stop window leaves the link up for the peer's replies and the custody acknowledgements. Between cycles the stack is off: no radio listen, no retries, no loop. The schedule itself re-runs the cycle at the next interval.

   Two caveats exist. While the stack is down, inbound sync does not arrive. A peer must hold traffic for the device, which custody and the propagation nodes do. And a device with no radio claim draws boot-level power only, so this mode suits a writerdeck between uses rather than an always-on gateway.

## Sneakernet variant

For two computers with no network between them, use a removable-media tray. Give the worker the tray with `--media /sdcard/rrcp`. Run the same tray through the `rrcp-sneakernet` tooling on the laptop (RRCP SPEC §4.3). Envelopes move as files under `<tray>/rrcp/in`. The `delivered/` ledger prevents re-delivery. Custody-flagged jobs return with the compressed custody signal on a later trip. The provisioning pair can travel on the first courier trip.

## Troubleshooting

- `no announced identity known` right after start. The peer announce has not arrived yet. Both ends retry on their own cadence. Over LoRa, wait one announce interval.
- `rejected cap-denied` in the xferlog. Check these items in order:
  1. The salts differ between the ends.
  2. `owner-pub` is not the owner identity full 64-byte public key.
  3. The grant grantee is not the device hash from `reticulum identity show`.
  4. The device clock is outside the Dacar horizon. Set the time.
  The xferlog `rejected:` reason line gives more detail.
- `unauthenticated-sender`. The envelope arrived without link attestation, and its `src` field is not acceptable. Over TCP and LoRa the sender is attested by the link. This means the bearer passed no identity. Check that the peer dialed, and that no file was placed into the spool by hand.
- Jobs stay in `state=waiting-grade`. The bearer ceiling is below the job grade. Run `reticulum rrcp grade <job-id> A` to force the job over LoRa, or bring up the bearer the grade expects.
- Duplicate deliveries on the laptop. Replay protection keys on payload digests. Identical periodic manifests are normal. Every manifest carries fresh `base_seq` and `new_seq` values, so the receiver compares version vectors each time.

## Where the contracts live

The wire format, spool layout, and authorization rules are normative in the [RRCP SPEC](https://github.com/bergie/rrcp/blob/main/SPEC.md). The reference daemon guide is [file-sync.md](https://github.com/bergie/rrcp/blob/main/docs/file-sync.md). The SolarOS side of every path in this guide is specified in [rrcp.md](rrcp.md).
