#include "solar_os_lxmf.h"

#include <string.h>
#include <pthread.h>

#include "solar_os_native_client.h"
#include "solar_os_native_support.h"

static pthread_mutex_t settings_lock = PTHREAD_MUTEX_INITIALIZER;
static solar_os_native_handle_t settings_file;
static const solar_os_native_saved_config_api_v1_t *storage;
static solar_os_lxmf_settings_t settings;
static bool settings_loaded;

static const solar_os_lxmf_settings_t default_settings = {
    .version = 2U,
    .sync_interval_min = SOLAR_OS_LXMF_SYNC_INTERVAL_DEFAULT,
};

static int open_settings(void)
{
    if (settings_file) return SOLAR_OS_NATIVE_OK;
    const solar_os_native_library_host_api_v1_t *host = solar_os_native_library_host_v1();
    storage = solar_os_native_saved_config_get(host->get_service, sizeof(*storage));
    return storage ? storage->open("lxmf", &settings_file) : SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
}

static bool settings_valid(const void *data, size_t length)
{
    const solar_os_lxmf_settings_t *candidate = data;
    char canonical[SOLAR_OS_LXMF_HASH_HEX_LEN];
    return length == sizeof(*candidate) && candidate->version == 2U &&
           candidate->sync_interval_min <= SOLAR_OS_LXMF_SYNC_INTERVAL_MAX &&
           candidate->auto_node <= 1U &&
           (candidate->propagation_node[0] == '\0' ||
            (solar_os_lxmf_normalize_hash(candidate->propagation_node, canonical,
                                          sizeof(canonical)) &&
             strcmp(canonical, candidate->propagation_node) == 0));
}

/* Callers hold settings_lock. */
static void load_locked(void)
{
    if (settings_loaded) {
        return;
    }
    solar_os_lxmf_settings_t loaded = {0};
    size_t length = 0U;
    if (open_settings() == SOLAR_OS_NATIVE_OK &&
        storage->load(settings_file, &loaded, sizeof(loaded), &length, settings_valid) == SOLAR_OS_NATIVE_OK) {
        settings = loaded;
    } else {
        settings = default_settings;
    }
    settings_loaded = true;
}

void solar_os_lxmf_settings_get(solar_os_lxmf_settings_t *out)
{
    if (pthread_mutex_lock(&settings_lock)) {
        *out = default_settings;
        return;
    }
    load_locked();
    *out = settings;
    pthread_mutex_unlock(&settings_lock);
}

esp_err_t solar_os_lxmf_settings_set(const solar_os_lxmf_settings_t *next)
{
    if (next == NULL || !settings_valid(next, sizeof(*next))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (pthread_mutex_lock(&settings_lock)) return ESP_ERR_NO_MEM;
    int result = open_settings();
    if (result == SOLAR_OS_NATIVE_OK) result = storage->save(settings_file, next, sizeof(*next));
    const esp_err_t error = solar_os_native_callback_result(result);
    if (error == ESP_OK) {
        settings = *next;
        settings_loaded = true;
    }
    pthread_mutex_unlock(&settings_lock);
    return error;
}

esp_err_t solar_os_lxmf_settings_close(void)
{
    if (!settings_file) return ESP_OK;
    const int result = storage->close(settings_file);
    if (result == SOLAR_OS_NATIVE_OK) settings_file = 0;
    return solar_os_native_callback_result(result);
}
