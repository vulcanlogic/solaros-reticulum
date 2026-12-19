FIRMWARE ?= ../../solar_os
BUILD_DIR ?= ../build/host-tests
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror
CPPFLAGS += -I../include -I../engine
HOST := $(FIRMWARE)/tests/host

TESTS := reticulum_hdlc_test reticulum_lora_frame_test lxmf_format_test lxmf_stamp_test worker_test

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
