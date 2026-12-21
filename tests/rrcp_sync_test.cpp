/* The RRCP folder-sync verb loop over the SolarOS filesystem seam: two
 * spool sides exchange sync-manifest, sync-pull and sync-delta envelopes,
 * files converge in both directions, concurrent edits keep their
 * .conflict copies, and a tampered capability is rejected. No RNS
 * transport: envelopes move the way a convergence layer hands them over —
 * read from the sender's tx/, stage into the receiver's rx/ via
 * Spool::receive, then run the §5 dispatcher with a self-attested bearer.
 */
#include "sync_sides.h"

#include <assert.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <Rrcp/Dispatcher.h>
#include <Rrcp/Envelope.h>

namespace {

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
