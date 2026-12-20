# Folder sync between SolarOS and a Python rrcpd peer

A working setup guide for keeping a folder of Markdown documents in sync between a SolarOS device (the `reticulum` module's RRCP engine) and a laptop or server running the Python reference implementation (`rrcpd`). The share used throughout is `notes` — a directory of Markdown files — but nothing in the setup is Markdown-specific.

The roles are asymmetric, and that asymmetry is what keeps the provisioning work small:

- The **laptop owns the share**. It runs the full Python tooling (`rrcp-provision`, `dacar`), holds the share owner key, and mints every capability grant.
- The **SolarOS device is provisioned**. It holds no owner key: it carries the owner's public key, the namespace salt, and two grant tokens minted for the device — exactly the three files the engine reads from the spool's `state/` directory.

The provisioning pair travels **out of band** — an SD card, the sneakernet tray, or SCP. It never travels inside the spool: a node with no anchors fails closed, and the initial anchor set never moves in-band (RRCP SPEC §9.4).

## What you need

- A SolarOS device on an ESP32-S3 board with PSRAM and SD, running SolarOS 5.0.0 with the `reticulum` module installed (`pkg install reticulum` from a matching catalog).
- A laptop or server with Python 3.9+ and the reference tools installed from PyPI (`rrcp` pulls in `rns` and `dacar`):
  ```sh
  pip install rrcp
  ```
  This provides `rrcpd`, `rrcp-provision` and the `dacar` CLI. Version 0.4.0 tracks the [RRCP 0.4.0](https://github.com/bergie/rrcp) release; the versions here and in the device's vendored engine are kept wire-compatible.
- Network reach between the two. The simplest is Wi-Fi/Ethernet with the laptop listening on TCP; LoRa works too (see "Over LoRa" below).

## 1. Laptop: provision the share

Create the owner identity and the Dacar store (the store generates the namespace salt):

```sh
cd ~/rrcp-work
rrcp-provision owner owner.identity
# owner: 8f3a1c9b2e4d7011aabbccddeeff0011  # Dacar trust anchor / issuer hash

dacar init --store dacar-owner --identity owner.identity
dacar config show --store dacar-owner --reveal
# ... salt: <64 hex chars> ...
```

Record the salt — both ends must hold the same 32 bytes.

Create the laptop's own node identity (distinct from the owner identity; the daemon runs under it):

```sh
rrcp-provision identity laptop.identity
# identity: 229f6248223ec5096f94b21b7b00f2bd
# destination: 096f0e32eff4d7d050690ce5a29eec70  # use as --peer on remote nodes
```

Give the share a directory and an RNS configuration. How the two ends reach each other is a bearer question, and the destination dialing above it stays the same either way — see "Bearers and discovery" before choosing.

For the wired/Wi-Fi case, make the laptop the listener:

```sh
mkdir -p ~/notes-laptop rns-laptop
cat > rns-laptop/config <<'EOF'
[reticulum]
enable_transport = False
share_instance = No

[interfaces]

  [[Loop Server]]
    type = TCPServerInterface
    interface_enabled = True
    listen_ip = 0.0.0.0
    listen_port = 4242
EOF
```

On a real mesh, use AutoInterface, an RNode interface, or whatever bearers your network has — RRCP is bearer-agnostic above the RNS layer.

Start the daemon (it prints the transport destination hash the device will dial):

```sh
rrcpd --spool spool-laptop --share notes --share-root ~/notes-laptop \
      --node laptop --identity laptop.identity \
      --owner-key owner.identity --salt <salt-hex> \
      --rns-config rns-laptop --interval 15
# rrcpd: announcing 096f0e32eff4d7d050690ce5a29eec70
```

The first start also creates `spool-laptop/state/` and logs announces to stderr; the xferlog at `spool-laptop/state/xferlog` is the dispatcher's accounting.

## 2. Laptop: mint the device's grants

The device identifies itself by its Reticulum node identity hash. On the device:

```text
reticulum identity show
Identity: <32 hex chars>
```

Back on the laptop, mint `write` and `read` grants for that hash on the share's Dacar object (`rrcp:sync:notes`), exported as hex tokens:

```sh
dacar grant <device-identity-hash> write rrcp:sync:notes --no-apply > write.grant
dacar grant <device-identity-hash> read  rrcp:sync:notes --no-apply > read.grant
```

The grants print as hex on stdout — directly usable as provisioning tokens.

Also extract the owner's full RNS public key (128 hex chars) — the device pins it to verify grants offline:

```sh
python3 -c "import RNS; print(RNS.Identity.from_file('owner.identity').get_public_key().hex())"
```

## 3. Device: install the provisioning pair

Three files under the spool's state directory, `/sys/spool/rrcp/state/`:

| File | Contents |
| --- | --- |
| `cap-salt` | the 64-hex salt from `dacar config show --reveal` |
| `owner-pub` | the 128-hex owner public key from the Python snippet above |
| `caps` | two lines: `write=<contents of write.grant>` and `read=<contents of read.grant>` |

Move them onto the device by whatever channel you trust — SCP/SFTP, the sneakernet tray (below), or typing them into the shell. They are signed-capability material, not secrets, but treat the card with care: whoever writes `state/` decides what the device trusts.

## 4. Device: start the sync

Set the clock first (RTC or NTP — see "Clock honesty" in [rrcp.md](rrcp.md)): announces carry timestamps peers validate, and Dacar rejects grants dated outside its horizon.

Then start the worker with the share and the laptop as its peer:

```text
job start reticulum <transport node ip> 4242 --share notes --share-dir /notes \
    --peer 096f0e32eff4d7d050690ce5a29eec70
```

`<transport node ip>` is any Reticulum transport node reachable over TCP — it does not have to be the laptop. Both computers must be routable via that transport node for the sync to work: its announces carry the laptop's destination to the device and the device's to the laptop, and the `--peer` dial (the hash rrcpd printed) resolves through it by normal RNS path finding. With `--peer` set the device dials the laptop and pushes proactively; without it the device is passive and still syncs whenever the laptop connects to it — either side suffices. Optional flags: `--node-name <name>` (the version-vector name, defaults to the share slug; give each device a distinct one), `--grade <letter>` to cap outbound priority over stingy bearers, `--spool <path>` to relocate the spool.

Watch it mount and sync:

```text
reticulum rrcp status
# link=reticulum state=up max_grade=z
# dest=<the device's own rrcp transport destination>
# tx_count=... tx_bytes=... custody_count=...
# job=... grade=G cmd=sync-manifest share=notes bytes=... state=queued
```

Drop a Markdown file into `/notes` on the device; within a scan interval it appears in `~/notes-laptop` on the laptop, and the device's spool log (`/sys/spool/rrcp/state/xferlog`) shows the verb loop:

```text
<ts> <id> <size> <ms> A sync-manifest delivered
<ts> <id> <size> <ms> G sync-delta delivered
```

The laptop's `spool-laptop/state/xferlog` mirrors it in the other direction. Files edited on the laptop flow back the same way — every manifest exchange discovers one-sided edits on both ends.

## Operating

- **Queue and control on the device**: `reticulum rrcp status` (the same ndb snapshot as `/sys/rrcp/status`), `reticulum rrcp sync notes` (scan and queue now), `reticulum rrcp kick`, `reticulum rrcp grade <job-id> A|G|W` to promote or demote a queued job over the next drain, `reticulum rrcp cancel <job-id>`. All of these are also available to on-device apps by writing the same verbs into `/sys/rrcp/ctl`.
- **Conflicts**: editing the same file on both ends while offline from each other preserves both — the incoming version lands under the original name and the local edit survives as `<stem>.sync-conflict-<YYYYMMDD>-<HHMMSS>-<node>.<ext>` (Syncthing-compatible). Resolve by merging and deleting the conflict copy.
- **Grades**: `0` flash / `A` priority / `G` normal / `W` bulk. TCP carries everything; a LoRa-only path carries grades up to `A`, so bulk work waits for a better bearer — set `--grade A` on the device to make that explicit.
- **Revoking the device**: on the laptop, `dacar revoke <device-identity-hash> write rrcp:sync:notes` then `dacar --store dacar-owner spool publish spool-laptop --outbox`. The revocation travels as a sealed paper job (`cmd=lxm`), the device's handler unseals it with its own identity and merges it into the same policy the dispatcher evaluates — the next envelope from the device presenting the old grant is denied, with no re-provisioning and no second out-of-band trip.

## Bearers and discovery

How the two ends hear about each other, and what you have to configure for it:

| Bearer | Discovery | Configuration on the device |
| --- | --- | --- |
| LoRa (RNode) | native — announces propagate over the air, paths resolve, `--peer` dials by destination hash | `job start reticulum lora radio0 <profile> --share notes ...` — no addresses anywhere |
| Wi-Fi / Ethernet (TCP) | one pointed endpoint — RNS's TCP pair is a listener and a client, and microReticulum ships no AutoInterface | `job start reticulum <transport node ip> 4242 --share notes ...`; both ends must be routable via that transport node |
| Sneakernet tray | the courier is the discovery | `--media /sdcard/rrcp` — no network at all |

The LoRa row is the fully discovery-native case: both ends announce, `--peer <destination-hash>` is resolved through normal RNS path finding, and no IP, port or hostname appears anywhere in the setup. For device-to-device meshes this is the intended default.

The TCP row is today's constraint, not a design choice: stock RNS speaks AutoInterface link-local discovery on a LAN, but microReticulum has no AutoInterface implementation, so a microReticulum node cannot hear LAN announces and must be handed one TCP endpoint. Adding AutoInterface to microReticulum (UDP multicast peer discovery over the net service) is the standing fix that would delete the pointed endpoint from this table.

Start the laptop's listener first and give the device its printed destination hash as `--peer`; every RRCP decision — dialing, announcing, replying — happens by destination hash, never by address. Over LoRa the setup is identical minus the TCP line, with the laptop's RNode interface in `rns-laptop/config` (profiles are mandatory — a region is never chosen silently).

## Starting it for keeps

**On the device**, put the job start line into the startup script. SolarOS runs one shell script at boot — `/.shell/startup` on flash-root boards, `/flash/.shell/startup` or `/sdcard/.shell/startup` on SD-backed ones, selectable with `setterm startup` (`auto`, the default, uses the mounted board-owned SD). Add the same line you tested by hand:

```text
job start reticulum <transport node ip> 4242 --share notes --share-dir /notes \
    --peer 096f0e32eff4d7d050690ce5a29eec70
```

The device boots, the job starts, and the TCP interface keeps retrying on its 2–60 s backoff until the transport node answers — booting before Wi-Fi is up is fine, and the RRCP share mounts with the spool open, syncing as soon as a link forms. Verify after a reboot with `job status` and `reticulum rrcp status`. The same line works for the LoRa form (`job start reticulum lora radio0 <profile> ...`), which is the natural startup case for a writerdeck that lives on a desk.

**On the laptop**, run `rrcpd` under a systemd user unit:

```ini
# ~/.config/systemd/user/rrcpd.service
[Unit]
Description=RRCP sync daemon for the notes share
After=network-online.target

[Service]
ExecStart=rrcpd --spool %h/rrcp-work/spool-laptop \
    --share notes --share-root %h/notes-laptop --node laptop \
    --identity %h/rrcp-work/laptop.identity --owner-key %h/rrcp-work/owner.identity \
    --salt <salt-hex> --rns-config %h/rrcp-work/rns-laptop --interval 15
Restart=on-failure
RestartSec=5

[Install]
WantedBy=default.target
```

Then `systemctl --user enable --now rrcpd`. Both ends re-learn paths from announces after any restart, so reboot order does not matter — the sync resumes on the next manifest interval.

## Sneakernet variant

For a device and laptop that share no network at all, give the worker a removable-media tray (`--media /sdcard/rrcp`) and run the same tray through the laptop's `rrcp-sneakernet` tooling (RRCP SPEC §4.3): envelopes move as files under `<tray>/rrcp/in`, the `delivered/` ledger prevents re-offering, and custody-flagged jobs return via the compressed custody signal on a later trip. The provisioning pair can ride the very first courier trip.

## Troubleshooting

- **`no announced identity known`** right after start — the peer's announce has not propagated yet; both ends retry on their own cadence, so this is normal for the first seconds (and over LoRa, for the first announce interval).
- **`rejected cap-denied` in the xferlog** — work through, in order: the salts differ between the ends; `owner-pub` is not the owner identity's full 64-byte public key; the grant's grantee is not the device's `reticulum identity show` hash; the device's clock is outside Dacar's horizon (set the time). The xferlog's `rejected:` reason line narrows it further.
- **`unauthenticated-sender`** — the envelope arrived without link attestation and its `src` is unusable; over TCP/LoRa the sender is attested by the link, so this means the bearer passed no identity — check that the peer actually dialed rather than the file having been hand-placed into the spool.
- **Jobs stuck `state=waiting-grade`** — the bearer's ceiling is below the job's grade; `reticulum rrcp grade <job-id> A` to force it over LoRa, or bring the link the grade expects.
- **Duplicate-looking re-deliveries** on the laptop — replay protection keys on payload digests; identical periodic manifests are expected to dedupe, and every manifest carries fresh `base_seq`/`new_seq` so the receiver still re-compares version vectors.

## Where the contracts live

The wire format, spool layout and authorization rules are normative in the [RRCP SPEC](https://github.com/bergie/rrcp/blob/main/SPEC.md); the reference daemon's own guide is [file-sync.md](https://github.com/bergie/rrcp/blob/main/docs/file-sync.md). The SolarOS side of every path described here — engine, worker arguments, status and control files, provisioning modes — is specified in [rrcp.md](rrcp.md).
