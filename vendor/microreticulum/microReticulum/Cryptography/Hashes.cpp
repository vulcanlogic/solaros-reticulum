#include "Hashes.h"

#if defined(SOLAR_OS_RETICULUM_NATIVE_CRYPTO)
#include "reticulum_host.h"
#include "solar_os_native_client.h"
#else
#include <mbedtls/sha256.h>
#include <mbedtls/sha512.h>
#endif

#include <SHA256.h>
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

/* The stamp mining loop hashes one workblock prefix followed by many
 * 14-byte nonce suffixes. The SolarOS crypto service's SHA-256 runs on
 * the ESP32-S3 hash accelerator: the prefix state is established once
 * through hash_start/hash_update, and each candidate clones the hardware
 * context, absorbs the suffix and finishes — far faster than the
 * software hash on this class of device. */
struct RNS::Cryptography::SHA256Prefix::State {
	solar_os_native_handle_t source;
};

namespace {
const solar_os_native_crypto_api_v1_t *stamp_crypto() {
	return reticulum_crypto();
}
}

RNS::Cryptography::SHA256Prefix::SHA256Prefix(const Bytes& prefix) : _state(new State()) {
	_state->source = 0;
	const solar_os_native_crypto_api_v1_t *crypto = stamp_crypto();
	if (!crypto || crypto->hash_create(&_state->source) != 0) {
		_state->source = 0;
		throw std::runtime_error("SHA256Prefix: hash context could not be created");
	}
	if (crypto->hash_start(_state->source) != 0 ||
		crypto->hash_update(_state->source, prefix.data(), prefix.size()) != 0) {
		crypto->close(_state->source);
		_state->source = 0;
		throw std::runtime_error("SHA256Prefix: hash prefix could not be absorbed");
	}
}

RNS::Cryptography::SHA256Prefix::~SHA256Prefix() {
	if (_state->source) {
		stamp_crypto()->close(_state->source);
		_state->source = 0;
	}
}

void RNS::Cryptography::SHA256Prefix::digest(const uint8_t* suffix, size_t size, uint8_t hash[32]) {
	const solar_os_native_crypto_api_v1_t *crypto = stamp_crypto();
	solar_os_native_handle_t trial = 0;
	if (crypto->hash_create(&trial) != 0) throw std::runtime_error("SHA256Prefix: trial hash could not be created");
	if (crypto->hash_clone(trial, _state->source) != 0 ||
		crypto->hash_update(trial, suffix, size) != 0 ||
		crypto->hash_finish(trial, hash) != 0) {
		crypto->close(trial);
		throw std::runtime_error("SHA256Prefix: trial hash failed");
	}
	crypto->close(trial);
}
