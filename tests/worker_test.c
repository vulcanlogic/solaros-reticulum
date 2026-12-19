#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <pthread.h>
#include <string.h>
#include <time.h>

#include "reticulum_control.h"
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

static const reticulum_control_v1_t control = {
    .abi_version = SOLAR_OS_RETICULUM_CONTROL_ABI, .struct_size = sizeof(control),
    .start = transport_start, .step = transport_step, .stop = transport_stop,
};

static int discover(void)
{
    return SOLAR_OS_NATIVE_OK;
}

static int discover_provider(solar_os_native_handle_t lease)
{
    assert(discovery_leased && lease == 2);
    return SOLAR_OS_NATIVE_OK;
}

static int acquire(const char *id, uint32_t version, uint32_t size,
    solar_os_native_handle_t *lease, const void **api)
{
    assert(!strcmp(id, SOLAR_OS_RETICULUM_PROVIDER_ID));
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

static int release(solar_os_native_handle_t lease)
{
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
    static const solar_os_native_messages_api_v1_t messages =
        {.abi_version = 1, .struct_size = sizeof(messages), .discover = discover};
    static const solar_os_native_library_service_api_v1_t libraries =
        {.abi_version = 1, .struct_size = sizeof(libraries), .acquire = acquire, .release = release};
    static const solar_os_native_thread_api_v1_t threads =
        {.abi_version = 1, .struct_size = sizeof(threads), .worker_start = worker_start, .worker_join = worker_join};
    static const solar_os_native_time_api_v1_t time =
        {.abi_version = 1, .struct_size = sizeof(time), .sleep_ms = sleep_ms};
    static const solar_os_native_jobs_api_v1_t jobs =
        {.abi_version = 1, .struct_size = sizeof(jobs), .find = find_job, .note_resource = note_resource};
    assert(abi == 1);
    if (!strcmp(name, SOLAR_OS_NATIVE_MESSAGES_SERVICE) && size <= sizeof(messages)) return &messages;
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
}
