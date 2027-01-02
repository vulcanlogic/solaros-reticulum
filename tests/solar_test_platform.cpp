/* Host stand-ins for the SolarOS services the vendored RRCP engine's
 * microReticulum seam calls. The random source is /dev/urandom; the crypto
 * service implements SHA-256 and HMAC-SHA256 on the vendored Rrcp::Sha256,
 * which the upstream suites already verify against the Python oracle — so
 * hashes and tags here match the real mesh, not just each other. */
#include <stdio.h>
#include <string.h>

#if defined(__APPLE__)
#include <CommonCrypto/CommonCryptor.h>
#else
#include <openssl/evp.h>
#endif

#include <Rrcp/Sha256.h>

#include "solar_os_native_client.h"
#include "solar_os_reticulum_random.h"

/* The libc shims host_compat.h provides on Linux; the sync test builds
 * without that header so it can run on any host. */
extern "C" size_t strlcpy(char *out, const char *input, size_t capacity)
{
    const size_t length = strlen(input);
    if (capacity) {
        const size_t copied = length < capacity - 1 ? length : capacity - 1;
        memcpy(out, input, copied);
        out[copied] = '\0';
    }
    return length;
}

extern "C" size_t strnlen(const char *input, size_t capacity)
{
    size_t length = 0;
    while (length < capacity && input[length]) ++length;
    return length;
}

esp_err_t solar_os_reticulum_random(uint8_t *out, size_t size)
{
    FILE *urandom = fopen("/dev/urandom", "rb");
    if (!urandom || fread(out, 1, size, urandom) != size) {
        if (urandom) fclose(urandom);
        return ESP_FAIL;
    }
    fclose(urandom);
    return ESP_OK;
}

namespace {

Rrcp::Bytes sha256(const uint8_t *data, size_t size)
{
    Rrcp::Sha256 hash;
    hash.update(data, size);
    Rrcp::Bytes digest(Rrcp::SHA256_DIGEST_SIZE, 0);
    hash.finish(digest.data());
    return digest;
}

Rrcp::Bytes padded_key(const uint8_t *key, size_t size, uint8_t pad)
{
    Rrcp::Bytes block(64, pad);
    for (size_t index = 0; index < size && index < 64; ++index) {
        block[index] = static_cast<uint8_t>(key[index] ^ pad);
    }
    return block;
}

Rrcp::Bytes hmac_sha256(const uint8_t *key, size_t key_size,
    const uint8_t *message, size_t message_size)
{
    Rrcp::Sha256 inner;
    const Rrcp::Bytes ipad = padded_key(key, key_size, 0x36);
    inner.update(ipad.data(), ipad.size());
    inner.update(message, message_size);
    Rrcp::Bytes inner_digest(Rrcp::SHA256_DIGEST_SIZE, 0);
    inner.finish(inner_digest.data());

    Rrcp::Sha256 outer;
    const Rrcp::Bytes opad = padded_key(key, key_size, 0x5c);
    outer.update(opad.data(), opad.size());
    outer.update(inner_digest.data(), inner_digest.size());
    Rrcp::Bytes digest(Rrcp::SHA256_DIGEST_SIZE, 0);
    outer.finish(digest.data());
    return digest;
}

/* Open handles keep live streaming state; 16 concurrent handles is far
 * beyond what a test touches. */
struct HashState {
    bool used;
    Rrcp::Sha256 hash;
    Rrcp::Bytes hmac_key;
};
HashState states[16];

HashState *state_for(solar_os_native_handle_t handle)
{
    const size_t slot = static_cast<size_t>(handle) - 1;
    return slot < 16 ? &states[slot] : nullptr;
}

} // namespace

/* The reticulum_host.h service accessors, C linkage as the real port.c. */
extern "C" {

const solar_os_native_crypto_api_v1_t *reticulum_crypto(void)
{
    static const solar_os_native_crypto_api_v1_t crypto = [] {
        solar_os_native_crypto_api_v1_t api = {};
        api.random = [](uint8_t *out, size_t size) -> int {
            return solar_os_reticulum_random(out, size) == ESP_OK ?
                SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_FAILED;
        };
        api.hash_create = [](solar_os_native_handle_t *handle) -> int {
            for (size_t slot = 0; slot < 16; ++slot) {
                if (!states[slot].used) {
                    states[slot] = HashState{};
                    states[slot].used = true;
                    *handle = static_cast<solar_os_native_handle_t>(slot + 1);
                    return SOLAR_OS_NATIVE_OK;
                }
            }
            return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
        };
        api.hash_start = [](solar_os_native_handle_t handle) -> int {
            HashState *state = state_for(handle);
            if (!state) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
            state->hash.reset();
            return SOLAR_OS_NATIVE_OK;
        };
        api.hash_update = [](solar_os_native_handle_t handle, const void *bytes, size_t size) -> int {
            HashState *state = state_for(handle);
            if (!state) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
            state->hash.update(static_cast<const uint8_t *>(bytes), size);
            return SOLAR_OS_NATIVE_OK;
        };
        api.hash_finish = [](solar_os_native_handle_t handle, uint8_t digest[32]) -> int {
            HashState *state = state_for(handle);
            if (!state) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
            state->hash.finish(digest);
            return SOLAR_OS_NATIVE_OK;
        };
        api.hash_clone = [](solar_os_native_handle_t target, solar_os_native_handle_t source) -> int {
            HashState *to = state_for(target);
            HashState *from = state_for(source);
            if (!to || !from) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
            to->hash = from->hash;
            return SOLAR_OS_NATIVE_OK;
        };
        api.close = [](solar_os_native_handle_t handle) -> int {
            HashState *state = state_for(handle);
            if (state) state->used = false;
            return SOLAR_OS_NATIVE_OK;
        };
        api.hash_once = [](const void *bytes, size_t size, uint8_t digest[32]) -> int {
            const Rrcp::Bytes result = sha256(static_cast<const uint8_t *>(bytes), size);
            memcpy(digest, result.data(), result.size());
            return SOLAR_OS_NATIVE_OK;
        };
        api.aes_cbc = [](bool encrypt, const uint8_t *key, size_t key_size,
            const uint8_t iv[16], const uint8_t *in, size_t length, uint8_t *out) -> int {
            (void)key_size;
#if defined(__APPLE__)
            size_t moved = 0;
            /* Raw CBC, no padding: the µRNS seam enforces block-aligned
             * lengths and sized the output for exactly *length*. */
            const CCCryptorStatus status = CCCrypt(
                encrypt ? kCCEncrypt : kCCDecrypt, kCCAlgorithmAES, 0,
                key, kCCKeySizeAES256, iv, in, length, out, length, &moved);
            return status == kCCSuccess ? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_FAILED;
#else
            EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
            if (!ctx) return SOLAR_OS_NATIVE_ERROR_FAILED;
            const EVP_CIPHER *cipher = EVP_aes_256_cbc();
            int ok = EVP_CipherInit_ex(ctx, cipher, nullptr, key, iv, encrypt ? 1 : 0);
                        /* Raw CBC, no padding — same contract as the Apple branch. */
            ok = ok == 1 && EVP_CIPHER_CTX_set_padding(ctx, 0) == 1;
            int out_size = 0;
            ok = ok == 1 && EVP_CipherUpdate(ctx, out, &out_size, in, static_cast<int>(length)) == 1;
            int final_size = 0;
            ok = ok == 1 &&
                EVP_CipherFinal_ex(ctx, out + out_size, &final_size) == 1;
            EVP_CIPHER_CTX_free(ctx);
            return ok == 1 ? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_FAILED;
#endif
        };
        api.hmac_open = [](uint32_t type, const void *key, size_t key_size,
            solar_os_native_handle_t *handle) -> int {
            (void)type;
            for (size_t slot = 0; slot < 16; ++slot) {
                if (!states[slot].used) {
                    states[slot] = HashState{};
                    states[slot].used = true;
                    states[slot].hmac_key.assign(static_cast<const uint8_t *>(key),
                        static_cast<const uint8_t *>(key) + key_size);
                    states[slot].hash.reset();
                    states[slot].hash.update(padded_key(static_cast<const uint8_t *>(key), key_size, 0x36).data(), 64);
                    *handle = static_cast<solar_os_native_handle_t>(slot + 1);
                    return SOLAR_OS_NATIVE_OK;
                }
            }
            return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
        };
        api.hmac_update = [](solar_os_native_handle_t handle, const void *bytes, size_t size) -> int {
            HashState *state = state_for(handle);
            if (!state) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
            state->hash.update(static_cast<const uint8_t *>(bytes), size);
            return SOLAR_OS_NATIVE_OK;
        };
        api.hmac_finish = [](solar_os_native_handle_t handle, uint8_t *digest, size_t capacity) -> int {
            HashState *state = state_for(handle);
            if (!state) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
            Rrcp::Bytes inner_digest(Rrcp::SHA256_DIGEST_SIZE, 0);
            state->hash.finish(inner_digest.data());
            Rrcp::Bytes outer;
            outer.assign(state->hmac_key.data(), state->hmac_key.data() + state->hmac_key.size());
            const Rrcp::Bytes mac = hmac_sha256(outer.data(), outer.size(),
                inner_digest.data(), inner_digest.size());
            memcpy(digest, mac.data(), capacity < mac.size() ? capacity : mac.size());
            state->used = false;
            return SOLAR_OS_NATIVE_OK;
        };
        return api;
    }();
    return &crypto;
}

void reticulum_log_time(char *buffer, size_t capacity)
{
    snprintf(buffer, capacity, "test-clock");
}

esp_err_t solar_os_reticulum_random_reseed(void)
{
    return ESP_OK;
}

}  // extern "C" 
