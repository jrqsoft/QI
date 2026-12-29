CC      ?= cc
CFLAGS  ?= -std=c11 -D_GNU_SOURCE -O3 -fomit-frame-pointer -Wall -Wextra -Werror -pthread
LDFLAGS ?= -pthread -lm

BUILD_DIR := build

LIB_SRCS := src/qi_prompt.c src/qi_tdb.c src/qi_audio_hook.c src/qi_vault.c
LIB_OBJS := $(BUILD_DIR)/qi_prompt.o $(BUILD_DIR)/qi_tdb.o $(BUILD_DIR)/qi_audio_hook.o $(BUILD_DIR)/qi_vault.o

.PHONY: all test bench clean

all: $(BUILD_DIR)/qi $(BUILD_DIR)/gguf2tdb $(BUILD_DIR)/qi_test $(BUILD_DIR)/qi_bench

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/qi_prompt.o: src/qi_prompt.c src/qi_prompt.h src/qi_bare_metal.h src/bare_metal_regs.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c src/qi_prompt.c -o $@

$(BUILD_DIR)/qi_tdb.o: src/qi_tdb.c src/qi_tdb.h src/qi_prompt.h src/qi_bare_metal.h src/bare_metal_regs.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c src/qi_tdb.c -o $@

$(BUILD_DIR)/qi_audio_hook.o: src/qi_audio_hook.c src/qi_audio_hook.h src/bare_metal_regs.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c src/qi_audio_hook.c -o $@

$(BUILD_DIR)/qi_vault.o: src/qi_vault.c src/qi_vault.h src/qi_tdb.h src/qi_prompt.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c src/qi_vault.c -o $@

$(BUILD_DIR)/qi: $(LIB_OBJS) src/qi_cli.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(LIB_OBJS) src/qi_cli.c -o $@ $(LDFLAGS)

$(BUILD_DIR)/gguf2tdb: $(LIB_OBJS) tools/gguf2tdb.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(LIB_OBJS) tools/gguf2tdb.c -o $@ $(LDFLAGS)

$(BUILD_DIR)/qi_test: $(LIB_OBJS) tests/qi_test.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(LIB_OBJS) tests/qi_test.c -o $@ $(LDFLAGS)

$(BUILD_DIR)/qi_bench: $(LIB_OBJS) bench/qi_bench.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(LIB_OBJS) bench/qi_bench.c -o $@ $(LDFLAGS)

test: $(BUILD_DIR)/qi_test $(BUILD_DIR)/gguf2tdb $(BUILD_DIR)/qi
	./$(BUILD_DIR)/qi_test

bench: $(BUILD_DIR)/qi_bench
	./$(BUILD_DIR)/qi_bench

clean:
	rm -rf $(BUILD_DIR)
