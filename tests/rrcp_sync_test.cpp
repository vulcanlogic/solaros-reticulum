#include <stdio.h>
/* The RRCP folder-sync verb loop over the SolarOS filesystem seam: two
 * spool sides exchange sync-manifest, sync-pull and sync-delta envelopes,
 * files converge in both directions, concurrent edits keep their
 * .conflict copies, and a tampered capability is rejected. No RNS
 * transport: envelopes move the way a convergence layer hands them over —
 * read from the sender's tx/, stage into the receiver's rx/ via
 * Spool::receive, then run the §5 dispatcher with a self-attested bearer.
 */
#include "../engine/solar_os_rrcp.h"
#include "solar_fs_stub.h"

#include <assert.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <memory>
#include <string>

#include <Rrcp/Auth.h>
#include <Rrcp/Dispatcher.h>
#include <Rrcp/Envelope.h>
#include <Rrcp/Handlers.h>
#include <Rrcp/Spool.h>
#include <Rrcp/Sync/Engine.h>

#include <microReticulum.h>

namespace {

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
    RNS::Identity identity;
    side.identity_hex = Rrcp::bytesToHex(Rrcp::bytesFromRns(identity.hash()));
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

} // namespace

int main()
{
    NOW = static_cast<int64_t>(time(nullptr));
    char base[] = "/tmp/rrcp-sync-test.XXXXXX";
    assert(mkdtemp(base));
    const std::string root = base;

    try {
        Side a = make_side(root + "/a", "a");
        Side b = make_side(root + "/b", "b");

        /* Push: a file created on A reaches B through the verb loop. */
        files().writeFile(a.share_root + "/a.txt", Rrcp::Bytes{'h', 'e', 'l', 'l', 'o'});
        (void)a.engine->scan();
        a.spool->enqueue(Rrcp::manifestEnvelope(*a.engine, *a.authority,
            a.identity_hex, b.identity_hex, Rrcp::DEFAULT_TTL, NOW));
        converge(a, b, 3);
        assert(contents(b.share_root + "/a.txt") == "hello");

        /* Pull: a file created on B reaches A the same way. */
        files().writeFile(b.share_root + "/b.txt", Rrcp::Bytes{'w', 'o', 'r', 'l', 'd'});
        (void)b.engine->scan();
        b.spool->enqueue(Rrcp::manifestEnvelope(*b.engine, *b.authority,
            b.identity_hex, a.identity_hex, Rrcp::DEFAULT_TTL, NOW));
        converge(a, b, 3);
        assert(contents(a.share_root + "/b.txt") == "world");

        /* Concurrent edits keep both versions: the incoming delta lands,
         * the local one survives as the .conflict copy. */
        files().writeFile(a.share_root + "/a.txt", Rrcp::Bytes{'a', ' ', 'e', 'd', 'i', 't'});
        files().writeFile(b.share_root + "/a.txt", Rrcp::Bytes{'b', ' ', 'e', 'd', 'i', 't'});
        (void)a.engine->scan();
        (void)b.engine->scan();  // the daemon's periodic scan; conflict needs B to know its edit
        a.spool->enqueue(Rrcp::manifestEnvelope(*a.engine, *a.authority,
            a.identity_hex, b.identity_hex, Rrcp::DEFAULT_TTL, NOW));
        converge(a, b, 3);
        const std::vector<std::string> surviving = files().listDir(b.share_root);
        bool conflict_saved = false;
        for (const auto &name : surviving) {
            if (name.rfind("a.sync-conflict-", 0) == 0) conflict_saved = true;
        }
        assert(conflict_saved);
        assert(files().isFile(b.share_root + "/a.txt"));
        const bool b_edit_survives =
            contents(b.share_root + "/a.txt") == "b edit" ||
            [&conflict_saved, &b, &surviving]() {
                for (const auto &name : surviving) {
                    if (name.rfind("a.sync-conflict-", 0) == 0 &&
                        contents(b.share_root + "/" + name) == "b edit") return true;
                }
                return false;
            }();
        assert(b_edit_survives);

        /* Settle the verb loop before the adversarial cases: queues empty. */
        for (int round = 0; round < 8; ++round) {
            const auto ra = carry(a, b);
            const auto rb = carry(b, a);
            if (ra.empty() && rb.empty()) break;
        }

        /* A tampered capability is rejected, not dispatched. */
        files().writeFile(a.share_root + "/c.txt", Rrcp::Bytes{'c'});
        (void)a.engine->scan();
        Rrcp::Envelope job = Rrcp::manifestEnvelope(*a.engine, *a.authority,
            a.identity_hex, b.identity_hex, Rrcp::DEFAULT_TTL, NOW);
        (void)b.spool->receive(tampered(job).serialize());
        const auto receipts = b.dispatcher->processRx("sneakernet", NOW);
        assert(receipts.size() == 1);
        assert(receipts[0].status == "rejected");

        /* Replay: the same envelope received twice — delivered once, then
         * deduplicated by the seen/ marker, never re-dispatched. The second
         * copy stages onto the same rx/ filename (same id), so each
         * processRx pass carries one receipt. */
        (void)b.spool->receive(job.serialize());
        assert(b.dispatcher->processRx("sneakernet", NOW).size() == 1);
        (void)b.spool->receive(job.serialize());
        const auto duplicates = b.dispatcher->processRx("sneakernet", NOW);
        assert(duplicates.size() == 1);
        assert(duplicates[0].status == "duplicate");
    } catch (const Rrcp::Error &error) {
        printf("unexpected failure: %s\n", error.what());
        assert(false);
    }

    (void)system(("rm -rf " + root).c_str());
    printf("rrcp_sync_test passed\n");
    return 0;
}
