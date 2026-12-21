/* Shared fixtures for the RRCP engine tests: one provisioning pair (owner
 * key, namespace salt), and spool sides wired over the SolarOS filesystem
 * seam — the same shape the Reticulum worker mounts on device. */
#pragma once

#include "../engine/solar_os_rrcp.h"
#include "solar_fs_stub.h"

#include <assert.h>
#include <stdio.h>
#include <string>

#include <map>
#include <memory>

#include <Rrcp/Auth.h>
#include <Rrcp/Dispatcher.h>
#include <Rrcp/Envelope.h>
#include <Rrcp/Handlers.h>
#include <Rrcp/Spool.h>
#include <Rrcp/Sync/Engine.h>
#include <Rrcp/Sneakernet.h>

#include <microReticulum.h>

int64_t NOW = 0;

Rrcp::FileSystem &files(void)
{
    return *solar_os_rrcp_filesystem();
}

/* The provisioning pair, shared by both sides exactly as the rrcp-provision
 * reference flow shares one owner key and one namespace salt. */
RNS::Identity owner;
const Rrcp::Bytes owner_key = Rrcp::bytesFromRns(owner.get_private_key());
const Rrcp::Bytes owner_pub = Rrcp::bytesFromRns(owner.get_public_key());
const Rrcp::Bytes owner_hash = Rrcp::ownerHashFromPublicKey(owner_pub);
const Rrcp::Bytes owner_seed(owner_key.begin() + 32, owner_key.end());
const Rrcp::Bytes salt = Rrcp::bytesFromRns(RNS::Cryptography::random(32));

struct Side {
    std::string root;
    std::string share_root;
    std::string identity_hex;
    RNS::Identity identity;
    std::map<std::string, Rrcp::ShareMount> mounts;
    std::unique_ptr<Rrcp::Spool> spool;
    std::unique_ptr<Rrcp::SyncIndex> index;
    std::unique_ptr<Rrcp::SyncEngine> engine;
    std::unique_ptr<Rrcp::ShareAuthority> authority;
    std::unique_ptr<Rrcp::SharePolicy> policy;
    std::unique_ptr<Rrcp::Dispatcher> dispatcher;
};

Side make_side(const std::string &base, const std::string &node)
{
    Side side;
    side.root = base + "/spool";
    side.share_root = base + "/share";
    RNS::Identity side_identity;
    side.identity = side_identity;
    side.identity_hex = Rrcp::bytesToHex(Rrcp::bytesFromRns(side_identity.hash()));
    files().mkdirs(side.root);
    files().mkdirs(side.share_root);
    side.spool = std::make_unique<Rrcp::Spool>(&files(), side.root);
    side.index = std::make_unique<Rrcp::SyncIndex>("notes", side.share_root, node);
    side.engine = std::make_unique<Rrcp::SyncEngine>(*side.index, side.share_root,
        &files(), NOW, Rrcp::joinPath(Rrcp::joinPath(side.root, "state"), "sync-notes.ndb"));
    side.authority = std::make_unique<Rrcp::ShareAuthority>("notes", owner_seed, owner_hash, salt);
    side.policy = std::make_unique<Rrcp::SharePolicy>(owner_hash, salt,
        Rrcp::Bytes(owner_pub.begin() + 32, owner_pub.end()));
    side.mounts["notes"] = Rrcp::ShareMount{side.engine.get(), side.authority.get(), ""};
    side.dispatcher = std::make_unique<Rrcp::Dispatcher>(side.spool.get(), side.policy.get(),
        Rrcp::buildHandlers(side.mounts, *side.spool, side.identity_hex, Rrcp::DEFAULT_TTL, NOW), NOW);
    return side;
}

/* Carry every queued job from *from* to *to*, then run the receiver's
 * dispatcher; the receipts come back. */
std::vector<Rrcp::Receipt> carry(Side &from, Side &to)
{
    for (const auto &job : from.spool->jobs("tx")) {
        (void)to.spool->receive(job.first.serialize());
        files().remove(job.second);
    }
    return to.dispatcher->processRx("sneakernet", NOW);
}

void converge(Side &a, Side &b, int rounds)
{
    for (int round = 0; round < rounds; ++round) {
        carry(a, b);
        carry(b, a);
    }
}


Rrcp::Envelope tampered(Rrcp::Envelope envelope)
{
    envelope.fields["cap"] = "not-a-real-cap";
    return envelope;
}

std::string contents(const std::string &path)
{
    const Rrcp::Bytes data = files().readFile(path);
    return std::string(data.begin(), data.end());
}
