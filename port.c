#include "platform.h"
#include "reticulum_host.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>

#include "solar_os_native_client.h"
#include "solar_os_native_support.h"

#define SOLAR_OS_PRIVATE_CXX_RUNTIME_ONLY
#include <espdl/port.c>

static const solar_os_reticulum_port_v1_t *platform;
static const solar_os_native_contacts_api_v1_t *contacts;
static const solar_os_native_credentials_api_v1_t *credentials;
static const solar_os_native_fs_api_v1_t *files;
const solar_os_native_fs_api_v1_t *reticulum_fs(void) { return files; }
static const solar_os_native_identity_api_v1_t *identity;
static const solar_os_native_log_api_v1_t *logging;
static const solar_os_native_messages_api_v1_t *messages;
static const solar_os_native_clock_api_v1_t *wall_clock;
static const solar_os_native_memory_status_api_v1_t *memory_status;

int solar_os_reticulum_services_bind(solar_os_native_lookup_fn lookup)
{
    contacts = solar_os_native_contacts_get(lookup,
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_contacts_api_v1_t, flush));
    credentials = solar_os_native_credentials_get(lookup,
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_credentials_api_v1_t, wipe));
    files = solar_os_native_fs_get(lookup,
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_fs_api_v1_t, replace));
    identity = solar_os_native_identity_get(lookup,
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_identity_api_v1_t, get));
    logging = solar_os_native_log_get(lookup,
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_log_api_v1_t, vwrite));
    messages = solar_os_native_messages_get(lookup,
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_messages_api_v1_t, outbox_update));
    wall_clock = solar_os_native_clock_get(lookup,
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_clock_api_v1_t, get));
    memory_status = solar_os_native_memory_status_get(lookup,
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_memory_status_api_v1_t, status));
    return contacts && credentials && files && identity && logging && messages && wall_clock && memory_status ?
        SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
}

#undef isprint
#undef isxdigit

int solar_os_reticulum_port_bind(const solar_os_reticulum_port_v1_t *port)
{
    if (!port || port->abi_version != SOLAR_OS_RETICULUM_PORT_ABI ||
        port->struct_size < sizeof(*port) || port->sdk_layout != SOLAR_OS_RETICULUM_PORT_LAYOUT) {
        return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    }
    platform = port;
    return SOLAR_OS_NATIVE_OK;
}

#define RETICULUM_CALL(result, name, params, args) \
    result name params { return platform->call_##name args; }
#define RETICULUM_VOID(name, params, args) \
    void name params { platform->call_##name args; }
#define RETICULUM_LEGACY_SLOT(result, name, params, args)
#include "port_calls.inc"
#undef RETICULUM_LEGACY_SLOT
#undef RETICULUM_VOID
#undef RETICULUM_CALL

int *__errno(void) { return libc_api->errno_location(); }
int __xpg_strerror_r(int error, char *out, size_t size) { return libc_api->error_text(error, out, size); }
unsigned long strtoul(const char *text, char **end, int base) { return libc_api->parse_unsigned(text, end, base); }
const char *esp_err_to_name(esp_err_t error) { return libc_api->error_name(error); }

bool __atomic_compare_exchange_4(volatile void *address, void *expected, unsigned value,
                               bool weak, int success, int failure)
{
    (void)weak;
    (void)success;
    (void)failure;
    return threads->compare_exchange_32(address, expected, value);
}

unsigned __atomic_exchange_4(volatile void *address, unsigned value, int order)
{
    (void)order;
    return threads->exchange_32(address, value);
}

unsigned __atomic_fetch_add_4(volatile void *address, unsigned value, int order)
{
    (void)order;
    return threads->fetch_add_32(address, value);
}

size_t strnlen(const char *text, size_t capacity)
{
    size_t size = 0;
    while (size < capacity && text[size]) ++size;
    return size;
}

char *strncpy(char *out, const char *text, size_t capacity)
{
    const size_t size = strnlen(text, capacity);
    memcpy(out, text, size);
    memset(out + size, 0, capacity - size);
    return out;
}

int isprint(int ch) { return ch >= 0x20 && ch <= 0x7e; }
int isxdigit(int ch)
{
    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
}

size_t heap_caps_get_total_size(uint32_t caps)
{
    solar_os_memory_status_t status;
    memory_status->status(&status);
    return (caps & MALLOC_CAP_SPIRAM) ? status.external.total : status.internal.total;
}

esp_err_t solar_os_time_get_utc_epoch_ms(uint64_t *milliseconds)
{
    return solar_os_native_callback_result(wall_clock->epoch_ms(milliseconds));
}

int gettimeofday(struct timeval *tv, void *zone)
{
    (void)zone;
    uint64_t milliseconds;
    if (wall_clock->epoch_ms(&milliseconds) != SOLAR_OS_NATIVE_OK) milliseconds = clock_api->now_us() / 1000U;
    tv->tv_sec = milliseconds / 1000U;
    tv->tv_usec = (milliseconds % 1000U) * 1000U;
    return 0;
}

int clock_gettime(clockid_t clock, struct timespec *time)
{
    if (clock == CLOCK_MONOTONIC) {
        const uint64_t micros = clock_api->now_us();
        time->tv_sec = micros / 1000000U;
        time->tv_nsec = (micros % 1000000U) * 1000U;
    } else if (clock == CLOCK_REALTIME) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        time->tv_sec = tv.tv_sec;
        time->tv_nsec = tv.tv_usec * 1000L;
    } else {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

void reticulum_log_time(char *buffer, size_t capacity)
{
    solar_os_native_datetime_v1_t date;
    struct timeval now;
    gettimeofday(&now, NULL);
    if (wall_clock->get(SOLAR_OS_NATIVE_CLOCK_LOCAL, &date) == SOLAR_OS_NATIVE_OK) {
        snprintf(buffer, capacity, "%04u-%02u-%02u %02u:%02u:%02u.%03u",
            (unsigned)date.year, (unsigned)date.month, (unsigned)date.day,
            (unsigned)date.hour, (unsigned)date.minute, (unsigned)date.second,
            (unsigned)(now.tv_usec / 1000U));
    } else {
        snprintf(buffer, capacity, "%lu.%03lu", (unsigned long)now.tv_sec,
            (unsigned long)(now.tv_usec / 1000U));
    }
}

int usleep(useconds_t delay)
{
    clock_api->sleep_ms(delay / 1000U + (delay % 1000U != 0));
    return 0;
}

int open(const char *path, int flags, ...)
{
    mode_t mode = 0;
    if ((flags & O_CREAT) != 0) {
        va_list args;
        va_start(args, flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
    }
    return platform->file_open(path, flags, mode);
}

int fcntl(int fd, int command, ...)
{
    int flags = 0;
    if (command == F_SETFL) {
        va_list args;
        va_start(args, command);
        flags = va_arg(args, int);
        va_end(args);
    }
    return platform->file_control(fd, command, flags);
}

esp_err_t solar_os_log_write(solar_os_log_level_t level, const char *tag, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    const int result = logging->vwrite(level, tag, format, args);
    va_end(args);
    return solar_os_native_callback_result(result);
}

esp_err_t solar_os_contacts_find_endpoint(solar_os_messaging_provider_id_t provider,
    const uint8_t *address, size_t length, solar_os_endpoint_t *endpoint)
{
    solar_os_messaging_address_t key = {0};
    if (!address || !length || length > sizeof(key.bytes)) return ESP_ERR_INVALID_ARG;
    memcpy(key.bytes, address, length);
    key.length = length;
    return solar_os_native_callback_result(contacts->endpoint_find(provider, &key, endpoint));
}

esp_err_t solar_os_contacts_get(solar_os_contact_id_t id, solar_os_contact_t *contact)
{
    return solar_os_native_callback_result(contacts->get(id, contact));
}

esp_err_t solar_os_contacts_flush(void)
{
    return solar_os_native_callback_result(contacts->flush());
}

static esp_err_t apply_discovery(solar_os_messaging_provider_id_t provider,
    const uint8_t *address, size_t length, const char *name, uint32_t capabilities,
    uint64_t last_seen_ms, const void *metadata, size_t metadata_length,
    solar_os_contact_id_t *contact, solar_os_endpoint_id_t *endpoint, bool batch)
{
    solar_os_contact_discovery_v1_t discovery = {
        .provider = provider, .display_name = name, .capabilities = capabilities,
        .last_seen_ms = last_seen_ms, .provider_metadata = metadata,
        .provider_metadata_len = metadata_length,
    };
    if (!address || !length || length > sizeof(discovery.address.bytes)) return ESP_ERR_INVALID_ARG;
    memcpy(discovery.address.bytes, address, length);
    discovery.address.length = length;
    return solar_os_native_callback_result(contacts->upsert_discovered(&discovery, batch,
        contact, endpoint));
}

esp_err_t solar_os_contacts_import_discovered(solar_os_messaging_provider_id_t provider,
    const uint8_t *address, size_t length, const char *name, uint32_t capabilities,
    uint64_t last_seen_ms, const void *metadata, size_t metadata_length,
    solar_os_contact_id_t *contact, solar_os_endpoint_id_t *endpoint)
{
    return apply_discovery(provider, address, length, name, capabilities,
        last_seen_ms, metadata, metadata_length, contact, endpoint, true);
}

esp_err_t solar_os_contacts_upsert_discovered(solar_os_messaging_provider_id_t provider,
    const uint8_t *address, size_t length, const char *name, uint32_t capabilities,
    uint64_t last_seen_ms, const void *metadata, size_t metadata_length,
    solar_os_contact_id_t *contact, solar_os_endpoint_id_t *endpoint)
{
    return apply_discovery(provider, address, length, name, capabilities,
        last_seen_ms, metadata, metadata_length, contact, endpoint, false);
}

esp_err_t solar_os_credentials_init(void)
{
    solar_os_credentials_status_t status;
    return solar_os_native_callback_result(credentials->status(&status));
}

esp_err_t solar_os_credentials_find(solar_os_messaging_provider_id_t provider,
    solar_os_credential_kind_t kind, const char *label, solar_os_credential_info_t *record)
{
    return solar_os_native_callback_result(credentials->find(provider, kind, label, record));
}

esp_err_t solar_os_credentials_put(solar_os_messaging_provider_id_t provider,
    solar_os_credential_kind_t kind, const char *label, const void *secret,
    size_t size, bool replace, solar_os_credential_id_t *id)
{
    return solar_os_native_callback_result(credentials->put(provider, kind, label,
        secret, size, replace, id));
}

esp_err_t solar_os_credentials_read_secret(solar_os_credential_id_t id,
    void *secret, size_t capacity, size_t *size)
{
    return solar_os_native_callback_result(credentials->read_secret(id, secret, capacity, size));
}

void solar_os_credentials_wipe(void *buffer, size_t size)
{
    credentials->wipe(buffer, size);
}

void solar_os_identity_get_hostname(char *buffer, size_t capacity)
{
    if (!buffer || !capacity) return;
    solar_os_identity_v1_t device;
    buffer[0] = '\0';
    if (identity->get(&device) == SOLAR_OS_NATIVE_OK) strlcpy(buffer, device.hostname, capacity);
}

esp_err_t solar_os_storage_default_path(const char *relative, char *out, size_t capacity)
{
    return solar_os_native_callback_result(files->default_path(relative, out, capacity));
}

esp_err_t solar_os_storage_mkdir(const char *path)
{
    return solar_os_native_callback_result(files->mkdir(path, false, false));
}

esp_err_t solar_os_storage_replace_file(const char *staged, const char *active, const char *backup)
{
    const solar_os_native_fs_replacement_v1_t replacement = {staged, active, backup};
    return solar_os_native_callback_result(files->replace(&replacement, 1));
}

esp_err_t solar_os_messaging_conversation_get(solar_os_conversation_id_t id,
    solar_os_messaging_conversation_t *conversation)
{
    return solar_os_native_callback_result(messages->conversation_get(id, conversation));
}

size_t solar_os_messaging_conversation_snapshot(solar_os_messaging_conversation_t *conversations,
    size_t capacity)
{
    return messages->conversation_snapshot(conversations, capacity);
}

esp_err_t solar_os_messaging_conversation_upsert(const solar_os_messaging_conversation_upsert_t *request,
    solar_os_conversation_id_t *id)
{
    return solar_os_native_callback_result(messages->conversation_upsert(request, id));
}

esp_err_t solar_os_messaging_instance_remove(solar_os_messaging_provider_id_t id)
{
    return solar_os_native_callback_result(messages->provider_remove(id));
}

esp_err_t solar_os_messaging_join_update(solar_os_messaging_provider_id_t id, const char *target,
    solar_os_messaging_join_state_t state, const char *detail)
{
    return solar_os_native_callback_result(messages->join_update(id, target, state, detail));
}

esp_err_t solar_os_messaging_open_direct(solar_os_messaging_provider_id_t id, const char *target,
    solar_os_conversation_id_t *conversation)
{
    return solar_os_native_callback_result(messages->open_direct(id, target, conversation));
}

esp_err_t solar_os_messaging_outbox_peek(solar_os_messaging_provider_id_t id,
    solar_os_messaging_outbound_t *request)
{
    return solar_os_native_callback_result(messages->outbox_peek(id, request));
}

esp_err_t solar_os_messaging_outbox_update(uint32_t request, solar_os_delivery_state_t state, const char *detail)
{
    return solar_os_native_callback_result(messages->outbox_update(request, state, detail));
}

esp_err_t solar_os_messaging_provider_get_status(solar_os_messaging_provider_id_t id,
    solar_os_messaging_provider_status_t *status)
{
    const int result = messages->provider_info(id, status);
    if (result == SOLAR_OS_NATIVE_OK) status->last_error = solar_os_native_callback_result(status->last_error);
    return solar_os_native_callback_result(result);
}

bool solar_os_messaging_provider_next(solar_os_messaging_provider_id_t *cursor,
    solar_os_messaging_provider_status_t *status)
{
    if (!messages->provider_next(cursor, status)) return false;
    status->last_error = solar_os_native_callback_result(status->last_error);
    return true;
}

esp_err_t solar_os_messaging_provider_set_status(solar_os_messaging_provider_id_t id,
    bool running, bool connected, esp_err_t error, const char *detail)
{
    return solar_os_native_callback_result(messages->provider_set_status(id, running, connected,
        solar_os_native_result_value(error), detail));
}

esp_err_t solar_os_messaging_publish_inbound(const solar_os_messaging_inbound_t *request,
    bool *inserted, solar_os_message_key_t *key)
{
    return solar_os_native_callback_result(messages->publish_inbound(request, inserted, key));
}

void *solar_os_memory_calloc(size_t count, size_t size, solar_os_memory_class_t placement, const char *tag)
{
    if (size && count > SIZE_MAX / size) {
        return NULL;
    }
    void *result = solar_os_memory_alloc(count * size, placement, tag);
    if (result != NULL) {
        memset(result, 0, count * size);
    }
    return result;
}
