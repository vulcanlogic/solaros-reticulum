/* RRCP engine over the Reticulum library's Reticulum stack.
 *
 * Mounts one Rrcp::Node (spool + dispatcher + sync engine + RNS transport)
 * on the module's Reticulum instance and node identity. All entry points
 * serialize on one mutex: the worker task calls step(), and the shell
 * command surface (P3) calls status() and ctl() from its own task, so
 * both touch the same spool and transport state.
 *
 * see include/reticulum_rrcp.h for the ABI contract. Failures inside the
 * vendored engine throw Rrcp::Error; they are converted here, never
 * thrown across the library ABI.
 */

#include "solar_os_rrcp.h"

#include "solar_os_reticulum_internal.h"

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <Rrcp/Handlers.h>
#include <Rrcp/Node.h>
#include <Rrcp/Sneakernet.h>

#include "solar_os_log.h"

namespace {

constexpr const char *TAG = "rrcp";

/* The §9 ``cmd=lxm`` handler: grant-sync travels as sealed paper payloads
 * (RRCP SPEC §9) and lands in the same policy state the dispatcher
 * evaluates. The resolver stays off: the paper sender's identity verdict
 * is honest when unknown. */
void wire_lxm_handler(RNS::Identity &identity, Rrcp::Node &node)
{
    /* The dispatcher-shaped accessor mirrors the Python and JavaScript
     * ports' public dispatcher.policy attribute. */
    node.dispatcher().handlers()["lxm"] =
        Rrcp::buildLxmHandler(node.dispatcher().policy(), identity);
}

pthread_mutex_t engine_lock = PTHREAD_MUTEX_INITIALIZER;
std::unique_ptr<Rrcp::Node> engine;

/* The share state the node mounted, and the minter used for
 * ctl-triggered envelopes (sync <share>). Node owns its own minter for
 * the jobs it creates; this one shares the same provisioning, so minted
 * grants match. */
std::string share_name;
std::string peer_hash;
std::string max_grade;
std::string media_mount;
std::unique_ptr<Rrcp::CapMinter> ctl_minter;
std::unique_ptr<Rrcp::Exchange> media_exchange;

std::vector<std::string> split_lines(const char *text)
{
    std::vector<std::string> values;
    if (!text) return values;
    std::string line;
    for (const char *cursor = text;; ++cursor) {
        if (*cursor == '\n' || *cursor == '\0') {
            if (!line.empty()) values.push_back(line);
            line.clear();
            if (*cursor == '\0') break;
        } else if (*cursor != '\r') {
            line.push_back(*cursor);
        }
    }
    return values;
}

Rrcp::Bytes parse_hex_field(const char *text, const char *name)
{
    Rrcp::Bytes parsed;
    if (!Rrcp::hexToBytes(text ? text : "", parsed) || parsed.empty()) {
        throw Rrcp::Error(std::string(name) + " must be even-length hex");
    }
    return parsed;
}

/* Provisioning mode: mint from a full RNS owner private key, mint from
 * this node's own identity (self-mint), or replay provisioned caps. */
enum class MintMode { OwnerKey, Self, Provision };

MintMode select_mode(const solar_os_reticulum_rrcp_config_v1_t &config)
{
    if (config.owner_key_hex && config.owner_key_hex[0]) return MintMode::OwnerKey;
    if ((config.caps && config.caps[0]) || (config.owner_pub_hex && config.owner_pub_hex[0])) {
        return MintMode::Provision;
    }
    return MintMode::Self;
}

/* The provisioned tokens for the mounted share: share-labeled tokens win
 * over unlabeled ones (Rrcp/Node.cpp's loading order). */
std::map<std::string, std::string> provision_tokens(const std::vector<std::string> &values)
{
    Rrcp::ParsedCaps parsed = Rrcp::parseCaps(values);
    std::map<std::string, std::string> tokens;
    const auto labeled = parsed.labeled.find(share_name);
    if (labeled != parsed.labeled.end()) tokens = labeled->second;
    for (const auto &entry : parsed.unlabeled) {
        if (!tokens.count(entry.first)) tokens[entry.first] = entry.second;
    }
    return tokens;
}

RNS::Bytes derive_owner_public(const char *owner_key_hex);

/* Load the RRCP node options from the config and the Reticulum identity.
 * Self-mint without a salt generates one and persists it to
 * <spool>/state/cap-salt so later restarts share the same namespace. */
Rrcp::NodeOptions build_options(RNS::Identity &identity,
    const solar_os_reticulum_rrcp_config_v1_t &config, Rrcp::Bytes &salt)
{
    Rrcp::NodeOptions options;
    options.spoolRoot = config.spool;
    options.share = config.share;
    options.shareRoot = config.share_root;
    options.nodeName = (config.node_name && config.node_name[0]) ?
        config.node_name : config.share;
    if (config.peer && config.peer[0]) options.peer = config.peer;
    options.maxGrade = (config.max_grade && config.max_grade[0]) ? config.max_grade : "z";

    const MintMode mode = select_mode(config);
    if (mode == MintMode::Provision) {
        if (!config.owner_pub_hex || !config.owner_pub_hex[0]) {
            throw Rrcp::Error("provisioned shares require owner_pub_hex");
        }
        options.ownerPublicKey = parse_hex_field(config.owner_pub_hex, "owner_pub_hex");
        if (options.ownerPublicKey.size() != 64) {
            throw Rrcp::Error("owner_pub_hex must be 64 bytes");
        }
        options.caps = split_lines(config.caps);
        salt = parse_hex_field(config.salt_hex, "salt_hex");
        if (salt.size() != 32) throw Rrcp::Error("salt_hex must be 32 bytes");
        return options;
    }

    options.ownerPublicKey = Rrcp::bytesFromRns(
        mode == MintMode::OwnerKey ? derive_owner_public(config.owner_key_hex) :
        identity.get_public_key());
    if (mode == MintMode::OwnerKey) {
        const Rrcp::Bytes key = parse_hex_field(config.owner_key_hex, "owner_key_hex");
        options.ownerPrivateKey = Rrcp::Bytes(key.begin() + 32, key.end());
    } else {
        const Rrcp::Bytes full = Rrcp::bytesFromRns(identity.get_private_key());
        options.ownerPrivateKey = Rrcp::Bytes(full.begin() + 32, full.end());
    }
    if (config.salt_hex && config.salt_hex[0]) {
        salt = parse_hex_field(config.salt_hex, "salt_hex");
        if (salt.size() != 32) throw Rrcp::Error("salt_hex must be 32 bytes");
    } else {
        salt = Rrcp::bytesFromRns(RNS::Cryptography::random(32));
        const Rrcp::Bytes persisted(Rrcp::bytesToHex(salt).begin(),
            Rrcp::bytesToHex(salt).end());
        const std::string state = Rrcp::joinPath(config.spool, "state");
        solar_os_rrcp_filesystem()->mkdirs(state);
        solar_os_rrcp_filesystem()->writeFile(
            Rrcp::joinPath(state, "cap-salt"), persisted);
    }
    return options;
}

RNS::Bytes derive_owner_public(const char *owner_key_hex)
{
    const Rrcp::Bytes key = parse_hex_field(owner_key_hex, "owner_key_hex");
    if (key.size() != 64) throw Rrcp::Error("owner_key_hex must be 64 bytes");
    RNS::Identity owner(false);
    RNS::Bytes private_key;
    private_key.assign(key.data(), key.size());
    if (!owner.load_private_key(private_key)) {
        throw Rrcp::Error("owner_key_hex does not parse as an RNS identity");
    }
    return owner.get_public_key();
}

/* Build the share minter for ctl-triggered jobs (sync <share>) from the
 * same provisioning the node mounts. */
Rrcp::CapMinter *build_minter(RNS::Identity &identity, MintMode mode,
    const Rrcp::NodeOptions &options)
{
    if (mode == MintMode::Provision) {
        return new Rrcp::ProvisionedCaps(
            Rrcp::ownerHashFromPublicKey(options.ownerPublicKey), options.salt,
            Rrcp::Bytes(options.ownerPublicKey.begin() + 32, options.ownerPublicKey.end()),
            Rrcp::bytesFromRns(identity.hash()), options.share,
            provision_tokens(options.caps));
    }
    return new Rrcp::ShareAuthority(options.share, options.ownerPrivateKey,
        Rrcp::ownerHashFromPublicKey(options.ownerPublicKey), options.salt);
}

void append_line(std::string &out, const std::string &line)
{
    out.append(line);
    out.push_back('\n');
}

/* Find the queued or in-custody job with *id*. Returns the queue and the
 * (envelope, path) pair, or false when absent. */
bool find_job(Rrcp::Spool &spool, const std::string &id, std::string &queue,
    std::pair<Rrcp::Envelope, std::string> &found)
{
    for (const char *candidate : {"tx", "custody"}) {
        for (auto &job : spool.jobs(candidate)) {
            if (job.first.id() == id) {
                queue = candidate;
                found = job;
                return true;
            }
        }
    }
    return false;
}

} // namespace

esp_err_t solar_os_rrcp_start(const solar_os_reticulum_rrcp_config_v1_t *config)
{
    if (!config || !config->spool || !config->share || !config->share_root) {
        return ESP_ERR_INVALID_ARG;
    }
    pthread_mutex_lock(&engine_lock);
    if (engine) {
        pthread_mutex_unlock(&engine_lock);
        return ESP_ERR_INVALID_STATE;
    }
    RNS::Identity *identity = solar_os_reticulum_identity();
    RNS::Reticulum *reticulum = solar_os_reticulum_rns();
    if (!solar_os_reticulum_identity_ready() || !reticulum ||
        !solar_os_reticulum_running()) {
        pthread_mutex_unlock(&engine_lock);
        return ESP_ERR_INVALID_STATE;
    }
    try {
        Rrcp::Bytes salt;
        const Rrcp::NodeOptions options = build_options(*identity, *config, salt);
        const MintMode mode = select_mode(*config);
        share_name = options.share;
        peer_hash = options.peer;
        max_grade = options.maxGrade;
        ctl_minter.reset(build_minter(*identity, mode, options));
        engine.reset(new Rrcp::Node(*identity, *reticulum,
            solar_os_rrcp_filesystem(), options));
        wire_lxm_handler(*identity, *engine);
        if (config->media && config->media[0]) {
            media_mount = config->media;
            /* The exchange addresses this node by both its transport
             * destination hash and its identity hash; envelopes from the
             * paper/media bearers self-attest, so no link is needed. */
            media_exchange.reset(new Rrcp::Exchange(
                engine->spool(), &engine->dispatcher(),
                {engine->destinationHash(),
                 Rrcp::bytesToHex(Rrcp::bytesFromRns(identity->hash()))},
                options.maxGrade, -1, -1));
        }
        SOLAR_OS_LOGI(TAG, "mounted share=%s dest=%s", options.share.c_str(),
            engine->destinationHash().c_str());
    } catch (const std::exception &error) {
        engine.reset();
        ctl_minter.reset();
        media_exchange.reset();
        share_name.clear();
        peer_hash.clear();
        max_grade.clear();
        media_mount.clear();
        SOLAR_OS_LOGE(TAG, "start failed: %s", error.what());
        pthread_mutex_unlock(&engine_lock);
        return ESP_FAIL;
    }
    pthread_mutex_unlock(&engine_lock);
    return ESP_OK;
}

esp_err_t solar_os_rrcp_stop(void)
{
    pthread_mutex_lock(&engine_lock);
    const bool mounted = engine != nullptr;
    engine.reset();
    ctl_minter.reset();
    media_exchange.reset();
    share_name.clear();
    peer_hash.clear();
    max_grade.clear();
    media_mount.clear();
    pthread_mutex_unlock(&engine_lock);
    return mounted ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void solar_os_rrcp_step(void)
{
    pthread_mutex_lock(&engine_lock);
    Rrcp::Node *node = engine.get();
    if (node) {
        try {
            /* The sneakernet bearer first: media arrivals reach the
             * dispatcher before the RNS drain queues anything new. */
            if (media_exchange) {
                media_exchange->sync(media_mount);
            }
            node->runOnce();
        } catch (const std::exception &error) {
            SOLAR_OS_LOGE(TAG, "step failed: %s", error.what());
        }
    }
    pthread_mutex_unlock(&engine_lock);
}

esp_err_t solar_os_rrcp_status(char *buffer, size_t capacity)
{
    if (!buffer || capacity == 0) return ESP_ERR_INVALID_ARG;
    pthread_mutex_lock(&engine_lock);
    Rrcp::Node *node = engine.get();
    if (!node) {
        pthread_mutex_unlock(&engine_lock);
        return ESP_ERR_INVALID_STATE;
    }
    std::string text;
    try {
        const Rrcp::Transport &transport = node->transport();
        const bool linked = !transport.links.empty();
        append_line(text, std::string("link=reticulum state=") +
            (linked ? "up" : "down") + " max_grade=" + max_grade);
        append_line(text, "dest=" + Rrcp::bytesToHex(Rrcp::bytesFromRns(
            transport.destinationHash())));
        size_t tx_bytes = 0;
        const auto queued = node->spool().jobs("tx");
        for (const auto &job : queued) {
            tx_bytes += job.first.payload.size();
            append_line(text, "job=" + job.first.id() + " grade=" + job.first.grade() +
                " cmd=" + job.first.cmd() + " share=" + share_name +
                " bytes=" + std::to_string(job.first.payload.size()) + " state=queued");
        }
        const auto custody = node->spool().jobs("custody");
        for (const auto &job : custody) {
            append_line(text, "job=" + job.first.id() + " grade=" + job.first.grade() +
                " cmd=" + job.first.cmd() + " share=" + share_name +
                " bytes=" + std::to_string(job.first.payload.size()) + " state=custody");
        }
        append_line(text, "tx_count=" + std::to_string(queued.size()));
        append_line(text, "tx_bytes=" + std::to_string(tx_bytes));
        append_line(text, "custody_count=" + std::to_string(custody.size()));
    } catch (const std::exception &error) {
        SOLAR_OS_LOGE(TAG, "status failed: %s", error.what());
        pthread_mutex_unlock(&engine_lock);
        return ESP_FAIL;
    }
    pthread_mutex_unlock(&engine_lock);
    const size_t written = text.copy(buffer, capacity - 1);
    buffer[written] = '\0';
    return written == text.size() ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

esp_err_t solar_os_rrcp_ctl(const char *line)
{
    if (!line || !line[0]) return ESP_ERR_INVALID_ARG;
    pthread_mutex_lock(&engine_lock);
    Rrcp::Node *node = engine.get();
    if (!node) {
        pthread_mutex_unlock(&engine_lock);
        return ESP_ERR_INVALID_STATE;
    }
    try {
        const std::string text(line);
        if (text == "kick") {
            node->runOnce();
        } else if (text.rfind("sync ", 0) == 0) {
            const std::string share = text.substr(5);
            if (share != share_name || !ctl_minter) {
                throw Rrcp::Error("unknown share: " + share);
            }
            const Rrcp::ScanResult scanned = node->engine().scan();
            const std::string identity_hex = Rrcp::bytesToHex(Rrcp::bytesFromRns(
                solar_os_reticulum_identity()->hash()));
            if (!scanned.changed.empty() && !peer_hash.empty()) {
                const Rrcp::Bytes payload = node->engine().buildPushDelta(scanned.changed);
                if (!payload.empty()) {
                    node->spool().enqueue(Rrcp::deltaEnvelope(node->spool(),
                        *ctl_minter, identity_hex, peer_hash, share_name, payload));
                }
            }
            if (!peer_hash.empty()) {
                node->spool().enqueue(Rrcp::manifestEnvelope(node->engine(),
                    *ctl_minter, identity_hex, peer_hash));
            }
        } else if (text.rfind("grade ", 0) == 0) {
            const size_t split = text.find(' ', 6);
            const std::string id = text.substr(6, split == std::string::npos ?
                split : split - 6);
            const std::string grade = split == std::string::npos ? std::string() :
                text.substr(split + 1);
            if (id.empty() || grade.empty()) throw Rrcp::Error("grade <id> <grade>");
            std::pair<Rrcp::Envelope, std::string> job;
            std::string queue;
            if (!find_job(node->spool(), id, queue, job) || queue != "tx") {
                throw Rrcp::Error("not queued: " + id);
            }
            Rrcp::Envelope moved = job.first;
            moved.fields["grade"] = grade;
            node->spool().enqueue(moved);
            solar_os_rrcp_filesystem()->remove(job.second);
        } else if (text.rfind("cancel ", 0) == 0) {
            const std::string id = text.substr(7);
            std::pair<Rrcp::Envelope, std::string> job;
            std::string queue;
            if (!find_job(node->spool(), id, queue, job)) {
                throw Rrcp::Error("not queued: " + id);
            }
            solar_os_rrcp_filesystem()->remove(job.second);
        } else {
            pthread_mutex_unlock(&engine_lock);
            return ESP_ERR_INVALID_ARG;
        }
    } catch (const std::exception &error) {
        SOLAR_OS_LOGE(TAG, "ctl failed: %s", error.what());
        pthread_mutex_unlock(&engine_lock);
        return ESP_FAIL;
    }
    pthread_mutex_unlock(&engine_lock);
    return ESP_OK;
}
