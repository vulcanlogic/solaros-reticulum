#include "reticulum_control.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "solar_os_reticulum.h"
#include "solar_os_lxmf.h"
#include "solar_os_rrcp.h"
extern "C" {
#include "solar_os_credentials.h"
#include "solar_os_memory.h"
#include "solar_os_messaging.h"
}

static void console_printf(const reticulum_console_t *io, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static void console_printf(const reticulum_console_t *io, const char *format, ...)
{
    char buffer[256];
    va_list args;
    va_start(args, format);
    const int count = vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    if (count < 0) return;
    if ((size_t)count < sizeof(buffer)) {
        io->write(buffer, count, io->user);
        return;
    }
    char *text = static_cast<char *>(solar_os_memory_alloc((size_t)count + 1U,
        SOLAR_OS_MEMORY_TRANSIENT, "reticulum.console"));
    if (!text) return;
    va_start(args, format);
    const int written = vsnprintf(text, (size_t)count + 1U, format, args);
    va_end(args);
    if (written == count) io->write(text, count, io->user);
    solar_os_memory_free(text);
}

static void console_writeln(const reticulum_console_t *io, const char *text)
{
    io->write(text, strlen(text), io->user);
    io->write("\n", 1, io->user);
}

static void console_invalid(const reticulum_console_t *io, const char *command,
    const char *field, const char *value, const char *expected, const char *usage, bool secret)
{
    console_printf(io, "%s: invalid %s '%s' (expected %s)\nusage: %s\n",
                   command, field, secret ? "[redacted]" : value, expected, usage);
}

static void reticulum_usage(const reticulum_console_t *io)
{
    console_writeln(io, "usage:");
    console_writeln(io, "  reticulum status");
    console_writeln(io, "  reticulum identity show");
    console_writeln(io, "  reticulum identity generate [--force]");
    console_writeln(
        io, "  reticulum identity import <private-key-hex>");
    console_writeln(io, "  reticulum identity export --private");
    console_writeln(io, "  reticulum announce");
    console_writeln(io, "  reticulum announces");
    console_writeln(io, "  reticulum lxmf status [instance]");
    console_writeln(io, "  reticulum lxmf announce [instance]");
    console_writeln(io, "  reticulum lxmf sync [instance]");
    console_writeln(io, "  reticulum lxmf propagation [node <destination-hex>|auto|none]");
    console_writeln(io, "  reticulum lxmf propagation interval <minutes>|off");
    console_writeln(io, "  reticulum lxmf open <destination-hex>");
    console_writeln(io, "  reticulum lxmf identity generate <instance> [--force]");
    console_writeln(io, "  reticulum rrcp status|kick|sync|grade|cancel");
    console_writeln(
        io, "start: job start reticulum <host> [port] [lora <radio> <profile>]");
    console_writeln(io, "       job start reticulum lora <radio> <profile>");
}

static void reticulum_error(const reticulum_console_t *io,
                            const char *operation,
                            esp_err_t error)
{
    console_printf(
        io, "reticulum %s: %s\n", operation, esp_err_to_name(error));
}

static void reticulum_status(const reticulum_console_t *io)
{
    solar_os_reticulum_status_t status;
    const esp_err_t error = solar_os_reticulum_get_status(&status);
    if (error != ESP_OK) {
        reticulum_error(io, "status", error);
        return;
    }
    console_printf(io, "Reticulum: %s\n",
                             status.running ? "running" : "stopped");
    if (!status.running) {
        return;
    }
    console_printf(io, "Identity: %s\n", status.identity_hash_hex);
    console_printf(io, "Destination: %s (%s.%s)\n",
                             status.destination_hex,
                             SOLAR_OS_RETICULUM_APP_NAME,
                             SOLAR_OS_RETICULUM_ASPECT);
    if (status.host[0] != '\0') {
        console_printf(
            io, "Server: %s:%u, %s, connects %" PRIu32 "\n",
            status.host, (unsigned)status.port,
            status.tcp_online ? "online" : "offline", status.connects);
        console_printf(
            io,
            "Frames: rx %" PRIu32 " (%" PRIu32 " B), tx %" PRIu32
            " (%" PRIu32 " B)\n",
            status.rx_frames, status.rx_bytes, status.tx_frames, status.tx_bytes);
    }
    if (status.radio[0] != '\0') {
        console_printf(
            io, "LoRa: %s (%s), %s, rx %" PRIu32 " (%" PRIu32 " B), tx %" PRIu32
            " (%" PRIu32 " B)\n",
            status.radio, status.profile,
            status.lora_online ? "online" : "offline",
            status.lora_rx_frames, status.lora_rx_bytes, status.lora_tx_frames,
            status.lora_tx_bytes);
        if (status.lora_heard) {
            console_printf(io, "LoRa last heard: %d dBm, SNR %d dB\n",
                                     (int)status.lora_rssi_dbm,
                                     (int)status.lora_snr_db);
        }
        if (status.lora_send_errors != 0U || status.lora_crc_errors != 0U ||
            status.lora_recoveries != 0U) {
            console_printf(
                io,
                "LoRa errors: send %" PRIu32 ", crc %" PRIu32
                ", radio recovered %" PRIu32 "\n",
                status.lora_send_errors, status.lora_crc_errors,
                status.lora_recoveries);
        }
    }
    console_printf(
        io,
        "Announces: rx %" PRIu32 ", tx %" PRIu32 ", paths %u\n",
        status.announces_received, status.announces_sent,
        (unsigned)status.paths);
    console_printf(
        io, "Exceptions: %" PRIu32 ", stack watermark: %" PRIu32 " bytes\n",
        status.exceptions, status.stack_watermark_bytes);
}

static bool reticulum_identity(const reticulum_console_t *io, int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[2], "show") == 0) {
        char hash[SOLAR_OS_RETICULUM_HASH_HEX_LEN];
        const esp_err_t error = solar_os_reticulum_identity_hash(hash);
        if (error == ESP_OK) {
            console_printf(io, "%s\n", hash);
        } else {
            reticulum_error(io, "identity show", error);
            console_printf(io, "Expected in %s. Restore that file, or make a new "
                                     "identity with: reticulum identity generate\n",
                                     solar_os_credentials_location());
        }
        return true;
    }
    if ((argc == 3 || argc == 4) && strcmp(argv[2], "generate") == 0 &&
        (argc == 3 || strcmp(argv[3], "--force") == 0)) {
        const esp_err_t error = solar_os_reticulum_identity_generate(argc == 4);
        if (error == ESP_OK) {
            console_writeln(io, "Reticulum identity generated");
        } else {
            reticulum_error(io, "identity generate", error);
        }
        return true;
    }
    if (argc == 4 && strcmp(argv[2], "import") == 0) {
        const esp_err_t error = solar_os_reticulum_identity_import(argv[3]);
        if (error == ESP_OK) {
            console_writeln(io, "Reticulum identity imported");
        } else {
            reticulum_error(io, "identity import", error);
        }
        return true;
    }
    if (argc == 4 && strcmp(argv[2], "export") == 0 &&
        strcmp(argv[3], "--private") == 0) {
        char key[SOLAR_OS_RETICULUM_PRIVATE_KEY_HEX_LEN];
        const esp_err_t error = solar_os_reticulum_identity_export_private(key);
        if (error == ESP_OK) {
            console_writeln(
                io, "WARNING: private identity; keep this secret");
            console_printf(io, "%s\n", key);
            solar_os_credentials_wipe(key, sizeof(key));
        } else {
            reticulum_error(io, "identity export", error);
        }
        return true;
    }
    return false;
}

static void reticulum_announces(const reticulum_console_t *io)
{
    solar_os_reticulum_announce_t records[SOLAR_OS_RETICULUM_ANNOUNCE_LOG];
    const size_t count = solar_os_reticulum_announce_snapshot(
        records, SOLAR_OS_RETICULUM_ANNOUNCE_LOG);
    for (size_t index = 0U; index < count; index++) {
        console_printf(
            io, "%s  hops %u  %" PRIu32 "s ago  %s\n",
            records[index].destination_hex,
            (unsigned)records[index].hops,
            records[index].age_ms / 1000U,
            records[index].app_data);
    }
    if (count == 0U) {
        console_writeln(io, "No announces received");
    }
}

/* Each LXMF instance, or only the one named; false when the name is not one. */
static bool reticulum_lxmf_next(const char *only, solar_os_messaging_provider_id_t *cursor,
                                solar_os_messaging_provider_status_t *status)
{
    while (solar_os_messaging_provider_next(cursor, status)) {
        if (strcmp(status->class_name, SOLAR_OS_LXMF_CLASS) == 0 &&
            (only == NULL || strcmp(status->name, only) == 0)) {
            return true;
        }
    }
    return false;
}

static void reticulum_lxmf_status(const reticulum_console_t *io,
                                  const solar_os_messaging_provider_status_t *instance)
{
    solar_os_lxmf_status_t status;
    if (solar_os_lxmf_get_status(instance->id, &status) != ESP_OK) {
        console_printf(io, "%s: unavailable\n", instance->name);
        return;
    }
    console_printf(io, "%s\n", instance->name);
    if (status.identity_error != ESP_OK) {
        console_printf(io, "  Identity: unavailable (%s); expected in %s\n",
                                 esp_err_to_name(status.identity_error),
                                 solar_os_credentials_location());
        console_printf(io, "  Restore that file, or make a new identity with: "
                                 "reticulum lxmf identity generate %s\n", instance->name);
    }
    console_printf(io, "  Delivery: %s\n",
                             status.attached ? status.destination_hex : "offline");
    console_printf(io, "  Name: %s\n", status.display_name);
    console_printf(io, "  New peers: %lu\n", (unsigned long)status.peers);
    console_printf(io, "  Links: %lu\n", (unsigned long)status.links);
    console_printf(io, "  Received: %lu (%lu rejected)\n",
                             (unsigned long)status.received,
                             (unsigned long)status.rejected);
    console_printf(io, "  Sent: %lu (%lu delivered, %lu to a propagation node, %lu failed)\n",
                             (unsigned long)status.sent,
                             (unsigned long)status.delivered,
                             (unsigned long)status.propagated,
                             (unsigned long)status.failed);
    solar_os_lxmf_settings_t settings;
    solar_os_lxmf_settings_get(&settings);
    if (status.propagation_node_hex[0] != '\0') {
        console_printf(io, "  Propagation node: %s (%u hop%s, stamp cost %lu%s)\n",
                                 status.propagation_node_hex,
                                 (unsigned)status.propagation_node_hops,
                                 status.propagation_node_hops == 1U ? "" : "s",
                                 (unsigned long)status.propagation_stamp_cost,
                                 settings.propagation_node[0] != '\0' ? ", set" : "");
    } else if (settings.propagation_node[0] != '\0') {
        console_printf(io, "  Propagation node: %s (set; not heard from yet)\n",
                                 settings.propagation_node);
    } else {
        console_writeln(io, "  Propagation node: none heard");
    }
    console_printf(io, "  Collected: %lu; last sync: %s\n",
                             (unsigned long)status.collected,
                             status.sync[0] != '\0' ? status.sync : "not yet");
    console_printf(io, "  Announces sent: %lu\n",
                             (unsigned long)status.announces_sent);
}

static void reticulum_lxmf_settings(const reticulum_console_t *io,
                                    const solar_os_lxmf_settings_t *settings)
{
    if (settings->propagation_node[0] != '\0') {
        console_printf(io, "Propagation node: %s\n", settings->propagation_node);
    } else if (settings->auto_node) {
        console_writeln(io, "Propagation node: auto (the nearest heard; "
                                      "sends only, collects when asked)");
    } else {
        console_writeln(io, "Propagation node: none");
    }
    if (settings->sync_interval_min != 0U) {
        console_printf(io, "Collect: every %lu minutes\n",
                                 (unsigned long)settings->sync_interval_min);
    } else {
        console_writeln(io, "Collect: only with reticulum lxmf sync");
    }
}

static bool reticulum_lxmf_propagation(const reticulum_console_t *io, int argc, char **argv)
{
    solar_os_lxmf_settings_t settings;
    solar_os_lxmf_settings_get(&settings);
    if (argc == 3) {
        reticulum_lxmf_settings(io, &settings);
        return true;
    }
    if (argc != 5) {
        return false;
    }
    if (strcmp(argv[3], "node") == 0) {
        settings.auto_node = strcmp(argv[4], "auto") == 0 ? 1U : 0U;
        if (settings.auto_node || strcmp(argv[4], "none") == 0) {
            settings.propagation_node[0] = '\0';
        } else if (!solar_os_lxmf_normalize_hash(argv[4], settings.propagation_node,
                                                 sizeof(settings.propagation_node))) {
            console_invalid(io, "reticulum lxmf propagation node", "node",
                                        argv[4], "32 hexadecimal characters, auto, or none",
                                        "reticulum lxmf propagation node <destination-hex>|auto|none",
                                        false);
            return true;
        }
    } else if (strcmp(argv[3], "interval") == 0) {
        unsigned long minutes = 0UL;
        if (strcmp(argv[4], "off") != 0) {
            char *end = NULL;
            minutes = strtoul(argv[4], &end, 10);
            if (end == argv[4] || *end != '\0' || minutes == 0UL ||
                minutes > SOLAR_OS_LXMF_SYNC_INTERVAL_MAX) {
                console_invalid(io, "reticulum lxmf propagation interval", "minutes",
                                            argv[4], "1 to 10080, or off",
                                            "reticulum lxmf propagation interval <minutes>|off",
                                            false);
                return true;
            }
        }
        settings.sync_interval_min = (uint32_t)minutes;
    } else {
        return false;
    }
    const esp_err_t error = solar_os_lxmf_settings_set(&settings);
    if (error != ESP_OK) {
        reticulum_error(io, "lxmf propagation", error);
        return true;
    }
    reticulum_lxmf_settings(io, &settings);
    return true;
}

static bool reticulum_lxmf(const reticulum_console_t *io, int argc, char **argv)
{
    if (argc >= 3 && strcmp(argv[2], "propagation") == 0) {
        return reticulum_lxmf_propagation(io, argc, argv);
    }
    if ((argc == 3 || argc == 4) &&
        (strcmp(argv[2], "status") == 0 || strcmp(argv[2], "announce") == 0 ||
         strcmp(argv[2], "sync") == 0)) {
        const char *only = argc == 4 ? argv[3] : NULL;
        const bool announce = strcmp(argv[2], "announce") == 0;
        const bool sync = strcmp(argv[2], "sync") == 0;
        solar_os_messaging_provider_id_t cursor = 0;
        solar_os_messaging_provider_status_t instance;
        bool any = false;
        while (reticulum_lxmf_next(only, &cursor, &instance)) {
            any = true;
            if (!announce && !sync) {
                reticulum_lxmf_status(io, &instance);
                continue;
            }
            const esp_err_t error = sync ? solar_os_lxmf_sync(instance.id) :
                                           solar_os_lxmf_announce(instance.id);
            if (error == ESP_ERR_INVALID_STATE) {
                console_printf(io, "%s: offline; start it with: job start reticulum <host> [port],"
                                         " and messages connect %s\n", instance.name, instance.name);
            } else if (error != ESP_OK) {
                console_printf(io, "%s: %s\n", instance.name, esp_err_to_name(error));
            } else if (sync) {
                console_printf(io, "%s: collecting from the propagation node; "
                                         "see: reticulum lxmf status %s\n",
                                         instance.name, instance.name);
            } else {
                console_printf(io, "%s: LXMF announce sent\n", instance.name);
            }
        }
        if (!any) {
            console_writeln(io, only ? "reticulum lxmf: no such LXMF instance" :
                "reticulum lxmf: no LXMF instance; add one with: messages add lxmf <name> [display-name]");
        }
        return true;
    }
    if ((argc == 5 || argc == 6) && strcmp(argv[2], "identity") == 0 &&
        strcmp(argv[3], "generate") == 0 &&
        (argc == 5 || strcmp(argv[5], "--force") == 0)) {
        solar_os_messaging_provider_id_t cursor = 0;
        solar_os_messaging_provider_status_t instance;
        if (!reticulum_lxmf_next(argv[4], &cursor, &instance)) {
            console_writeln(io, "reticulum lxmf: no such LXMF instance");
            return true;
        }
        const esp_err_t error = solar_os_lxmf_identity_generate(instance.id, argc == 6);
        if (error == ESP_OK) {
            console_printf(io, "%s: identity generated; its address has changed\n",
                                     instance.name);
        } else if (error == ESP_ERR_INVALID_STATE) {
            console_printf(io, "%s: has a working identity, or is online; to replace it, "
                                     "messages disconnect %s, then add --force\n",
                                     instance.name, instance.name);
        } else {
            reticulum_error(io, "lxmf identity generate", error);
        }
        return true;
    }
    if (argc == 4 && strcmp(argv[2], "open") == 0) {
        solar_os_conversation_id_t conversation = 0;
        const esp_err_t error = solar_os_lxmf_open(argv[3], &conversation);
        if (error == ESP_ERR_INVALID_ARG) {
            console_invalid(io,
                                        "reticulum lxmf open",
                                        "destination",
                                        argv[3],
                                        "32 hexadecimal characters",
                                        "reticulum lxmf open <destination-hex>",
                                        false);
        } else if (error != ESP_OK) {
            reticulum_error(io, "lxmf open", error);
        } else {
            console_printf(io,
                                     "conversation %lu; send with: "
                                     "messages send %lu <text>\n",
                                     (unsigned long)conversation,
                                     (unsigned long)conversation);
        }
        return true;
    }
    return false;
}

static void rrcp_usage(const reticulum_console_t *io)
{
    console_writeln(io, "usage:");
    console_writeln(io, "  reticulum rrcp status");
    console_writeln(io, "  reticulum rrcp kick");
    console_writeln(io, "  reticulum rrcp sync <share>");
    console_writeln(io, "  reticulum rrcp grade <job-id> <grade>");
    console_writeln(io, "  reticulum rrcp cancel <job-id>");
}

static void rrcp_result(const reticulum_console_t *io, const char *operation,
    esp_err_t error)
{
    if (error == ESP_OK) return;
    if (error == ESP_ERR_INVALID_STATE) {
        console_printf(io,
            "reticulum %s: no share mounted (start the worker with --share <name> --share-dir <dir>)\n",
            operation);
    } else {
        reticulum_error(io, operation, error);
    }
}

static void reticulum_rrcp(const reticulum_console_t *io, int argc, char **argv)
{
    if (argc == 2) {
        rrcp_usage(io);
        return;
    }
    if (strcmp(argv[2], "status") == 0) {
        char buffer[2048];
        rrcp_result(io, "rrcp status", solar_os_rrcp_status(buffer, sizeof(buffer)));
        if (buffer[0]) io->write(buffer, strlen(buffer), io->user);
        return;
    }
    if (argc == 3 && strcmp(argv[2], "kick") == 0) {
        rrcp_result(io, "rrcp kick", solar_os_rrcp_ctl("kick"));
        return;
    }
    if (argc == 4 && strcmp(argv[2], "sync") == 0) {
        char line[96];
        snprintf(line, sizeof(line), "sync %s", argv[3]);
        rrcp_result(io, "rrcp sync", solar_os_rrcp_ctl(line));
        return;
    }
    if (argc == 5 && strcmp(argv[2], "grade") == 0) {
        char line[128];
        snprintf(line, sizeof(line), "grade %s %s", argv[3], argv[4]);
        rrcp_result(io, "rrcp grade", solar_os_rrcp_ctl(line));
        return;
    }
    if (argc == 4 && strcmp(argv[2], "cancel") == 0) {
        char line[96];
        snprintf(line, sizeof(line), "cancel %s", argv[3]);
        rrcp_result(io, "rrcp cancel", solar_os_rrcp_ctl(line));
        return;
    }
    rrcp_usage(io);
}

void solar_os_reticulum_command(const reticulum_console_t *io, int argc, char **argv)
{
    if (argc == 1) {
        reticulum_usage(io);
        return;
    }
    if (argc == 2 && strcmp(argv[1], "status") == 0) {
        reticulum_status(io);
        return;
    }
    if (argc >= 3 && strcmp(argv[1], "identity") == 0 &&
        reticulum_identity(io, argc, argv)) {
        return;
    }
    if (argc == 2 && strcmp(argv[1], "announce") == 0) {
        const esp_err_t error = solar_os_reticulum_announce();
        if (error == ESP_OK) {
            console_writeln(io, "Reticulum announce sent");
        } else if (error == ESP_ERR_INVALID_STATE) {
            console_writeln(
                io, "reticulum announce: start it with: job start reticulum <host> [port]");
        } else {
            reticulum_error(io, "announce", error);
        }
        return;
    }
    if (argc == 2 && strcmp(argv[1], "announces") == 0) {
        reticulum_announces(io);
        return;
    }
    if (argc >= 3 && strcmp(argv[1], "lxmf") == 0 &&
        reticulum_lxmf(io, argc, argv)) {
        return;
    }
    if (argc >= 3 && strcmp(argv[1], "rrcp") == 0) {
        reticulum_rrcp(io, argc, argv);
        return;
    }
    reticulum_usage(io);
}
