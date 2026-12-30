#include "worker_compat.c"
#include <errno.h>
#include <stdatomic.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

#include "reticulum_client.h"
#include "reticulum_rrcp.h"
#include "solar_os_native_diagnostics_abi.h"
#include "solar_os_native_job_abi.h"

#define RETICULUM_WORKER_STACK_BYTES 16384U
#define RETICULUM_DEFAULT_PORT 4242U

/* The RRCP share mounts with the Reticulum stack: the worker drives one
 * Rrcp::Node (spool, sync engine, RNS transport) and maintains the SPEC
 * §7 status and control files. Step cadence follows the OS power profile:
 * charging (performance/balanced) drains continuously, battery paces,
 * low power idles. See the RRCP SPEC and engine/solar_os_rrcp.h. */
#define RRCP_STATUS_CAPACITY 2048U
#define RRCP_CTL_CAPACITY 1024U

static const solar_os_native_log_api_v1_t *log_api;
static char last_start_detail[160] = {0};

/* The worker keeps its import surface closed (the component builder
 * closes imports to the host ABI plus the mem/str primitives), so the
 * diagnostics go through the log service's text entry point with a
 * hand-rolled decimal formatter. */
static void append_number(char *out, size_t capacity, size_t used, unsigned value)
{
    char digits[12];
    size_t count = 0;
    do {
        digits[count++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value);
    while (count && used + 1U < capacity) out[used++] = digits[--count];
    if (used < capacity) out[used] = '\0';
}

static void worker_log(unsigned level, const char *text)
{
    if (log_api) (void)log_api->text(level, SOLAR_OS_RETICULUM_JOB_NAME, text);
}

static void worker_log_start(unsigned level, const char *prefix,
    const char *host, unsigned port, unsigned shares)
{
    char line[128];
    size_t used = 0;
    const size_t prefix_size = strlen(prefix);
    if (prefix_size < sizeof(line)) {
        memcpy(line, prefix, prefix_size);
        used = prefix_size;
        line[used] = '\0';
    }
    const size_t host_size = strlen(host);
    if (used + host_size + 24U < sizeof(line)) {
        line[used++] = ' ';
        memcpy(line + used, host, host_size);
        used += host_size;
        memcpy(line + used, " port=", 6U);
        used += 6U;
        append_number(line, sizeof(line), used, port);
        used = strlen(line);
        memcpy(line + used, " shares=", 8U);
        used += 8U;
        append_number(line, sizeof(line), used, shares);
        used = strlen(line);
    }
    worker_log(level, line);
}

typedef struct {
    char host[64];
    char radio[32];
    char profile[32];
    uint16_t port;
    char spool[96];
    char provisioning[96];
    char node_name[32];
    char peer[65];
    char grade[2];
    char media[96];
    uint8_t sync_manual;
    /* Up to four shares: one identity, one spool, one transport. */
    char share_names[4][32];
    char share_dirs[4][96];
    char share_peers[4][65];
    unsigned share_count;
} worker_configuration_t;

static const solar_os_native_thread_api_v1_t *threads;
static const solar_os_native_time_api_v1_t *time_api;
static const solar_os_native_jobs_api_v1_t *jobs;
static solar_os_native_lookup_fn lookup;
static const solar_os_native_library_service_api_v1_t *libraries;
static const solar_os_native_fs_api_v1_t *files;
static const solar_os_native_power_api_v1_t *power;
static const reticulum_control_v1_t *control;
static const reticulum_rrcp_v1_t *rrcp;
static solar_os_native_handle_t library_lease;
static solar_os_native_handle_t rrcp_lease;
static void *worker;
static worker_configuration_t configuration;
static atomic_bool ready;
static atomic_bool stop_requested;
static int start_result;

static bool copy_argument(char *out, size_t capacity, const char *input)
{
    const size_t size = strlen(input);
    if (!size || size >= capacity) return false;
    memcpy(out, input, size + 1U);
    return true;
}

static bool parse_port(const char *text, uint16_t *port)
{
    uint32_t value = 0;
    for (const char *it = text; *it; ++it) {
        if (*it < '0' || *it > '9') return false;
        value = value * 10U + (uint32_t)(*it - '0');
        if (value > UINT16_MAX) return false;
    }
    if (!value) return false;
    *port = (uint16_t)value;
    return true;
}

static bool argument_is(const char *text, const char *word)
{
    const size_t size = strlen(word);
    return strlen(text) == size && memcmp(text, word, size) == 0;
}

static bool flag_argument(char *out, size_t capacity, int argc, char **argv, int *index)
{
    return *index + 1 < argc && copy_argument(out, capacity, argv[*index + 1]) &&
        (*index += 2, true);
}

static bool parse_arguments(int argc, char **argv, worker_configuration_t *config)
{
    *config = (worker_configuration_t){.port = RETICULUM_DEFAULT_PORT, .grade = "z"};
    if (argc < 1 || !argv) return false;
    int i = argument_is(argv[0], SOLAR_OS_RETICULUM_JOB_NAME) ? 1 : 0;
    if (argc <= i) return false;
    if (!argument_is(argv[i], "lora")) {
        if (!copy_argument(config->host, sizeof(config->host), argv[i++])) return false;
        if (i < argc && !argument_is(argv[i], "lora") &&
            !argument_is(argv[i], "--spool") && !parse_port(argv[i++], &config->port)) {
            return false;
        }
    }
    while (i < argc) {
        if (argument_is(argv[i], "lora")) {
            return argc - i == 3 &&
                copy_argument(config->radio, sizeof(config->radio), argv[i + 1]) &&
                copy_argument(config->profile, sizeof(config->profile), argv[i + 2]);
        }
        if (argument_is(argv[i], "--spool")) {
            if (!flag_argument(config->spool, sizeof(config->spool), argc, argv, &i)) return false;
        } else if (argument_is(argv[i], "--rrcp-state")) {
            if (!flag_argument(config->provisioning, sizeof(config->provisioning), argc, argv, &i)) return false;
        } else if (argument_is(argv[i], "--share")) {
            if (config->share_count >= 4) return false;
            if (!flag_argument(config->share_names[config->share_count],
                sizeof(config->share_names[0]), argc, argv, &i)) return false;
            ++config->share_count;
        } else if (argument_is(argv[i], "--share-dir")) {
            if (config->share_count == 0) return false;
            if (!flag_argument(config->share_dirs[config->share_count - 1],
                sizeof(config->share_dirs[0]), argc, argv, &i)) return false;
        } else if (argument_is(argv[i], "--share-peer")) {
            if (config->share_count == 0) return false;
            if (!flag_argument(config->share_peers[config->share_count - 1],
                sizeof(config->share_peers[0]), argc, argv, &i)) return false;
        } else if (argument_is(argv[i], "--node-name")) {
            if (!flag_argument(config->node_name, sizeof(config->node_name), argc, argv, &i)) return false;
        } else if (argument_is(argv[i], "--peer")) {
            if (!flag_argument(config->peer, sizeof(config->peer), argc, argv, &i)) return false;
        } else if (argument_is(argv[i], "--grade")) {
            if (!flag_argument(config->grade, sizeof(config->grade), argc, argv, &i)) return false;
        } else if (argument_is(argv[i], "--media")) {
            if (!flag_argument(config->media, sizeof(config->media), argc, argv, &i)) return false;
        } else if (argument_is(argv[i], "--sync-manual")) {
            config->sync_manual = 1;
            ++i;
        } else {
            return false;
        }
    }
    if (config->share_count > 0 && !config->spool[0]) {
        /* Left empty: start() resolves the spool root against the default
         * volume once the filesystem service is bound, because the plain
         * POSIX calls behind a literal /sys path cannot reach it. */
    }
    for (unsigned index = 0; index < config->share_count; ++index) {
        if (!config->share_dirs[index][0]) return false;
    }
    return true;
}

/* The provisioning root holds the out-of-band provisioning pair (RRCP
 * §9.4): the owner's RNS private key (owner-key, 128-hex) for the share
 * owner, or provisioned caps (caps, one token per line) with the owner's
 * public key (owner-pub, 128-hex), plus the shared namespace salt
 * (cap-salt, 64-hex). Absent files mean self-mint. The files sit in the
 * resolved provisioning root, not the spool: private key material must
 * never ride a removable share volume. */
static bool read_state_file(const solar_os_native_fs_api_v1_t *fs, const char *dir,
    const char *name, char *out, size_t capacity)
{
    char path[SOLAR_OS_NATIVE_FS_PATH_MAX];
    if (fs->resolve(dir, name, path, sizeof(path)) != SOLAR_OS_NATIVE_OK) {
        worker_log(SOLAR_OS_NATIVE_LOG_ERROR, "provisioning resolve failed");
        return false;
    }
    solar_os_native_fs_metadata_v1_t metadata;
    if (fs->stat(path, &metadata) != SOLAR_OS_NATIVE_OK ||
        metadata.type != SOLAR_OS_NATIVE_FS_FILE ||
        metadata.bytes > capacity) {
        char note[96];
        memcpy(note, "provisioning stat failed ", 25U);
        const size_t name_size = strlen(name);
        if (25U + name_size + 1U <= sizeof(note)) {
            memcpy(note + 25U, name, name_size + 1U);
        } else if (25U + 1U <= sizeof(note)) {
            note[25U] = '\0';
        }
        worker_log(SOLAR_OS_NATIVE_LOG_ERROR, note);
        return false;
    }
    /* The trailing bytes beyond capacity - 1 are dropped here rather than
     * rejected above: files written with a trailing newline (the common
     * echo/copy form) then fit, and the strip below removes it. */
    size_t size = 0;
    if (fs->read(path, out, capacity - 1U, &size) != SOLAR_OS_NATIVE_OK) {
        worker_log(SOLAR_OS_NATIVE_LOG_ERROR, "provisioning read failed");
        return false;
    }
    out[size] = '\0';
    while (size && (out[size - 1] == '\n' || out[size - 1] == '\r')) out[--size] = '\0';
    return size > 0;
}

static void note_path(const char *path, const char *detail)
{
    solar_os_job_inspection_v1_t inspection;
    if (jobs->find(SOLAR_OS_RETICULUM_JOB_NAME, &inspection) == SOLAR_OS_NATIVE_OK) {
        (void)jobs->note_resource(SOLAR_OS_RETICULUM_JOB_NAME, inspection.status.generation,
            SOLAR_OS_JOB_RESOURCE_CUSTOM, path, detail);
    }
}

static void note_spool(const char *detail)
{
    note_path(configuration.spool, detail);
}

/* Resolve the provisioning root for this mount. The explicit --rrcp-state
 * flag wins. Otherwise private key material lands on internal flash when
 * the /flash volume is mounted; boards without it keep the RRCP spool
 * layout (<spool>/state) and the caller records the warning. */
static bool resolve_provisioning(const solar_os_native_fs_api_v1_t *fs,
    const worker_configuration_t *config, char *out, size_t capacity, bool *warned)
{
    *warned = false;
    if (config->provisioning[0]) return copy_argument(out, capacity, config->provisioning);
    solar_os_native_fs_metadata_v1_t metadata;
    if (fs->stat("/flash", &metadata) == SOLAR_OS_NATIVE_OK &&
        metadata.type == SOLAR_OS_NATIVE_FS_DIRECTORY &&
        copy_argument(out, capacity, "/flash/reticulum/rrcp")) return true;
    *warned = true;
    return fs->resolve(config->spool, "state", out, capacity) == SOLAR_OS_NATIVE_OK;
}

static bool rrcp_begin(const worker_configuration_t *config)
{
    if (config->share_count == 0 || !config->spool[0]) return false;
    if (libraries->acquire(SOLAR_OS_RETICULUM_PROVIDER_ID, SOLAR_OS_RETICULUM_RRCP_ABI,
            sizeof(reticulum_rrcp_v1_t), &rrcp_lease, (const void **)&rrcp) != SOLAR_OS_NATIVE_OK) {
        rrcp = NULL;
        return false;
    }
    if (rrcp) {
        char salt[65] = {0};
        char owner_key[129] = {0};
        char owner_pub[129] = {0};
        static char caps[2048];
        caps[0] = '\0';
        char state_dir[SOLAR_OS_NATIVE_FS_PATH_MAX] = {0};
        bool warned = false;
        if (files) {
            if (!resolve_provisioning(files, config, state_dir, sizeof(state_dir), &warned)) {
                state_dir[0] = '\0';
            }
        } else if (config->provisioning[0]) {
            (void)copy_argument(state_dir, sizeof(state_dir), config->provisioning);
        }
        if (state_dir[0]) {
            worker_log(SOLAR_OS_NATIVE_LOG_INFO, state_dir[0] ? "provisioning root resolved" : "no provisioning root");
        } else {
            worker_log(SOLAR_OS_NATIVE_LOG_WARN, "no provisioning root available");
        }
        if (files && state_dir[0]) {
            (void)read_state_file(files, state_dir, "cap-salt", salt, sizeof(salt));
            (void)read_state_file(files, state_dir, "owner-key", owner_key, sizeof(owner_key));
            (void)read_state_file(files, state_dir, "owner-pub", owner_pub, sizeof(owner_pub));
            (void)read_state_file(files, state_dir, "caps", caps, sizeof(caps));
        }
        solar_os_reticulum_rrcp_share_v1_t shares[4];
        for (unsigned index = 0; index < config->share_count; ++index) {
            shares[index] = (solar_os_reticulum_rrcp_share_v1_t){
                .share = config->share_names[index],
                .share_root = config->share_dirs[index],
                .peer = config->share_peers[index],
            };
        }
        const solar_os_reticulum_rrcp_config_v1_t rrcp_config = {
            .spool = config->spool,
            .shares = shares,
            .share_count = config->share_count,
            .node_name = config->node_name,
            .peer = config->peer,
            .max_grade = config->grade,
            .owner_key_hex = owner_key,
            .owner_pub_hex = owner_pub,
            .salt_hex = salt,
            .caps = caps,
            .media = config->media,
            .provisioning = state_dir,
        };
        if (rrcp->start(&rrcp_config) != SOLAR_OS_NATIVE_OK) {
            (void)libraries->release(rrcp_lease);
            rrcp_lease = 0;
            rrcp = NULL;
            return false;
        }
        note_spool("RRCP spool");
        if (warned) note_path(state_dir, "RRCP provisioning on the default volume");
        return true;
    }
    return false;
}

/* The Reticulum loop is the wakeup driver on a battery device: it runs
 * even when nothing happens, and every arriving announce adds one more
 * wakeup. Scale the loop with the power profile the same way the RRCP
 * cadence is scaled. The cost is bounded receive latency: a frame waits
 * at most one loop interval before processing. */
static uint32_t loop_interval_ms(void)
{
    solar_os_native_power_status_v1_t status;
    if (!power || power->status(&status) != SOLAR_OS_NATIVE_OK) return 5U;
    switch (status.effective_profile) {
    case SOLAR_OS_NATIVE_POWER_PERFORMANCE:
    case SOLAR_OS_NATIVE_POWER_BALANCED:
        return 5U;
    case SOLAR_OS_NATIVE_POWER_BATTERY:
        return 20U;
    default:
        return 100U;
    }
}

static uint32_t rrcp_interval_ms(void)
{
    solar_os_native_power_status_v1_t status;
    if (!power || power->status(&status) != SOLAR_OS_NATIVE_OK) return 1000U;
    switch (status.effective_profile) {
    case SOLAR_OS_NATIVE_POWER_PERFORMANCE:
    case SOLAR_OS_NATIVE_POWER_BALANCED:
        return 1000U;
    case SOLAR_OS_NATIVE_POWER_BATTERY:
        return 10000U;
    default:
        return 60000U;
    }
}

/* One maintenance pass: consume the SPEC §7.2 control file, run one
 * daemon iteration, and refresh the SPEC §7.1 status snapshot. File
 * maintenance degrades silently when the fs service is absent. With
 * manual sync, the daemon iteration is skipped: the control verbs
 * (kick, sync) run the engine when they arrive, so a schedule script
 * or a person paces the sync instead of the timer. Inbound sync needs
 * no timer either way: arrival dispatch runs from the transport
 * callbacks. */
static void rrcp_maintain(bool step_engine)
{
    static char control_bytes[RRCP_CTL_CAPACITY];
    static char status_bytes[RRCP_STATUS_CAPACITY];
    if (files) {
        char path[SOLAR_OS_NATIVE_FS_PATH_MAX];
        if (files->resolve("/", "sys/rrcp/ctl", path, sizeof(path)) == SOLAR_OS_NATIVE_OK) {
            size_t size = 0;
            if (files->read(path, control_bytes, sizeof(control_bytes) - 1U, &size) ==
                SOLAR_OS_NATIVE_OK && size) {
                control_bytes[size] = '\0';
                char *cursor = control_bytes;
                while (cursor && *cursor) {
                    char *line = cursor;
                    cursor = strchr(cursor, '\n');
                    if (cursor) *cursor++ = '\0';
                    if (*line) (void)rrcp->ctl(line);
                }
                (void)files->truncate(path, 0);
            }
        }
    }
    if (step_engine) rrcp->step();
    if (files && rrcp->status(status_bytes, sizeof(status_bytes)) == SOLAR_OS_NATIVE_OK) {
        char path[SOLAR_OS_NATIVE_FS_PATH_MAX];
        if (files->resolve("/", "sys/rrcp", path, sizeof(path)) == SOLAR_OS_NATIVE_OK &&
            files->mkdir(path, true, true) == SOLAR_OS_NATIVE_OK &&
            files->join(path, "status", path, sizeof(path)) == SOLAR_OS_NATIVE_OK) {
            (void)files->write(path, status_bytes, strlen(status_bytes), false);
        }
    }
}

static void run_worker(void *arg)
{
    const worker_configuration_t *config = arg;
    start_result = control->start(config->host, config->port, config->radio, config->profile);
    atomic_store(&ready, true);
    if (start_result != SOLAR_OS_NATIVE_OK) return;
    const bool spooling = rrcp_begin(config);
    uint64_t due = 0;
    while (!atomic_load(&stop_requested)) {
        control->step();
        if (spooling) {
            const uint64_t now = (uint64_t)time_api->now_us() / 1000U;
            if (now >= due) {
                rrcp_maintain(!config->sync_manual);
                due = now + (config->sync_manual ? 60000U : rrcp_interval_ms());
            }
        }
        time_api->sleep_ms(loop_interval_ms());
    }
    if (spooling) (void)rrcp->stop();
    (void)control->stop();
}

static void stop(void)
{
    atomic_store(&stop_requested, true);
    if (worker && threads->worker_join(worker)) return;
    worker = NULL;
    if (rrcp_lease) {
        (void)libraries->release(rrcp_lease);
        rrcp_lease = 0;
        rrcp = NULL;
    }
    if (library_lease) (void)libraries->release(library_lease);
    library_lease = 0;
    control = NULL;
}

static int start(int argc, char **argv)
{
    if (worker || library_lease) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
    if (!parse_arguments(argc, argv, &configuration)) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    worker_log_start(SOLAR_OS_NATIVE_LOG_INFO, "starting", configuration.host,
        (unsigned)configuration.port, (unsigned)configuration.share_count);
    int result = reticulum_open_control(lookup, &libraries, &library_lease, &control);
    if (result != SOLAR_OS_NATIVE_OK) {
        worker_log_start(SOLAR_OS_NATIVE_LOG_ERROR, "provider open failed", configuration.host,
            (unsigned)configuration.port, (unsigned)configuration.share_count);
        return result;
    }
    if (configuration.share_count > 0) {
        files = solar_os_native_fs_get(lookup, SOLAR_OS_NATIVE_THROUGH(solar_os_native_fs_api_v1_t, replace));
        power = solar_os_native_power_get(lookup, SOLAR_OS_NATIVE_THROUGH(solar_os_native_power_api_v1_t, status));
        if (files && !configuration.spool[0]) {
            /* The spool resolves against the default volume, exactly like
             * the /sys/rrcp control and status paths in rrcp_maintain: a
             * bare /sys path reaches the storage layer's plain POSIX
             * calls, which do not know the default volume. */
            if (files->resolve("/", "spool/rrcp", configuration.spool,
                    sizeof(configuration.spool)) != SOLAR_OS_NATIVE_OK) {
                worker_log(SOLAR_OS_NATIVE_LOG_ERROR, "spool path could not be resolved");
                (void)copy_argument(configuration.spool, sizeof(configuration.spool), "/sdcard/spool/rrcp");
            }
        }
    }
    atomic_store(&ready, false);
    atomic_store(&stop_requested, false);
    const int error = threads->worker_start(&worker, run_worker, &configuration,
        RETICULUM_WORKER_STACK_BYTES, 0);
    if (error) {
        worker_log_start(SOLAR_OS_NATIVE_LOG_ERROR, "worker thread failed", configuration.host,
            (unsigned)configuration.port, (unsigned)configuration.share_count);
        stop();
        return error == ENOMEM ? SOLAR_OS_NATIVE_ERROR_NO_MEMORY : SOLAR_OS_NATIVE_ERROR_FAILED;
    }
    while (!atomic_load(&ready)) time_api->sleep_ms(1);
    result = start_result;
    if (result != SOLAR_OS_NATIVE_OK) {
        /* The library records what went wrong; surface it before the
         * lease goes away, both to the log ring and for job status. */
        memset(last_start_detail, 0, sizeof(last_start_detail));
        if (control) (void)control->start_error(last_start_detail, sizeof(last_start_detail));
        worker_log_start(SOLAR_OS_NATIVE_LOG_ERROR, "start failed", configuration.host,
            (unsigned)configuration.port, (unsigned)configuration.share_count);
        if (last_start_detail[0]) worker_log(SOLAR_OS_NATIVE_LOG_ERROR, last_start_detail);
        stop();
        return result;
    }
    last_start_detail[0] = '\0';
    solar_os_job_inspection_v1_t inspection;
    if (jobs->find(SOLAR_OS_RETICULUM_JOB_NAME, &inspection) == SOLAR_OS_NATIVE_OK) {
        if (configuration.host[0]) (void)jobs->note_resource(SOLAR_OS_RETICULUM_JOB_NAME,
            inspection.status.generation, SOLAR_OS_JOB_RESOURCE_CUSTOM, configuration.host, "Reticulum TCP server");
        if (configuration.radio[0]) (void)jobs->note_resource(SOLAR_OS_RETICULUM_JOB_NAME,
            inspection.status.generation, SOLAR_OS_JOB_RESOURCE_CUSTOM, configuration.radio, "Reticulum packet radio");
    }
    return SOLAR_OS_NATIVE_OK;
}

static void worker_detail(solar_os_native_job_write_fn write, void *user)
{
    (void)user;
    char line[192];
    size_t used = 0;
    memcpy(line, "host=", 5U);
    used = 5U;
    const size_t host_size = strlen(configuration.host);
    if (host_size < sizeof(line) - used - 8U) {
        memcpy(line + used, configuration.host, host_size);
        used += host_size;
        memcpy(line + used, " port=", 6U);
        used += 6U;
        append_number(line, sizeof(line), used, (unsigned)configuration.port);
        used = strlen(line);
        memcpy(line + used, " shares=", 8U);
        used += 8U;
        append_number(line, sizeof(line), used, (unsigned)configuration.share_count);
        used = strlen(line);
    }
    write(line, used, user);
    write("\n", 1U, user);
    if (last_start_detail[0]) {
        size_t detail_size = 0;
        while (detail_size < sizeof(last_start_detail) && last_start_detail[detail_size]) ++detail_size;
        if (detail_size < sizeof(line)) write(last_start_detail, detail_size, user);
        write("\n", 1U, user);
    }
}

int app_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const solar_os_native_job_host_api_v1_t *host = solar_os_native_job_host_v1();
    if (!host || !host->get_service || !host->register_job) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    lookup = host->get_service;
    log_api = host->get_service(SOLAR_OS_NATIVE_LOG_SERVICE, SOLAR_OS_NATIVE_LOG_ABI,
        sizeof(solar_os_native_log_api_v1_t));
    threads = solar_os_native_thread_get(lookup, SOLAR_OS_NATIVE_THROUGH(solar_os_native_thread_api_v1_t, worker_join));
    time_api = solar_os_native_time_get(lookup, sizeof(*time_api));
    jobs = solar_os_native_jobs_get(lookup, SOLAR_OS_NATIVE_THROUGH(solar_os_native_jobs_api_v1_t, note_resource));
    if (!threads || !time_api || !jobs) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    static const solar_os_native_detailed_job_descriptor_v1_t descriptor = {
        .named = {
            .base = {
                .abi_version = SOLAR_OS_NATIVE_JOB_LIFECYCLE_ABI, .struct_size = sizeof(descriptor),
                .id = SOLAR_OS_RETICULUM_JOB_ID, .summary = "Reticulum over TCP and LoRa",
                .start = start, .stop = stop,
            },
            .name = SOLAR_OS_RETICULUM_JOB_NAME,
        },
        .detail = worker_detail,
    };
    return host->register_job(&descriptor.named.base);
}
