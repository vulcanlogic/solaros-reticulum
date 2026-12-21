/* The grant-sync path (RRCP §9, cmd=lxm): capability grants and revocations
 * travel as sealed paper payloads over the spool, the receiver's §9 handler
 * unseals them with its own identity and merges the verified Dacar
 * operations into the same policy state the dispatcher evaluates — so a
 * revocation issued while the node was offline takes effect on the next
 * envelope, with no re-provisioning.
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
#include <Rrcp/Handlers.h>

namespace {

/* Build a cmd=lxm envelope: the execute cap authorizes the sender for the
 * paper handler; the payload is the sealed Dacar delta. */
Rrcp::Envelope paperEnvelope(Side &side, const std::string &dst_hex,
    const Rrcp::Bytes &payload, const std::string &cap, int64_t created_seconds)
{
    std::map<std::string, std::string> fields;
    fields["v"] = "1";
    fields["id"] = Rrcp::bytesToHex(Rrcp::bytesFromRns(RNS::Cryptography::random(4)));
    fields["grade"] = "A";
    fields["src"] = side.identity_hex;
    fields["dst"] = dst_hex;
    fields["created"] = std::to_string(created_seconds);
    fields["ttl"] = std::to_string(Rrcp::DEFAULT_TTL);
    fields["cmd"] = "lxm";
    fields["args"] = "";
    fields["cap"] = cap;
    return Rrcp::Envelope(fields, payload);
}

} // namespace

int main()
{
    NOW = static_cast<int64_t>(time(nullptr));
    char base[] = "/tmp/rrcp-grant-test.XXXXXX";
    assert(mkdtemp(base));
    const std::string root = base;

    try {
        Side a = make_side(root + "/a", "a");
        Side b = make_side(root + "/b", "b");
        /* The §9 handler rides B's dispatcher, bound to the same policy the
         * allowlist evaluates — exactly the wiring the worker mounts. */
        b.dispatcher->handlers()["lxm"] =
            Rrcp::buildLxmHandler(b.policy.get(), b.identity);

        /* A grants B write at HLC T1 and syncs: the manifest's own cap
         * authorizes the envelope, and the grant lands in B's policy. */
        Rrcp::Bytes sender_b;
        (void)Rrcp::hexToBytes(b.identity_hex, sender_b);
        /* The mints take a packed HLC (Dacar::pack), exactly as the
         * built-in handlers mint theirs. */
        const uint64_t t1 = Dacar::pack(static_cast<uint64_t>(NOW) * 1000ULL, 0);
        const std::string write_cap = a.authority->mint("write", sender_b, t1);
        a.spool->enqueue(Rrcp::manifestEnvelope(*a.engine, *a.authority,
            a.identity_hex, b.identity_hex, Rrcp::DEFAULT_TTL, NOW));
        const auto first = carry(a, b);
        assert(first.size() == 1 && first[0].status == "delivered");

        /* B can still authorize against the now-replicated grant: a second
         * envelope carrying that same cap token gets in. */
        Rrcp::Envelope with_grant = Rrcp::manifestEnvelope(*a.engine,
            *a.authority, a.identity_hex, b.identity_hex, Rrcp::DEFAULT_TTL, NOW);
        with_grant.fields["cap"] = write_cap;
        (void)b.spool->receive(with_grant.serialize());
        const auto second = b.dispatcher->processRx("sneakernet", NOW);
        assert(second.size() == 1 && second[0].status == "delivered");

        /* A revokes its own write grant at HLC T2 and seals the delta as
         * paper. The execute cap on rrcp:cmd:lxm authorizes A's paper
         * envelope; the handler unseals and merges the revocation into
         * B's policy. The manifest sender self-grants, so this is the
         * grant the next envelope will present. */
        const uint64_t t2 = Dacar::pack((static_cast<uint64_t>(NOW) + 1) * 1000ULL, 0);
        Rrcp::Bytes sender_a;
        (void)Rrcp::hexToBytes(a.identity_hex, sender_a);
        const std::string revoke_token = a.authority->revoke("write", sender_a, t2);
        const std::string lxm_cap = a.authority->mintCommand("lxm", sender_a, t2);
        Rrcp::Bytes paper = Rrcp::sealPolicyPayload(b.identity, owner,
            {revoke_token}, static_cast<double>(NOW));
        Rrcp::Envelope sealed = paperEnvelope(a, b.identity_hex, paper, lxm_cap, NOW + 1);
        (void)b.spool->receive(sealed.serialize());
        const auto third = b.dispatcher->processRx("sneakernet", NOW);
        assert(third.size() == 1 && third[0].status == "delivered");

        /* The revoked world: the same write cap that opened the previous
         * envelope is now denied — the delta's own signature was the sole
         * authority that changed the verdict, with no re-provisioning. */
        Rrcp::Envelope after_revoke = Rrcp::manifestEnvelope(*a.engine,
            *a.authority, a.identity_hex, b.identity_hex, Rrcp::DEFAULT_TTL, NOW);
        after_revoke.fields["cap"] = write_cap;
        (void)b.spool->receive(after_revoke.serialize());
        const auto fourth = b.dispatcher->processRx("sneakernet", NOW);
        assert(fourth.size() == 1 && fourth[0].status == "rejected");
    } catch (const Rrcp::Error &error) {
        printf("unexpected failure: %s\n", error.what());
        assert(false);
    }

    (void)system(("rm -rf " + root).c_str());
    printf("rrcp_grant_test passed\n");
    return 0;
}
