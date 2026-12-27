#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "reticulum_control.h"
#include "reticulum_rrcp.h"
#include "solar_os_native_client.h"
#include "solar_os_native_job_abi.h"
#include "solar_os_native_message_provider_abi.h"

int app_main(int argc, char **argv);

static solar_os_native_job_descriptor_v1_t job;
static pthread_t task;
static void (*worker_entry)(void *);
static bool leased, discovery_leased, joined, stopped, fail_start;
static unsigned resources;
static const char *expected_host, *expected_radio, *expected_profile;
static uint16_t expected_port;

static int transport_start(const char *host, uint16_t port, const char *radio, const char *profile)
{
    assert(leased);
    assert(!strcmp(host, expected_host) && port == expected_port);
    assert(!strcmp(radio, expected_radio) && !strcmp(profile, expected_profile));
    return fail_start ? SOLAR_OS_NATIVE_ERROR_NOT_FOUND : SOLAR_OS_NATIVE_OK;
}

static void transport_step(void)
{
    assert(leased);
}

static int transport_stop(void)
{
    assert(leased);
    stopped = true;
    return SOLAR_OS_NATIVE_OK;
}

/* The RRCP table the worker mounts when a share is configured. */
static int rrcp_starts, rrcp_stops, rrcp_steps;
static char rrcp_shares[4][32], rrcp_share_dirs[4][96], rrcp_share_peers[4][65];
static unsigned rrcp_share_count;
static char rrcp_peer[65], rrcp_grade[2];
static char rrcp_provisioning[128], rrcp_salt_hex[65];
static bool rrcp_fail_start;

static int rrcp_start(const solar_os_reticulum_rrcp_config_v1_t *config)
{
    assert(config && config->spool && config->share_count > 0 && config->shares);
    ++rrcp_starts;
    rrcp_share_count = config->share_count;
    for (unsigned index = 0; index < config->share_count && index < 4; ++index) {
        strncpy(rrcp_shares[index], config->shares[index].share,
            sizeof(rrcp_shares[index]) - 1);
        strncpy(rrcp_share_dirs[index], config->shares[index].share_root,
            sizeof(rrcp_share_dirs[index]) - 1);
        strncpy(rrcp_share_peers[index], config->shares[index].peer,
            sizeof(rrcp_share_peers[index]) - 1);
    }
    strncpy(rrcp_peer, config->peer, sizeof(rrcp_peer) - 1);
    strncpy(rrcp_grade, config->max_grade, sizeof(rrcp_grade) - 1);
    strncpy(rrcp_provisioning, config->provisioning ? config->provisioning : "",
        sizeof(rrcp_provisioning) - 1);
    strncpy(rrcp_salt_hex, config->salt_hex ? config->salt_hex : "",
        sizeof(rrcp_salt_hex) - 1);
    if (rrcp_fail_start) return SOLAR_OS_NATIVE_ERROR_FAILED;
    return SOLAR_OS_NATIVE_OK;
}

static int rrcp_stop(void)
{
    ++rrcp_stops;
    return SOLAR_OS_NATIVE_OK;
}

static void rrcp_step(void) { ++rrcp_steps; }

static int rrcp_status(char *buffer, size_t capacity)
{
    snprintf(buffer, capacity, "tx_count=0\n");
    return SOLAR_OS_NATIVE_OK;
}

static char rrcp_ctl_verbs[8][32];
static unsigned rrcp_ctl_calls_seen;

static int rrcp_ctl(const char *line)
{
    if (rrcp_ctl_calls_seen < 8) {
        strncpy(rrcp_ctl_verbs[rrcp_ctl_calls_seen], line, sizeof(rrcp_ctl_verbs[0]) - 1);
        ++rrcp_ctl_calls_seen;
    }
    return SOLAR_OS_NATIVE_OK;
}

extern const solar_os_native_fs_api_v1_t *reticulum_fs(void);

static const reticulum_rrcp_v1_t rrcp_table = {
    .abi_version = SOLAR_OS_RETICULUM_RRCP_ABI, .struct_size = sizeof(rrcp_table),
    .start = rrcp_start, .stop = rrcp_stop, .step = rrcp_step,
    .status = rrcp_status, .ctl = rrcp_ctl,
};

static const reticulum_control_v1_t control = {
    .abi_version = SOLAR_OS_RETICULUM_CONTROL_ABI, .struct_size = sizeof(control),
    .start = transport_start, .step = transport_step, .stop = transport_stop,
};

static int discover_provider(solar_os_native_handle_t lease)
{
    assert(discovery_leased && lease == 2);
    return SOLAR_OS_NATIVE_OK;
}

static int acquire(const char *id, uint32_t version, uint32_t size,
    solar_os_native_handle_t *lease, const void **api)
{
    assert(!strcmp(id, SOLAR_OS_RETICULUM_PROVIDER_ID));
    if (version == SOLAR_OS_RETICULUM_RRCP_ABI) {
        assert(size == sizeof(rrcp_table));
        *lease = 3;
        *api = &rrcp_table;
        return SOLAR_OS_NATIVE_OK;
    }
    if (version == SOLAR_OS_NATIVE_MESSAGE_PROVIDER_DISCOVERY_ABI) {
        static const solar_os_native_message_provider_discovery_v1_t discovery = {
            SOLAR_OS_NATIVE_MESSAGE_PROVIDER_DISCOVERY_ABI, sizeof(discovery), discover_provider,
        };
        assert(!discovery_leased && size == sizeof(discovery));
        discovery_leased = true;
        *lease = 2;
        *api = &discovery;
        return SOLAR_OS_NATIVE_OK;
    }
    assert(discovery_leased && !leased && version == control.abi_version && size == sizeof(control));
    leased = true;
    joined = stopped = false;
    *lease = 1;
    *api = &control;
    return SOLAR_OS_NATIVE_OK;
}

static int rrcp_release;

static int release(solar_os_native_handle_t lease)
{
    if (lease == 3) {
        ++rrcp_release;
        return SOLAR_OS_NATIVE_OK;
    }
    if (lease == 2) {
        assert(discovery_leased && leased);
        discovery_leased = false;
        return SOLAR_OS_NATIVE_OK;
    }
    assert(leased && lease == 1 && joined && (stopped || fail_start));
    leased = false;
    return SOLAR_OS_NATIVE_OK;
}

static void *run(void *arg)
{
    worker_entry(arg);
    return NULL;
}

static int worker_start(void **worker, void (*entry)(void *), void *arg,
    uint32_t stack_bytes, uint32_t core)
{
    assert(stack_bytes == 16384U && core == 0);
    worker_entry = entry;
    *worker = &task;
    return pthread_create(&task, NULL, run, arg);
}

static int worker_join(void *worker)
{
    assert(worker == &task && leased);
    const int result = pthread_join(task, NULL);
    if (!result) joined = true;
    return result;
}

static void sleep_ms(uint32_t delay)
{
    const struct timespec time = {.tv_nsec = delay * 1000000L};
    nanosleep(&time, NULL);
}

static int64_t now_us(void) { return 1; }

static void time_api_sleep(int milliseconds)
{
    const struct timespec delay = {.tv_nsec = (long)milliseconds * 1000000L};
    nanosleep(&delay, NULL);
}

static int find_job(const char *name, solar_os_job_inspection_v1_t *inspection)
{
    assert(!strcmp(name, SOLAR_OS_RETICULUM_JOB_NAME));
    *inspection = (solar_os_job_inspection_v1_t){.status.generation = 17};
    return SOLAR_OS_NATIVE_OK;
}

static int note_resource(const char *name, uint32_t generation,
    solar_os_job_resource_type_t type, const char *resource, const char *detail)
{
    assert(!strcmp(name, SOLAR_OS_RETICULUM_JOB_NAME));
    assert(generation == 17 && type == SOLAR_OS_JOB_RESOURCE_CUSTOM);
    assert(resource[0] && detail[0]);
    resources++;
    return SOLAR_OS_NATIVE_OK;
}

static const void *lookup(const char *name, uint32_t abi, uint32_t size)
{
    static const solar_os_native_library_service_api_v1_t libraries =
        {.abi_version = 1, .struct_size = sizeof(libraries), .acquire = acquire, .release = release};
    static const solar_os_native_thread_api_v1_t threads =
        {.abi_version = 1, .struct_size = sizeof(threads), .worker_start = worker_start, .worker_join = worker_join};
    static const solar_os_native_time_api_v1_t time =
        {.abi_version = 1, .struct_size = sizeof(time), .now_us = now_us, .sleep_ms = sleep_ms};
    static const solar_os_native_jobs_api_v1_t jobs =
        {.abi_version = 1, .struct_size = sizeof(jobs), .find = find_job, .note_resource = note_resource};
    assert(abi == 1);
    if (!strcmp(name, SOLAR_OS_NATIVE_FS_SERVICE) && size >= 8U) return reticulum_fs();
    if (!strcmp(name, SOLAR_OS_NATIVE_LIBRARY_SERVICE) && size <= sizeof(libraries)) return &libraries;
    if (!strcmp(name, SOLAR_OS_NATIVE_THREAD_SERVICE) && size <= sizeof(threads)) return &threads;
    if (!strcmp(name, SOLAR_OS_NATIVE_TIME_SERVICE) && size <= sizeof(time)) return &time;
    if (!strcmp(name, SOLAR_OS_NATIVE_JOBS_SERVICE) && size <= sizeof(jobs)) return &jobs;
    return NULL;
}

static int register_job(const solar_os_native_job_descriptor_v1_t *descriptor)
{
    assert(descriptor->struct_size == sizeof(solar_os_native_named_job_descriptor_v1_t));
    assert(!strcmp(descriptor->id, SOLAR_OS_RETICULUM_JOB_ID));
    const solar_os_native_named_job_descriptor_v1_t *named = (const void *)descriptor;
    assert(!strcmp(named->name, SOLAR_OS_RETICULUM_JOB_NAME));
    job = *descriptor;
    return SOLAR_OS_NATIVE_OK;
}

const solar_os_native_job_host_api_v1_t *solar_os_native_job_host_v1(void)
{
    static const solar_os_native_job_host_api_v1_t host = {
        .abi_version = 1, .struct_size = sizeof(host), .register_job = register_job, .get_service = lookup,
    };
    return &host;
}

int main(void)
{
    assert(app_main(0, NULL) == SOLAR_OS_NATIVE_OK);
    char *bad[] = {"reticulum", "example", "65536"};
    assert(job.start(3, bad) == SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT && !leased);

    char *shell[] = {"reticulum", "example", "1234", "lora", "radio0", "test"};
    expected_host = shell[1];
    expected_port = 1234;
    expected_radio = shell[4];
    expected_profile = shell[5];
    assert(job.start(6, shell) == SOLAR_OS_NATIVE_OK && leased && resources == 2);
    job.stop();
    assert(!leased && joined && stopped);

    char *script[] = {"lora", "radio1", "test"};
    expected_host = "";
    expected_port = 4242;
    expected_radio = script[1];
    expected_profile = script[2];
    fail_start = true;
    assert(job.start(3, script) == SOLAR_OS_NATIVE_ERROR_NOT_FOUND);
    assert(!leased && joined && !stopped && resources == 2);
    fail_start = false;
    assert(job.start(3, script) == SOLAR_OS_NATIVE_OK && resources == 3);
    job.stop();
    assert(!leased && joined && stopped);

    /* The RRCP share mounts with the transport and tears down with it. */
    char *shared[] = {"reticulum", "example", "1234", "--share", "notes",
        "--share-dir", "/notes", "--peer", "aa00", "--grade", "A"};
    expected_host = shared[1];
    expected_port = 1234;
    expected_radio = "";
    expected_profile = "";
    assert(job.start(11, shared) == SOLAR_OS_NATIVE_OK && leased);
    time_api_sleep(50);  /* let the worker thread mount the share */
    assert(rrcp_starts == 1 && rrcp_share_count == 1 &&
        !strcmp(rrcp_shares[0], "notes") && !strcmp(rrcp_share_dirs[0], "/notes") &&
        rrcp_share_peers[0][0] == '\0' && !strcmp(rrcp_peer, "aa00") &&
        !strcmp(rrcp_grade, "A") && resources == 6);
    job.stop();
    assert(rrcp_stops == 1 && rrcp_release == 1);

    /* Several shares mount into one node: two --share/--share-dir pairs,
     * one with a per-share peer overriding the global default. */
    char *multi[] = {"reticulum", "example", "1234",
        "--share", "notes", "--share-dir", "/notes",
        "--share", "docs", "--share-dir", "/documents", "--share-peer", "bb11",
        "--peer", "aa00"};
    expected_host = multi[1];
    expected_port = 1234;
    expected_radio = "";
    expected_profile = "";
    assert(job.start(15, multi) == SOLAR_OS_NATIVE_OK && leased);
    time_api_sleep(50);
    assert(rrcp_starts == 2 && rrcp_share_count == 2 &&
        !strcmp(rrcp_shares[1], "docs") && !strcmp(rrcp_share_dirs[1], "/documents") &&
        !strcmp(rrcp_share_peers[1], "bb11") &&
        rrcp_share_peers[0][0] == '\0' && !strcmp(rrcp_peer, "aa00") &&
        resources == 9);
    job.stop();

    /* Manual sync: the control file is still consumed (a ctl verb runs
     * the engine when it arrives), but the timer never steps it. */
    char manual_sandbox[] = "/tmp/worker-rrcp-manual.XXXXXX";
    assert(mkdtemp(manual_sandbox));
    setenv("SOLAR_FS_STUB_ROOT", manual_sandbox, 1);
    char manual_ctl[512], manual_status[512], manual_spool[512];
    snprintf(manual_ctl, sizeof(manual_ctl), "%s/sys/rrcp/ctl", manual_sandbox);
    snprintf(manual_status, sizeof(manual_status), "%s/sys/rrcp/status", manual_sandbox);
    snprintf(manual_spool, sizeof(manual_spool), "%s/spool", manual_sandbox);
    assert(mkdir(manual_spool, 0755) == 0 || errno == EEXIST);
    snprintf(manual_ctl, sizeof(manual_ctl), "%s/sys", manual_sandbox);
    assert(mkdir(manual_ctl, 0755) == 0 || errno == EEXIST);
    snprintf(manual_ctl, sizeof(manual_ctl), "%s/sys/rrcp", manual_sandbox);
    assert(mkdir(manual_ctl, 0755) == 0 || errno == EEXIST);
    snprintf(manual_ctl, sizeof(manual_ctl), "%s/sys/rrcp/ctl", manual_sandbox);
    FILE *manual_file = fopen(manual_ctl, "wb");
    assert(manual_file);
    fputs("kick\nsync notes\n", manual_file);
    fclose(manual_file);
    rrcp_ctl_calls_seen = 0;
    memset(rrcp_ctl_verbs, 0, sizeof(rrcp_ctl_verbs));
    rrcp_steps = 0;
    char *manual[] = {"reticulum", "example", "1234", "--share", "notes",
        "--share-dir", "/notes", "--spool", manual_spool, "--sync-manual"};
    expected_host = manual[1];
    expected_port = 1234;
    expected_radio = "";
    expected_profile = "";
    assert(job.start(10, manual) == SOLAR_OS_NATIVE_OK && leased);
    time_api_sleep(300);
    assert(rrcp_ctl_calls_seen >= 2);
    assert(rrcp_steps == 0);
    job.stop();
    unsetenv("SOLAR_FS_STUB_ROOT");

    /* A failed RRCP start degrades to messaging-only: the transport still
     * runs, and the table lease is released. */
    rrcp_starts = 0;
    rrcp_release = 0;
    const unsigned resources_before_failcase = resources;
    rrcp_fail_start = true;
    assert(job.start(11, shared) == SOLAR_OS_NATIVE_OK && leased);
    time_api_sleep(50);
    assert(rrcp_starts == 1 && rrcp_release == 1 &&
        resources == resources_before_failcase + 1);
    job.stop();
    rrcp_fail_start = false;
    /* The ctl file is consumed (each line reaches the engine, then the
     * file is truncated) and the status snapshot lands beside it, both
     * under the sandboxed fs service. */
    const unsigned resources_before_media = resources;
    char sandbox[] = "/tmp/worker-rrcp-fs.XXXXXX";
    assert(mkdtemp(sandbox));
    setenv("SOLAR_FS_STUB_ROOT", sandbox, 1);
    char ctl_path[512], status_path[512], spool_path[512];
    snprintf(ctl_path, sizeof(ctl_path), "%s/sys/rrcp/ctl", sandbox);
    snprintf(status_path, sizeof(status_path), "%s/sys/rrcp/status", sandbox);
    snprintf(spool_path, sizeof(spool_path), "%s/spool", sandbox);
    assert(mkdir(spool_path, 0755) == 0 || errno == EEXIST);
    char sys_dir[512];
    snprintf(sys_dir, sizeof(sys_dir), "%s/sys", sandbox);
    assert(mkdir(sys_dir, 0755) == 0 || errno == EEXIST);
    snprintf(sys_dir, sizeof(sys_dir), "%s/sys/rrcp", sandbox);
    assert(mkdir(sys_dir, 0755) == 0 || errno == EEXIST);
    FILE *ctl = fopen(ctl_path, "wb");
    assert(ctl);
    fputs("kick\nsync notes\n", ctl);
    fclose(ctl);
    rrcp_ctl_calls_seen = 0;
    memset(rrcp_ctl_verbs, 0, sizeof(rrcp_ctl_verbs));

    char *media[] = {"reticulum", "example", "1234", "--share", "notes",
        "--share-dir", "/notes", "--spool", spool_path};
    expected_host = media[1];
    expected_port = 1234;
    expected_radio = "";
    expected_profile = "";
    assert(job.start(9, media) == SOLAR_OS_NATIVE_OK && leased);
    time_api_sleep(300);
    /* No /flash volume in this sandbox: provisioning falls back to the
     * RRCP spool layout (<spool>/state). */
    char spool_state[512];
    snprintf(spool_state, sizeof(spool_state), "%s/state", spool_path);
    assert(!strcmp(rrcp_provisioning, spool_state));
    assert(rrcp_ctl_verbs[0][0] && !strcmp(rrcp_ctl_verbs[0], "kick"));
    assert(rrcp_ctl_verbs[1][0] && !strcmp(rrcp_ctl_verbs[1], "sync notes"));
    ctl = fopen(ctl_path, "rb");
    assert(ctl);
    char tail[16] = {0};
    size_t tail_size = fread(tail, 1, sizeof(tail) - 1, ctl);
    fclose(ctl);
    assert(tail_size == 0);
    FILE *status = fopen(status_path, "rb");
    assert(status);
    char snapshot[256] = {0};
    size_t snapshot_size = fread(snapshot, 1, sizeof(snapshot) - 1, status);
    fclose(status);
    assert(snapshot_size > 0 && strstr(snapshot, "tx_count=0") != NULL);
    job.stop();
    /* The fallback also warns: the provisioning material sits on the
     * default volume next to the spool. */
    assert(resources == resources_before_media + 3);

    /* Private key material defaults to internal flash when the /flash
     * volume exists, and the provisioning files there reach the engine. */
    char flash_dir[512], default_prov[512], salt_path[512];
    snprintf(flash_dir, sizeof(flash_dir), "%s/flash", sandbox);
    snprintf(default_prov, sizeof(default_prov), "%s/flash/reticulum/rrcp", sandbox);
    snprintf(salt_path, sizeof(salt_path), "%s/cap-salt", default_prov);
    assert(mkdir(flash_dir, 0755) == 0 || errno == EEXIST);
    snprintf(flash_dir, sizeof(flash_dir), "%s/flash/reticulum", sandbox);
    assert(mkdir(flash_dir, 0755) == 0 || errno == EEXIST);
    assert(mkdir(default_prov, 0755) == 0 || errno == EEXIST);
    FILE *salt = fopen(salt_path, "wb");
    assert(salt);
    fputs("00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff", salt);
    fclose(salt);
    rrcp_provisioning[0] = '\0';
    rrcp_salt_hex[0] = '\0';
    assert(job.start(9, media) == SOLAR_OS_NATIVE_OK && leased);
    time_api_sleep(300);
    assert(!strcmp(rrcp_provisioning, "/flash/reticulum/rrcp"));
    assert(!strcmp(rrcp_salt_hex,
        "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"));
    job.stop();

    /* An explicit --rrcp-state root wins over the internal-flash default. */
    char explicit_prov[512];
    snprintf(explicit_prov, sizeof(explicit_prov), "%s/volvelle-host", sandbox);
    assert(mkdir(explicit_prov, 0755) == 0 || errno == EEXIST);
    char *pinned[] = {"reticulum", "example", "1234", "--share", "notes",
        "--share-dir", "/notes", "--spool", spool_path, "--rrcp-state", explicit_prov};
    rrcp_provisioning[0] = '\0';
    rrcp_salt_hex[0] = '\0';
    assert(job.start(11, pinned) == SOLAR_OS_NATIVE_OK && leased);
    time_api_sleep(300);
    assert(!strcmp(rrcp_provisioning, explicit_prov));
    assert(rrcp_salt_hex[0] == '\0');
    job.stop();
    unsetenv("SOLAR_FS_STUB_ROOT");

}
