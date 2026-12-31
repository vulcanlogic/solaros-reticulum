#include "Hashes.h"

#if defined(SOLAR_OS_RETICULUM_NATIVE_CRYPTO)
#include "reticulum_crypto.h"
#include "reticulum_host.h"
#else
#include <mbedtls/sha256.h>
#include <mbedtls/sha512.h>
#endif

#include <stdexcept>

using namespace RNS;

const Bytes RNS::Cryptography::sha256(const Bytes& data) {
	Bytes hash;
#if defined(SOLAR_OS_RETICULUM_NATIVE_CRYPTO)
	const int result = reticulum_crypto()->hash_once(data.data(), data.size(), hash.writable(32));
#else
	const int result = mbedtls_sha256(data.data(), data.size(), hash.writable(32), 0);
#endif
	if (result != 0) {
		throw std::runtime_error("SHA-256 failed");
	}
	return hash;
}

const Bytes RNS::Cryptography::sha512(const Bytes& data) {
	Bytes hash;
#if defined(SOLAR_OS_RETICULUM_NATIVE_CRYPTO)
	const int result = reticulum_crypto()->sha512(data.data(), data.size(), hash.writable(64));
#else
	const int result = mbedtls_sha512(data.data(), data.size(), hash.writable(64), 0);
#endif
	if (result != 0) {
		throw std::runtime_error("SHA-512 failed");
	}
	return hash;
}

#if defined(SOLAR_OS_RETICULUM_NATIVE_CRYPTO)

struct RNS::Cryptography::SHA256Prefix::State {
	State() {
		reticulum_sha256_init(&prefix);
		reticulum_sha256_init(&trial);
	}
	~State() {
		reticulum_sha256_free(&trial);
		reticulum_sha256_free(&prefix);
	}
	reticulum_sha256_t prefix;
	reticulum_sha256_t trial;
};

RNS::Cryptography::SHA256Prefix::SHA256Prefix(const Bytes& prefix) : _state(new State()) {
	if (reticulum_sha256_start(&_state->prefix) != ESP_OK ||
		reticulum_sha256_update(&_state->prefix, prefix.data(), prefix.size()) != ESP_OK) {
		throw std::runtime_error("SHA-256 failed");
	}
}

void RNS::Cryptography::SHA256Prefix::digest(const uint8_t* suffix, size_t size, uint8_t hash[32]) {
	if (reticulum_sha256_clone(&_state->trial, &_state->prefix) != ESP_OK ||
		reticulum_sha256_update(&_state->trial, suffix, size) != ESP_OK ||
		reticulum_sha256_finish(&_state->trial, hash) != ESP_OK) {
		throw std::runtime_error("SHA-256 failed");
	}
}

#else

struct RNS::Cryptography::SHA256Prefix::State {
	State() {
		mbedtls_sha256_init(&prefix);
		mbedtls_sha256_init(&trial);
	}
	~State() {
		mbedtls_sha256_free(&trial);
		mbedtls_sha256_free(&prefix);
	}
	mbedtls_sha256_context prefix;
	mbedtls_sha256_context trial;
};

RNS::Cryptography::SHA256Prefix::SHA256Prefix(const Bytes& prefix) : _state(new State()) {
	if (mbedtls_sha256_starts(&_state->prefix, 0) != 0 ||
		mbedtls_sha256_update(&_state->prefix, prefix.data(), prefix.size()) != 0) {
		throw std::runtime_error("SHA-256 failed");
	}
}

void RNS::Cryptography::SHA256Prefix::digest(const uint8_t* suffix, size_t size, uint8_t hash[32]) {
	mbedtls_sha256_clone(&_state->trial, &_state->prefix);
	if (mbedtls_sha256_update(&_state->trial, suffix, size) != 0 ||
		mbedtls_sha256_finish(&_state->trial, hash) != 0) {
		throw std::runtime_error("SHA-256 failed");
	}
}

#endif

RNS::Cryptography::SHA256Prefix::~SHA256Prefix() = default;
