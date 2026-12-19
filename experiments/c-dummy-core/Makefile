# Makefile for experiments/c-dummy-core (ISO C11 stdlib only, links -lm)

CC      ?= gcc
CFLAGS  := -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -Wshadow \
           -Wconversion -Wsign-conversion -Wstrict-prototypes -Iinclude
LDFLAGS := -lm

ASAN_FLAGS := -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer

BUILD_DIR := build
LIB_SRCS  := \
	src/dcp_util.c \
	src/dcp_crypto.c \
	src/dcp_json.c \
	src/dcp_color.c \
	src/dcp_headers.c \
	src/dcp_imf.c \
	src/dcp_qr.c \
	src/dcp_securejoin.c \
	src/dcp_keyupdate.c \
	src/dcp_transport.c \
	src/dcp_messaging.c \
	src/dcp_account.c \
	src/dcp_extensions.c \
	src/dcp_core.c

TEST_SRCS := \
	tests/test_main.c \
	tests/test_foundation.c \
	tests/test_imf_sec.c \
	tests/test_transport.c \
	tests/test_messaging.c \
	tests/test_acct_ext.c \
	tests/test_e2e.c

LIB_OBJS  := $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(LIB_SRCS))
CLI_BIN      := $(BUILD_DIR)/dcp_dummy_cli
TEST_BIN     := $(BUILD_DIR)/dcp_tests
ASAN_BIN     := $(BUILD_DIR)/dcp_tests_asan
RPC_BIN      := $(BUILD_DIR)/dcp_rpc_server
PGP_TEST_BIN := $(BUILD_DIR)/dcp_openpgp_tests

REAL_CFLAGS  := -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -Wshadow -Iinclude
REAL_LDFLAGS := -lssl -lcrypto -lz -lm
REAL_SRCS    := src/dcp_openpgp.c src/dcp_net.c src/dcp_jsonrpc.c

.PHONY: all cli test test-asan rpc test-openpgp clean

all: $(CLI_BIN) $(TEST_BIN)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: src/%.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(CLI_BIN): $(LIB_OBJS) src/main_cli.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(LIB_OBJS) src/main_cli.c -o $@ $(LDFLAGS)

$(TEST_BIN): $(LIB_OBJS) $(TEST_SRCS) tests/test_framework.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -Itests $(LIB_OBJS) $(TEST_SRCS) -o $@ $(LDFLAGS)

$(RPC_BIN): $(LIB_OBJS) $(REAL_SRCS) src/main_rpc.c | $(BUILD_DIR)
	$(CC) $(REAL_CFLAGS) $(LIB_OBJS) $(REAL_SRCS) src/main_rpc.c -o $@ $(REAL_LDFLAGS)

$(PGP_TEST_BIN): $(LIB_OBJS) src/dcp_openpgp.c tests/test_openpgp.c tests/test_framework.h | $(BUILD_DIR)
	$(CC) $(REAL_CFLAGS) -Itests $(LIB_OBJS) src/dcp_openpgp.c tests/test_openpgp.c -o $@ $(REAL_LDFLAGS)

cli: $(CLI_BIN)

rpc: $(RPC_BIN)

test-openpgp: $(PGP_TEST_BIN)
	./$(PGP_TEST_BIN)

test: $(TEST_BIN)
	./$(TEST_BIN)

test-asan: $(LIB_SRCS) $(TEST_SRCS) tests/test_framework.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(ASAN_FLAGS) -Itests $(LIB_SRCS) $(TEST_SRCS) -o $(ASAN_BIN) $(LDFLAGS)
	./$(ASAN_BIN)

clean:
	rm -rf $(BUILD_DIR)
