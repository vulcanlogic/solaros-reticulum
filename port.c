#include "reticulum_crypto.h"
#include "reticulum_host.h"

#include <ctype.h>
#include <stdarg.h>
#include <string.h>
#include <sys/reent.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "solar_os_log.h"

#include "solar_os_native_client.h"
#include "solar_os_native_support.h"

#define SOLAR_OS_PRIVATE_CXX_RUNTIME_ONLY
#include <espdl/port.c>

static const solar_os_native_crypto_api_v1_t *crypto;
const solar_os_native_crypto_api_v1_t *reticulum_crypto(void) { return crypto; }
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
    crypto = solar_os_native_crypto_get(lookup,
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_crypto_api_v1_t, secure_random_reseed));
    contacts = solar_os_native_contacts_get(lookup,
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_contacts_api_v1_t, flush));
    credentials = solar_os_native_credentials_get(lookup,
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_credentials_api_v1_t, location));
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
    return crypto && contacts && credentials && files && identity && logging && messages && wall_clock && memory_status ?
        SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
}

#undef isprint
#undef isxdigit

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

#undef islower
#undef isalnum
#undef isspace
#undef tolower

/* The firmware exports no ctype functions (the ELF loader's libc symbol
 * table is disabled in the SolarOS sdkconfig) and the vendored ports call
 * them through <cctype>. ASCII-only, locale-free definitions. */
int islower(int ch) { return ch >= 'a' && ch <= 'z'; }
int isalnum(int ch)
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
}
int isspace(int ch) { return ch == ' ' || (ch >= '\t' && ch <= '\r'); }
int tolower(int ch) { return (ch >= 'A' && ch <= 'Z') ? ch + ('a' - 'A') : ch; }

/* The firmware's libc service exports parse_unsigned (strtoul above) but
 * no 64-bit signed parsing; the vendored ports reach them through
 * std::stoll and std::stoull. */
static unsigned long long parse_integer(const char *text, char **end, int base, int *negative)
{
    const char *cursor = text;
    while (isspace((unsigned char)*cursor)) ++cursor;
    int sign = 1;
    if (*cursor == '+' || *cursor == '-') {
        sign = *cursor == '-' ? -1 : 1;
        ++cursor;
    }
    if ((base == 0 || base == 16) && cursor[0] == '0' &&
        (cursor[1] == 'x' || cursor[1] == 'X') &&
        (isxdigit(cursor[2]) || cursor[2] == '\0')) {
        cursor += 2;
        base = 16;
    } else if (base == 0) {
        base = cursor[0] == '0' ? 8 : 10;
    }
    unsigned long long value = 0;
    const char *digits = cursor;
    while (*cursor) {
        int digit;
        if (*cursor >= '0' && *cursor <= '9') digit = *cursor - '0';
        else if (*cursor >= 'a' && *cursor <= 'z') digit = *cursor - 'a' + 10;
        else if (*cursor >= 'A' && *cursor <= 'Z') digit = *cursor - 'A' + 10;
        else break;
        if (digit >= base) break;
        if (value > (0xffffffffffffffffULL - (unsigned long long)digit) / (unsigned long long)base) {
            value = 0xffffffffffffffffULL;  /* saturate */
        } else {
            value = value * (unsigned long long)base + (unsigned long long)digit;
        }
        ++cursor;
    }
    if (end) *end = (char *)(cursor == digits ? text : cursor);
    *negative = sign < 0;
    return value;
}

long long strtoll(const char *text, char **end, int base)
{
    int negative = 0;
    unsigned long long magnitude = parse_integer(text, end, base, &negative);
    if (!negative) {
        return magnitude > 0x7fffffffffffffffULL ? 0x7fffffffffffffffLL : (long long)magnitude;
    }
    return magnitude > 0x8000000000000000ULL ? 0x8000000000000000LL : -(long long)magnitude;
}

unsigned long long strtoull(const char *text, char **end, int base)
{
    int negative = 0;
    unsigned long long value = parse_integer(text, end, base, &negative);
    return negative ? (unsigned long long)(0ULL - value) : value;
}

long strtol(const char *text, char **end, int base)
{
    return (long)strtoll(text, end, base);
}

/* The firmware builds with newlib and exports none of the conversion
 * helpers the vendored ports reach through <ctime>: only the SolarOS
 * native table and an empty customer table are registered with the ELF
 * loader. strftime backs the sync conflict stamps. */
static size_t format_two(char *out, unsigned value)
{
    out[0] = (char)('0' + (value / 10) % 10);
    out[1] = (char)('0' + value % 10);
    return 2;
}

size_t strftime(char *out, size_t size, const char *format, const struct tm *parts)
{
    size_t used = 0;
    for (const char *cursor = format; *cursor; ++cursor) {
        if (*cursor != '%' || !cursor[1]) {
            if (used + 1 >= size) return 0;
            out[used++] = *cursor;
            if (*cursor == '%') cursor++;
            continue;
        }
        ++cursor;
        unsigned value;
        switch (*cursor) {
            case 'Y': value = (unsigned)(parts->tm_year + 1900); break;
            case 'm': value = (unsigned)parts->tm_mon + 1; break;
            case 'd': value = (unsigned)parts->tm_mday; break;
            case 'H': value = (unsigned)parts->tm_hour; break;
            case 'M': value = (unsigned)parts->tm_min; break;
            case 'S': value = (unsigned)parts->tm_sec; break;
            default: return 0;  /* unsupported specifier */
        }
        if (used + 2 >= size) return 0;
        used += format_two(out + used, value);
    }
    if (used >= size) return 0;
    out[used] = '\0';
    return used;
}

/* Newlib's per-thread reent. The firmware's task reent is not exported to
 * modules, so the module carries its own; the C++ runtime only needs a
 * valid, initialized structure for its locale and errno state. _REENT_INIT
 * points the stdio slots at this module-local stdio array; the module
 * performs no stdio, so empty structures satisfy it. */
__FILE __sf[3];
static struct _reent module_reent = _REENT_INIT(module_reent);

struct _reent *__getreent(void)
{
    return &module_reent;
}

/* Wall time rides the clock service through the gettimeofday shim above. */
time_t time(time_t *out)
{
    struct timeval now;
    gettimeofday(&now, NULL);
    if (out) *out = now.tv_sec;
    return now.tv_sec;
}

/* UTC breakdown for the sync conflict stamps; proleptic Gregorian
 * civil-from-days, no timezone database. */
struct tm *gmtime_r(const time_t *clock, struct tm *result)
{
    long long seconds = (long long)*clock;
    long long days = seconds / 86400;
    long long remainder = seconds % 86400;
    if (remainder < 0) {
        remainder += 86400;
        days -= 1;
    }
    long long z = days + 719468;
    long long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned long long doe = (unsigned long long)(z - era * 146097);
    unsigned long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long year = (long long)yoe + era * 400;
    unsigned long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned long long mp = (5 * doy + 2) / 153;
    unsigned long long day = doy - (153 * mp + 2) / 5 + 1;
    unsigned long long month = mp < 10 ? mp + 3 : mp - 9;
    result->tm_year = (int)(year + (month <= 2) - 1900);
    result->tm_mon = (int)(month - 1);
    result->tm_mday = (int)day;
    result->tm_hour = (int)(remainder / 3600);
    result->tm_min = (int)((remainder % 3600) / 60);
    result->tm_sec = (int)(remainder % 60);
    result->tm_yday = (int)doy;
    result->tm_wday = (int)((days + 4) % 7 >= 0 ? (days + 4) % 7 : (days + 4) % 7 + 7);
    result->tm_isdst = 0;
    return result;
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

/* SolarOS reports the date in whole seconds. The uptime timer supplies the
 * fraction: `offset` is adjusted only when the sum leaves the reported second,
 * so it settles on the clock's own ticks and follows drift and clock changes. */
int gettimeofday(struct timeval *tv, void *zone)
{
    static unsigned lock;
    static int64_t offset, last;
    (void)zone;
    uint64_t milliseconds;
    const int64_t before = clock_api->now_us();
    const bool valid = wall_clock->epoch_ms(&milliseconds) == SOLAR_OS_NATIVE_OK;
    while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE)) clock_api->sleep_ms(1);
    int64_t now = clock_api->now_us();
    if (valid) {
        const int64_t second = (int64_t)milliseconds * 1000;
        if (now + offset < second) offset = second - now;
        else if (before + offset > second + 999999) offset = second + 999999 - before;
        now += offset;
    }
    /* Hold still for a small correction; a clock set back further is followed. */
    if (now < last && last - now < 1000000) now = last;
    last = now;
    __atomic_store_n(&lock, 0, __ATOMIC_RELEASE);
    tv->tv_sec = now / 1000000;
    tv->tv_usec = now % 1000000;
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

int getentropy(void *out, size_t size)
{
    if (size <= 256 && crypto->secure_random(out, size) == SOLAR_OS_NATIVE_OK) return 0;
    errno = EIO;
    return -1;
}

uint32_t arc4random(void)
{
    uint32_t value;
    if (getentropy(&value, sizeof(value)) != 0) abort();
    return value;
}

/* The RRCP engine logs handler failures through newlib stdio. Only
 * stderr exists here, and it maps onto the SolarOS log service, which
 * formats the arguments itself (no stdio internals are imported). */
int fprintf(FILE *stream, const char *format, ...)
{
    if (stream != stderr) return 0;
    va_list args;
    va_start(args, format);
    const int result = logging->vwrite(SOLAR_OS_LOG_LEVEL_WARN, "rrcp", format, args);
    va_end(args);
    return result;
}

/* The linked C++ runtime has a file-backed random_device fallback.
 * Its entropy sources here use getentropy and arc4random. */
ssize_t read(int fd, void *out, size_t size)
{
    (void)fd;
    (void)out;
    (void)size;
    errno = EBADF;
    return -1;
}

uint32_t esp_random(void)
{
    uint32_t value = 0;
    if (crypto->random((uint8_t *)&value, sizeof(value)) != SOLAR_OS_NATIVE_OK) abort();
    return value;
}

esp_err_t reticulum_random_bytes(uint8_t *out, size_t size)
{
    return solar_os_native_callback_result(crypto->random(out, size));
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

const char *solar_os_credentials_location(void)
{
    return credentials->location();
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

void reticulum_sha256_init(reticulum_sha256_t *state)
{
    state->handle = 0;
}

void reticulum_sha256_free(reticulum_sha256_t *state)
{
    if (state->handle) crypto->close(state->handle);
    state->handle = 0;
}

static int ensure_hash(reticulum_sha256_t *state)
{
    if (state->handle) return SOLAR_OS_NATIVE_OK;
    solar_os_native_handle_t handle;
    const int result = crypto->hash_create(&handle);
    if (result == SOLAR_OS_NATIVE_OK) state->handle = handle;
    return result;
}

esp_err_t reticulum_sha256_start(reticulum_sha256_t *state)
{
    int result = ensure_hash(state);
    if (result == SOLAR_OS_NATIVE_OK) result = crypto->hash_start(state->handle);
    return solar_os_native_callback_result(result);
}

esp_err_t reticulum_sha256_update(reticulum_sha256_t *state, const void *bytes, size_t size)
{
    return solar_os_native_callback_result(crypto->hash_update(state->handle, bytes, size));
}

esp_err_t reticulum_sha256_finish(reticulum_sha256_t *state, uint8_t digest[32])
{
    return solar_os_native_callback_result(crypto->hash_finish(state->handle, digest));
}

esp_err_t reticulum_sha256_clone(reticulum_sha256_t *target, const reticulum_sha256_t *source)
{
    int result = ensure_hash(target);
    if (result == SOLAR_OS_NATIVE_OK) result = crypto->hash_clone(target->handle, source->handle);
    return solar_os_native_callback_result(result);
}
