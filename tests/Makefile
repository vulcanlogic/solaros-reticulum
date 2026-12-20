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
	-isystem $(RNS) -isystem $(MBEDTLS)/include
RNS_SRCS := $(shell find $(RNS)/microReticulum -name '*.cpp' -o -name '*.c')
RNS_OBJS := $(patsubst $(RNS)/%.cpp,$(BUILD_DIR)/rns/%.o,$(filter %.cpp,$(RNS_SRCS))) \
	$(patsubst $(RNS)/%.c,$(BUILD_DIR)/rns/%.o,$(filter %.c,$(RNS_SRCS)))
HOST_CRYPTO_OBJS := $(addprefix $(BUILD_DIR)/crypto/,md.o sha256.o sha512.o aes.o platform_util.o constant_time.o)
CURVE_OBJS := $(addprefix $(BUILD_DIR)/ed25519/,fe.o ge.o keypair.o sc.o sha512.o sign.o verify.o)

TESTS := reticulum_hdlc_test reticulum_lora_frame_test lxmf_format_test lxmf_stamp_test rrcp_fs_test rrcp_command_test worker_test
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

$(BUILD_DIR)/worker_test: worker_test.c ../packages/reticulum-worker/worker.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(FIRMWARE)/include -pthread $^ -o $@

$(BUILD_DIR)/fake-include/sdkconfig.h:
	mkdir -p "$(@D)"
	printf '#pragma once\n' > "$@"

$(BUILD_DIR)/rrcp_fs_test: rrcp_fs_test.cpp $(BUILD_DIR)/fake-include/sdkconfig.h | $(BUILD_DIR)
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -I$(BUILD_DIR)/fake-include \
		-I../vendor/rrcp/cpp/src -I../vendor/dacar/cpp/src \
		-Ihost_stubs -I$(ESPINC) -I$(FIRMWARE)/include \
		-isystem $(RNS) -isystem $(MBEDTLS)/include \
		$< -o $@

$(BUILD_DIR)/rrcp_command_test: rrcp_command_test.cpp $(BUILD_DIR)/fake-include/sdkconfig.h | $(BUILD_DIR)
	mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=gnu++17 -I$(BUILD_DIR)/fake-include \
		-I../vendor/rrcp/cpp/src -I../vendor/dacar/cpp/src \
		-Ihost_stubs -I$(ESPINC) -I$(FIRMWARE)/include -I$(FIRMWARE)/src \
		-I$(FIRMWARE)/src/services -isystem $(RNS) -isystem $(MBEDTLS)/include \
		$< -o $@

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
