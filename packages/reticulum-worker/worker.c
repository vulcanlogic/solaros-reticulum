#include <errno.h>
#include <stdatomic.h>
#include <string.h>

#include "reticulum_client.h"
#include "solar_os_native_job_abi.h"

#define RETICULUM_WORKER_STACK_BYTES 16384U
#define RETICULUM_DEFAULT_PORT 4242U

typedef struct {
    char host[64];
    char radio[32];
    char profile[32];
    uint16_t port;
} worker_configuration_t;

static const solar_os_native_thread_api_v1_t *threads;
static const solar_os_native_time_api_v1_t *time_api;
static const solar_os_native_jobs_api_v1_t *jobs;
static solar_os_native_lookup_fn lookup;
static const solar_os_native_library_service_api_v1_t *libraries;
static const reticulum_control_v1_t *control;
static solar_os_native_handle_t library_lease;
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

static bool parse_arguments(int argc, char **argv, worker_configuration_t *config)
{
    *config = (worker_configuration_t){.port = RETICULUM_DEFAULT_PORT};
    if (argc < 1 || !argv) return false;
    int i = argument_is(argv[0], SOLAR_OS_RETICULUM_JOB_NAME) ? 1 : 0;
    if (argc <= i) return false;
    if (!argument_is(argv[i], "lora")) {
        if (!copy_argument(config->host, sizeof(config->host), argv[i++])) return false;
        if (i < argc && !argument_is(argv[i], "lora") && !parse_port(argv[i++], &config->port)) return false;
    }
    if (i == argc) return true;
    return argc - i == 3 && argument_is(argv[i], "lora") &&
        copy_argument(config->radio, sizeof(config->radio), argv[i + 1]) &&
        copy_argument(config->profile, sizeof(config->profile), argv[i + 2]);
}

static void run_worker(void *arg)
{
    const worker_configuration_t *config = arg;
    start_result = control->start(config->host, config->port, config->radio, config->profile);
    atomic_store(&ready, true);
    if (start_result != SOLAR_OS_NATIVE_OK) return;
    while (!atomic_load(&stop_requested)) {
        control->step();
        time_api->sleep_ms(5);
    }
    (void)control->stop();
}

static void stop(void)
{
    atomic_store(&stop_requested, true);
    if (worker && threads->worker_join(worker)) return;
    worker = NULL;
    if (library_lease) (void)libraries->release(library_lease);
    library_lease = 0;
    control = NULL;
}

static int start(int argc, char **argv)
{
    if (worker || library_lease) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
    if (!parse_arguments(argc, argv, &configuration)) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    int result = reticulum_open_control(lookup, &libraries, &library_lease, &control);
    if (result != SOLAR_OS_NATIVE_OK) return result;
    atomic_store(&ready, false);
    atomic_store(&stop_requested, false);
    const int error = threads->worker_start(&worker, run_worker, &configuration,
        RETICULUM_WORKER_STACK_BYTES, 0);
    if (error) {
        stop();
        return error == ENOMEM ? SOLAR_OS_NATIVE_ERROR_NO_MEMORY : SOLAR_OS_NATIVE_ERROR_FAILED;
    }
    while (!atomic_load(&ready)) time_api->sleep_ms(1);
    result = start_result;
    if (result != SOLAR_OS_NATIVE_OK) {
        stop();
        return result;
    }
    solar_os_job_inspection_v1_t inspection;
    if (jobs->find(SOLAR_OS_RETICULUM_JOB_NAME, &inspection) == SOLAR_OS_NATIVE_OK) {
        if (configuration.host[0]) (void)jobs->note_resource(SOLAR_OS_RETICULUM_JOB_NAME,
            inspection.status.generation, SOLAR_OS_JOB_RESOURCE_CUSTOM, configuration.host, "Reticulum TCP server");
        if (configuration.radio[0]) (void)jobs->note_resource(SOLAR_OS_RETICULUM_JOB_NAME,
            inspection.status.generation, SOLAR_OS_JOB_RESOURCE_CUSTOM, configuration.radio, "Reticulum packet radio");
    }
    return SOLAR_OS_NATIVE_OK;
}

int app_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const solar_os_native_job_host_api_v1_t *host = solar_os_native_job_host_v1();
    if (!host || !host->get_service || !host->register_job) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    lookup = host->get_service;
    threads = solar_os_native_thread_get(lookup, SOLAR_OS_NATIVE_THROUGH(solar_os_native_thread_api_v1_t, worker_join));
    time_api = solar_os_native_time_get(lookup, sizeof(*time_api));
    jobs = solar_os_native_jobs_get(lookup, SOLAR_OS_NATIVE_THROUGH(solar_os_native_jobs_api_v1_t, note_resource));
    if (!threads || !time_api || !jobs) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    static const solar_os_native_named_job_descriptor_v1_t descriptor = {
        .base = {
            .abi_version = SOLAR_OS_NATIVE_JOB_LIFECYCLE_ABI, .struct_size = sizeof(descriptor),
            .id = SOLAR_OS_RETICULUM_JOB_ID, .summary = "Reticulum over TCP and LoRa",
            .start = start, .stop = stop,
        },
        .name = SOLAR_OS_RETICULUM_JOB_NAME,
    };
    return host->register_job(&descriptor.base);
}
