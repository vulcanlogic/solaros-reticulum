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
 * 14-byte nonce suffixes. The software SHA-256 (the vendored Crypto
 * classes) keeps that off the SolarOS crypto service: five service
 * calls per candidate would dominate each round and starve the mining
 * below the stamp timeouts. The prefix is hashed once, so each
 * candidate costs one suffix block. */
struct RNS::Cryptography::SHA256Prefix::State {
	SHA256 prefix;
	SHA256 trial;
};

RNS::Cryptography::SHA256Prefix::SHA256Prefix(const Bytes& prefix) : _state(new State()) {
	_state->prefix.update(prefix.data(), prefix.size());
}

RNS::Cryptography::SHA256Prefix::~SHA256Prefix() = default;

void RNS::Cryptography::SHA256Prefix::digest(const uint8_t* suffix, size_t size, uint8_t hash[32]) {
	_state->trial = _state->prefix;
	_state->trial.update(suffix, size);
	_state->trial.finalize(hash, 32);
}
