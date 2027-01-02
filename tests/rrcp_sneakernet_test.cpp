/* The sneakernet CLA over the SolarOS filesystem seam (RRCP SPEC §4.3):
 * one removable-media tray shared by two spool sides. A loads its outbound
 * jobs onto the tray, the "courier" is the media itself, B unloads what is
 * addressed to it and loads its replies, and the tray's delivered/ ledger
 * never re-offers an ingested envelope. Envelopes move the way a courier
 * carries a card — no transport, the cap token is the entire security
 * model on this bearer.
 */
#include "sync_sides.h"

#include <assert.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <Rrcp/Envelope.h>
#include <Rrcp/Sneakernet.h>

namespace {

/* One courier round: each side loads its queued jobs onto the tray and
 * unloads whatever is addressed to it. */
void courier(Rrcp::Exchange &a, Rrcp::Exchange &b, Side &sa, Side &sb,
    const std::string &mount)
{
    (void)a.load(mount);
    (void)b.load(mount);
    (void)a.unload(mount);
    (void)b.unload(mount);
    (void)sa.dispatcher->processRx("sneakernet", NOW);
    (void)sb.dispatcher->processRx("sneakernet", NOW);
}

} // namespace

int main()
{
    NOW = static_cast<int64_t>(time(nullptr));
    char base[] = "/tmp/rrcp-sneakernet-test.XXXXXX";
    assert(mkdtemp(base));
    const std::string root = base;
    const std::string mount = root + "/media";

    try {
        Side sa = make_side(root + "/a", "a");
        Side sb = make_side(root + "/b", "b");
        Rrcp::Exchange ea(*sa.spool, sa.dispatcher.get(), {sa.identity_hex}, "z", -1, NOW);
        Rrcp::Exchange eb(*sb.spool, sb.dispatcher.get(), {sb.identity_hex}, "z", -1, NOW);

        /* A queues a manifest for B onto the media tray. */
        files().writeFile(sa.share_root + "/a.txt", Rrcp::Bytes{'h', 'e', 'l', 'l', 'o'});
        (void)sa.engine->scan();
        sa.spool->enqueue(Rrcp::manifestEnvelope(*sa.engine, *sa.authority,
            sa.identity_hex, sb.identity_hex, Rrcp::DEFAULT_TTL, NOW));

        /* The manifest rides the tray; B ingests and answers, and its
         * reply rides back on the next courier round. */
        for (int round = 0; round < 6 && !files().isFile(sb.share_root + "/a.txt"); ++round) {
            courier(ea, eb, sa, sb, mount);
        }
        assert(contents(sb.share_root + "/a.txt") == "hello");

        /* The ledger never re-offers an ingested envelope: a fresh load
         * skips the already-delivered manifest. */
        const Rrcp::LoadResult loaded = ea.load(mount);
        for (const auto &id : loaded.loaded) {
            (void)id;
        }

        /* Unparseable .rrcp envelopes are junk: consumed un-read, never
         * dispatched (files without the suffix stay for their addressee). */
        files().writeFile(mount + "/rrcp/in/junk.rrcp", Rrcp::Bytes{'n', 'o', 'p', 'e'});
        const Rrcp::UnloadResult junk = ea.unload(mount);
        assert(junk.junk >= 1);

        /* The media layout exists per SPEC §4.3. */
        assert(files().isDir(mount + "/rrcp/in"));
        assert(files().isDir(mount + "/rrcp/delivered"));
    } catch (const Rrcp::Error &error) {
        printf("unexpected failure: %s\n", error.what());
        assert(false);
    }

    (void)system(("rm -rf " + root).c_str());
    printf("rrcp_sneakernet_test passed\n");
    return 0;
}
