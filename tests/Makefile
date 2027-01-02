FIRMWARE ?= ../../solar_os
BUILD_DIR ?= ../build/host-tests
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror
CPPFLAGS += -I../include -I../engine
HOST := $(FIRMWARE)/tests/host
MBEDTLS ?= $(HOME)/.platformio/packages/framework-espidf/components/mbedtls/mbedtls
RNS := ../vendor/microreticulum
ESPINC ?= $(HOME)/.platformio/packages/framework-espidf/components/esp_common/include
RNS_DEFS := -D_GNU_SOURCE -DUSTORE_USE_UNIVERSALFS=1 -DRNS_USE_FS=1 -DRNS_LOG_LEVEL=4 \
	-DRNS_PERSIST_PATHS=0 -DRNS_PERSIST_KNOWN_DESTINATIONS=0 -DRNS_PERSIST_HASHLIST=0 \
	-DRNS_RESOURCE_MAX_TRANSFER_SIZE=131072 '-DMBEDTLS_CONFIG_FILE="rns_mbedtls_config.h"'
RNS_INC := -include host_stubs/host_compat.h -Ihost_stubs -I$(HOST) -I../vendor/crypto \
	-I$(FIRMWARE)/src/services -I$(FIRMWARE)/src -I$(FIRMWARE)/include \
	-isystem $(RNS) -isystem $(MBEDTLS)/include -isystem $(MBEDTLS)/tf-psa-crypto/include -isystem $(MBEDTLS)/tf-psa-crypto/drivers/builtin/include
RNS_SRCS := $(shell find $(RNS)/microReticulum -name '*.cpp' -o -name '*.c')
RNS_OBJS := $(patsubst $(RNS)/%.cpp,$(BUILD_DIR)/rns/%.o,$(filter %.cpp,$(RNS_SRCS))) \
	$(patsubst $(RNS)/%.c,$(BUILD_DIR)/rns/%.o,$(filter %.c,$(RNS_SRCS)))
HOST_CRYPTO_OBJS := $(addprefix $(BUILD_DIR)/crypto/,md.o sha256.o sha512.o aes.o platform_util.o constant_time.o)
CURVE_OBJS := $(addprefix $(BUILD_DIR)/ed25519/,fe.o ge.o keypair.o sc.o sha512.o sign.o verify.o)

TESTS := reticulum_hdlc_test reticulum_lora_frame_test lxmf_format_test lxmf_stamp_test rrcp_fs_test rrcp_sync_test rrcp-sneakernet-test rrcp-grant-test rrcp_command_test worker_test
ifneq ($(wildcard $(MBEDTLS)/library/sha256.c),)
TESTS += lxmf_sync_test
endif

.PHONY: test
test: $(addprefix $(BUILD_DIR)/,$(TESTS))
	@set -e; for test in $^; do "$$test"; done

$(BUILD_DIR):
	mkdir -p "$@"

$(BUILD_DIR)/reticulum_hdlc_test: reticulum_hdlc_test.c ../engine/solar_os_reticulum_hdlc.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@

$(BUILD_DIR)/reticulum_lora_frame_test: reticulum_lora_frame_test.c ../engine/solar_os_reticulum_lora_frame.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@

$(BUILD_DIR)/lxmf_format_test: lxmf_format_test.c ../engine/solar_os_lxmf_format.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@

$(BUILD_DIR)/lxmf_stamp_test: lxmf_stamp_test.c ../engine/solar_os_lxmf_stamp.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(HOST)/model_bundle_stubs -I$(HOST) -I$(FIRMWARE)/src/services $^ -lcrypto -o $@

$(BUILD_DIR)/solar_fs_stub-worker.o: solar_fs_stub.cpp solar_fs_stub.h $(BUILD_DIR)/fake-include/sdkconfig.h | $(BUILD_DIR)
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -w -Ihost_stubs -I$(BUILD_DIR)/fake-include -I$(ESPINC) -I$(FIRMWARE)/include -c $< -o $@

$(BUILD_DIR)/worker_test: worker_test.c ../packages/reticulum-worker/worker.c $(BUILD_DIR)/solar_fs_stub-worker.o | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CFLAGS) -I$(FIRMWARE)/include -pthread -x c worker_test.c ../packages/reticulum-worker/worker.c -x none $(BUILD_DIR)/solar_fs_stub-worker.o -o $@

$(BUILD_DIR)/fake-include/sdkconfig.h:
	mkdir -p "$(@D)"
	printf '#pragma once\n' > "$@"

$(BUILD_DIR)/rrcp_fs_test: rrcp_fs_test.cpp $(BUILD_DIR)/fake-include/sdkconfig.h | $(BUILD_DIR)
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -I$(BUILD_DIR)/fake-include \
		-I../vendor/rrcp/cpp/src -I../vendor/dacar/cpp/src -I../vendor/crypto \
		-Ihost_stubs -I$(ESPINC) -I$(FIRMWARE)/include -I$(FIRMWARE)/src/vendor \
		'-DMBEDTLS_CONFIG_FILE="rns_mbedtls_config.h"' -Ihost_stubs \
		-isystem $(RNS) -isystem $(MBEDTLS)/include -isystem $(MBEDTLS)/tf-psa-crypto/include -isystem $(MBEDTLS)/tf-psa-crypto/drivers/builtin/include \
		$< -o $@

$(BUILD_DIR)/rrcp_command_test: rrcp_command_test.cpp $(BUILD_DIR)/fake-include/sdkconfig.h | $(BUILD_DIR)
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -I$(BUILD_DIR)/fake-include \
		-I../vendor/rrcp/cpp/src -I../vendor/dacar/cpp/src -I../vendor/crypto \
		-Ihost_stubs -I$(ESPINC) -I$(FIRMWARE)/include -I$(FIRMWARE)/src/vendor \
		'-DMBEDTLS_CONFIG_FILE="rns_mbedtls_config.h"' -Ihost_stubs -I$(FIRMWARE)/src \
		-I$(FIRMWARE)/src/services -isystem $(RNS) -isystem $(MBEDTLS)/include -isystem $(MBEDTLS)/tf-psa-crypto/include -isystem $(MBEDTLS)/tf-psa-crypto/drivers/builtin/include \
		$< -o $@

# The full vendored microReticulum for the sync test, compiled with the
# sync-test include set (no host_compat force-include, which is
# Linux-shaped); missing libc shims live in solar_test_platform.cpp.
RNSYNC_SRCS := $(shell find ../vendor/microreticulum/microReticulum \( -name '*.cpp' -o -name '*.c' \))
RNSYNC_OBJS := $(patsubst ../vendor/microreticulum/%.cpp,$(BUILD_DIR)/rnsync/%.o,$(filter %.cpp,$(RNSYNC_SRCS))) \
	$(patsubst ../vendor/microreticulum/%.c,$(BUILD_DIR)/rnsync/%.o,$(filter %.c,$(RNSYNC_SRCS)))

$(BUILD_DIR)/rnsync/%.o: ../vendor/microreticulum/%.cpp
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -w -D_GNU_SOURCE $(RRCP_TEST_DEFS) '-DMBEDTLS_CONFIG_FILE="rns_mbedtls_config.h"' $(RRCP_TEST_INC) -c $< -o $@

$(BUILD_DIR)/rnsync/%.o: ../vendor/microreticulum/%.c
	mkdir -p "$(@D)"
	$(CC) $(CPPFLAGS) $(CFLAGS) -w -D_GNU_SOURCE $(RRCP_TEST_DEFS) $(RRCP_TEST_INC) -c $< -o $@

# The RRCP sync integration: the vendored spool/dispatcher/sync engine and
# Dacar core linked with the SolarOS filesystem seam. Node/Transport stay
# out of the pulled-in set (their RNS::Link symbols are not referenced).
# The daemon shell (Node, Transport, Paper, Sneakernet, Provisioning) pulls
# RNS::Destination/Link symbols the test does not exercise; the sync, spool,
# dispatcher, auth and codec stack compiles and links standalone.
RRCP_LIB_SRCS := $(shell find ../vendor/rrcp/cpp/src -name '*.cpp' ! -name 'main.cpp' \
	! -name 'Node.cpp' ! -name 'Transport.cpp' ! -name 'Provisioning.cpp' \
	! -name 'PosixFs.cpp')
RRCP_LIB_OBJS := $(patsubst ../vendor/rrcp/cpp/src/%.cpp,$(BUILD_DIR)/rrcp/%.o,$(RRCP_LIB_SRCS))
DACAR_LIB_SRCS := $(shell find ../vendor/dacar/cpp/src/Dacar -name '*.cpp' \
	! -name 'PosixStore.cpp' ! -name 'RfedCompact.cpp' ! -name 'RnsChallenge.cpp')
DACAR_LIB_OBJS := $(patsubst ../vendor/dacar/cpp/src/Dacar/%.cpp,$(BUILD_DIR)/dacar/%.o,$(DACAR_LIB_SRCS))
RRCP_TEST_DEFS := -DSOLAR_OS_RETICULUM_EXTERNAL=1 -DSOLAR_OS_RETICULUM_NATIVE_CRYPTO=1 \
	'-DMBEDTLS_CONFIG_FILE="rns_mbedtls_config.h"' \
	-DUSTORE_USE_UNIVERSALFS=1 -DUSTORE_MAX_VALUE_LEN=16384 -DRNS_USE_FS=1 -DRNS_LOG_LEVEL=4 \
	-DRNS_PERSIST_PATHS=0 -DRNS_PERSIST_KNOWN_DESTINATIONS=0 -DRNS_PERSIST_HASHLIST=0 \
	-DRNS_RESOURCE_MAX_TRANSFER_SIZE=131072
RRCP_TEST_INC := -I$(BUILD_DIR)/fake-include -I../vendor/rrcp/cpp/src -I../vendor/dacar/cpp/src \
	-I../engine -I../include -I../vendor/crypto -Ihost_stubs -I$(ESPINC) -I$(FIRMWARE)/include \
	-isystem ../vendor/microreticulum -isystem $(MBEDTLS)/include -isystem $(MBEDTLS)/tf-psa-crypto/include -isystem $(MBEDTLS)/tf-psa-crypto/drivers/builtin/include

$(BUILD_DIR)/rrcp/%.o: ../vendor/rrcp/cpp/src/%.cpp
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -w $(RRCP_TEST_DEFS) $(RRCP_TEST_INC) -c $< -o $@

$(BUILD_DIR)/dacar/%.o: ../vendor/dacar/cpp/src/Dacar/%.cpp
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -w $(RRCP_TEST_DEFS) $(RRCP_TEST_INC) -c $< -o $@

# Curve objects for the rrcp sync test: same vendor/crypto sources, but
# without the host_compat force-include (which is Linux-shaped).
RRCPCURVE_OBJS := $(addprefix $(BUILD_DIR)/rrcp-curve/,fe.o ge.o keypair.o sc.o sha512.o sign.o verify.o)

$(BUILD_DIR)/rrcp-curve/%.o: ../vendor/crypto/ed25519/%.c
	mkdir -p "$(@D)"
	$(CC) $(CPPFLAGS) $(CFLAGS) -w -D_GNU_SOURCE -I../vendor/crypto -c $< -o $@

$(BUILD_DIR)/rrcp-curve/x25519.o: ../vendor/crypto/x25519/x25519.c
	mkdir -p "$(@D)"
	$(CC) $(CPPFLAGS) $(CFLAGS) -w -D_GNU_SOURCE -I../vendor/crypto -c $< -o $@

$(BUILD_DIR)/rrcp_sync_test: rrcp_sync_test.cpp $(RRCP_LIB_OBJS) $(DACAR_LIB_OBJS) \
		$(BUILD_DIR)/rrcp-fs-seam.o $(RNSYNC_OBJS) \
		$(RRCPCURVE_OBJS) $(BUILD_DIR)/rrcp-curve/x25519.o $(BUILD_DIR)/solar_test_platform.o | \
		$(BUILD_DIR) $(BUILD_DIR)/fake-include/sdkconfig.h
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -w $(RRCP_TEST_DEFS) $(RRCP_TEST_INC) \
		$^ -o $@

$(BUILD_DIR)/rrcp-grant-test: rrcp_grant_test.cpp $(RRCP_LIB_OBJS) $(DACAR_LIB_OBJS) \
		$(BUILD_DIR)/rrcp-fs-seam.o $(RNSYNC_OBJS) \
		$(RRCPCURVE_OBJS) $(BUILD_DIR)/rrcp-curve/x25519.o $(BUILD_DIR)/solar_test_platform.o | \
		$(BUILD_DIR) $(BUILD_DIR)/fake-include/sdkconfig.h
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -w $(RRCP_TEST_DEFS) $(RRCP_TEST_INC) \
		$< $(filter-out $<,$^) -o $@

$(BUILD_DIR)/rrcp-sneakernet-test: rrcp_sneakernet_test.cpp $(RRCP_LIB_OBJS) $(DACAR_LIB_OBJS) \
		$(BUILD_DIR)/rrcp-fs-seam.o $(RNSYNC_OBJS) \
		$(RRCPCURVE_OBJS) $(BUILD_DIR)/rrcp-curve/x25519.o $(BUILD_DIR)/solar_test_platform.o | \
		$(BUILD_DIR) $(BUILD_DIR)/fake-include/sdkconfig.h
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -w $(RRCP_TEST_DEFS) $(RRCP_TEST_INC) \
		$< $(filter-out $<,$^) -o $@

$(BUILD_DIR)/rrcp-fs-seam.o: ../engine/solar_os_rrcp_fs.cpp $(BUILD_DIR)/fake-include/sdkconfig.h
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -w $(RRCP_TEST_DEFS) $(RRCP_TEST_INC) -c $< -o $@

$(BUILD_DIR)/solar_test_platform.o: solar_test_platform.cpp $(BUILD_DIR)/fake-include/sdkconfig.h | $(BUILD_DIR)
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -w -D_GNU_SOURCE -Ihost_stubs -I../engine -I../vendor/rrcp/cpp/src -I$(BUILD_DIR)/fake-include -I$(ESPINC) -I$(FIRMWARE)/include -c $< -o $@

$(BUILD_DIR)/rns/%.o: $(RNS)/%.c
	mkdir -p "$(@D)"
	$(CC) $(CPPFLAGS) $(CFLAGS) -w $(RNS_DEFS) $(RNS_INC) -c $< -o $@

$(BUILD_DIR)/rns/%.o: $(RNS)/%.cpp
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -w $(RNS_DEFS) $(RNS_INC) -c $< -o $@

$(BUILD_DIR)/crypto/%.o: $(MBEDTLS)/library/%.c
	mkdir -p "$(@D)"
	$(CC) $(CFLAGS) -w $(RNS_DEFS) $(RNS_INC) -c $< -o $@

$(BUILD_DIR)/ed25519/%.o: ../vendor/crypto/ed25519/%.c
	mkdir -p "$(@D)"
	$(CC) $(CFLAGS) -w $(RNS_DEFS) $(RNS_INC) -c $< -o $@

$(BUILD_DIR)/x25519.o: ../vendor/crypto/x25519/x25519.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -w $(RNS_DEFS) $(RNS_INC) -c $< -o $@

$(BUILD_DIR)/host_platform.o: host_stubs/host_platform.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(RNS_DEFS) $(RNS_INC) -c $< -o $@

$(BUILD_DIR)/lxmf_format.o: ../engine/solar_os_lxmf_format.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/lxmf_sync_test: lxmf_sync_test.cpp $(RNS_OBJS) $(HOST_CRYPTO_OBJS) \
		$(CURVE_OBJS) $(BUILD_DIR)/x25519.o $(BUILD_DIR)/host_platform.o $(BUILD_DIR)/lxmf_format.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -Wno-deprecated-declarations \
		-DSOLAR_OS_RETICULUM_EXTERNAL=1 $(RNS_DEFS) $(RNS_INC) -pthread $^ -o $@
