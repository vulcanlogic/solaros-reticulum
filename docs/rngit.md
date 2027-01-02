# rngit support for SolarOS

This document records the investigation of rngit support for SolarOS. It describes the rngit protocol, the present SolarOS parts, the gaps, and a proposed design. Read it before you plan or review rngit work.

## Terms

- rngit: a Git transport protocol for Reticulum. A client talks to a repository node.
- repository node: a Reticulum service that holds Git repositories and answers rngit requests.
- bundle: a Git archive format. A bundle holds refs and a packfile.
- packfile: the Git object storage file. A packfile holds many Git objects.
- thin pack: a packfile with delta objects that point to bases outside the pack. The side that ingests the pack resolves those bases from its own object database.
- link: a Reticulum connection between two destinations.
- identified link: a link that carries an identity from its initiator. The repository node uses that identity for permission checks.
- announce recall: the RNS act of learning an identity for a destination hash from stored announces.
- resource: the RNS transfer protocol for data larger than one packet.
- response metadata: a msgpack prefix inside a response resource. RNS SPEC section 10.4 defines the prefix format.
- ABI: application binary interface. A table of function pointers between two code modules.

## How rngit works

The client code lives in the reticulum.js repository, package `@reticulum/rngit`. The node side is the rngit node in the Reticulum manual. This section records the protocol facts that a SolarOS port must match.

### Addresses and connections

- The remote URL has the form `rns://<hash>/<group>/<repo>`. The hash is 32 hexadecimal characters and names the node `git.repositories` destination.
- The client recalls the node identity with announce recall, opens a link to that destination, and identifies with its own identity.
- The node grants read and write access per identity. A push requires write access for the client identity. The node admin grants this in the node access configuration.

### Requests and responses

- Four request paths exist: `/git/list`, `/git/fetch`, `/git/push`, and `/git/delete`.
- Requests are msgpack maps. Integer key `0x00` carries the repository path as `<group>/<repo>`.
- Responses are raw bytes. The first byte is a status code:

| Code | Meaning |
| --- | --- |
| `0x00` | ok |
| `0x01` | not allowed |
| `0x02` | invalid request |
| `0x03` | not found |
| `0xff` | node failure |

- `/git/list` returns the status, then one line per ref in the form `<sha> <ref>`. The last line is `@<head> HEAD`. The `for_push` flag requests the write-access listing.
- `/git/fetch` carries `refs` (each with `sha`, `ref`, and an optional per-ref `have`) and a `have` list of object ids. The node excludes all objects reachable from the `have` list. The reply is a resource with response metadata `{1: 0}` and the bundle bytes, or a plain status reply. A plain reply with status `0x00` and no bundle means that the client already holds every object.
- `/git/push` carries either `{local_ref, remote_ref, force, bundle}` or `operations` with one `{action: "update_ref", ref, sha, force}` entry. The node uses `update_ref` when no new objects move. The reply is a status reply.
- `/git/delete` carries `ref`. The reply is a status reply.

### Bundles

- The node answers `/git/fetch` with a Git bundle v2 file.
- A bundle is thin when the request carries a `have` list. Delta bases then live on the client side.
- Push bundles are complete. The bundle header names the pushed ref.

## What SolarOS has

- The Git app is `app_git` in the firmware. It lives in `src/apps/solar_os_git.c` and uses libgit2, vendored under `components/solaros_git`. A custom transport factory supports HTTPS and SSH. The shell command runs the work in a worker task and polls it. Ctrl+] cancels the work.
- The Reticulum module lives in this repository. The worker holds one RNS stack. The module has engines for LXMF and RRCP, and it exposes ABI tables to other code. This module is the place for the rngit client.
- The RNS layer already provides what the client needs:
  - `Transport::request_path` and `Identity::recall` for announce recall.
  - `Link::identify` for identified links.
  - `Link::request` with resource responses. LXMF sync uses this today.
  - A vendored MsgPack library.

## Gaps

- Compressed resources: microReticulum rejects an inbound resource that carries the compression flag. rngit nodes compress fetch bundle resources with bzip2 when that shrinks the data. A decode-only bzip2 implementation is a hard requirement. The reference bzip2 license is BSD-4-clause with an attribution exception. A license review must precede vendoring, or the project vendors a MIT-licensed decoder.
- Resource metadata: microReticulum does not parse the metadata prefix, a 3-byte size and a msgpack value. The fetch response metadata carries the result code. A minimal msgpack decoder is enough.
- Bundle format: parse and create bundle v2 headers in C. The format is small, and the JS package gives a reference.
- Pack work: libgit2 provides the rest. `git_odb_write_pack` ingests a pack and fixes a thin pack against the local object database. The fixup path exists in the vendored indexer. `git_packbuilder` builds push packs.

## Proposed design

### The engine in the Reticulum module

The rngit client engine lives in the reticulum module. It mirrors the RRCP pattern: it shares the worker RNS stack and exposes one ABI table. The git app drives it for `rns://` URLs.

The ABI sketch:

```c
#define SOLAR_OS_RETICULUM_GIT_ABI ...
typedef struct {
    uint32_t abi_version, struct_size;
    int (*open)(const char *hash_hex, const char *repo_path);
    int (*list)(bool for_push, char *out, size_t *size);
    int (*fetch)(const char *refs, const char *haves, const char *out_file);
    int (*push)(const char *ref, bool force, const char *bundle_file);
    int (*delete_ref)(const char *ref);
    int (*poll)(uint64_t *progress, uint32_t *status);
    int (*cancel)(void);
} reticulum_rngit_v1_t;
```

Operations must run as state machines on the worker loop. A fetch over LoRa can take hours. The engine must not block a task while it waits. The git worker task polls progress the same way it polls its work today.

### The integration options

Two ways to wire the git side exist.

| Aspect | A: smart subtransport | B: direct flows |
| --- | --- | --- |
| Negotiation | emulate the server side of the pkt-line protocol. libgit2 rounds differ from the isomorphic-git rounds that the JS bridge exploits | none. The client decides wants and haves itself |
| Risky libgit2 internals | response framing expectations | none. All APIs are public |
| Command surface | nearly free. The present clone, fetch, and push paths stay | reimplement clone, fetch, and push with libgit2 APIs, about 500 to 900 lines |
| Testability | hard to test offline | easy. Bundle parse, create, ingest, and pack build are pure functions |

We recommend option B for the first version. Option A can come later if command parity is wanted.

### The git app flows

- The git app routes an `rns://` URL before the transport factory sees it.
- Clone: list, request all advertised refs, receive the bundle, ingest the pack, create refs, and check out the head branch.
- Fetch and pull: list, request the refs the local repository lacks, send the local tips as the `have` list, receive the bundle, and ingest the pack. A thin pack is safe because the libgit2 indexer resolves the bases. Pull stays fast-forward only.
- Push: build the pack with `git_packbuilder`, wrap it in a bundle v2 header, and send `/git/push`. Send the `update_ref` operation when the node already holds every object.
- The remote URL is stored verbatim in `.git/config`. `git remote -v` and `git remote set-url` behave as usual.

### Limits

- The module assembles resources in RAM. A bundle must fit in PSRAM. Large repositories stay out of scope.
- A LoRa fetch of a real repository takes hours. The feature targets TCP and other fast bearers. Small transfers over LoRa are possible.
- The git app must report a clear error when the reticulum module is not installed.

## Testing

- Unit tests in the module host suite: msgpack request shapes, status parsing, bundle parse and create, and resource metadata decode.
- An interop test against a real rngit node, env-gated like the reticulum.js live tests.
- Firmware smoketests for the git command with `rns://` URLs over a local node.

## Changes by repository

- solaros-reticulum: the microReticulum overlay gains bzip2 decode and metadata extraction. A new engine, ABI header, and worker wiring follow. Host tests cover the pure parts.
- solar_os: the git app gains `rns://` routing and the ABI consumer. The Git version control manual topic needs an update for the new URL form.
