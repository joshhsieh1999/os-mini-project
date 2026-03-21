CC      = gcc
CFLAGS  = -std=c11 -Wall -Wextra -Werror -g -Iinclude
LDFLAGS =

# Source files
SRC_HAL    = src/hal/hal.c src/hal/hal_timer.c src/hal/hal_net.c
SRC_KERNEL = src/kernel/kernel.c src/kernel/syscall.c \
             src/kernel/process.c src/kernel/mmu.c src/kernel/vfs.c \
             src/kernel/net.c src/kernel/shell.c
SRC_LIB    = src/lib/kprintf.c
SRC_MAIN   = src/main.c
SRC_ASM    = src/hal/context_switch.S
SRCS       = $(SRC_MAIN) $(SRC_HAL) $(SRC_KERNEL) $(SRC_LIB)

BUILD_DIR = build
OBJS      = $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(SRCS)) \
            $(patsubst src/%.S,$(BUILD_DIR)/%.o,$(SRC_ASM))
TARGET    = $(BUILD_DIR)/zenos

# Test files
TEST_SRCS   = tests/test_main.c tests/test_hal.c tests/test_syscall.c \
              tests/test_process.c tests/test_mmu.c tests/test_vfs.c \
              tests/test_net.c
TEST_OBJS   = $(filter-out $(BUILD_DIR)/main.o,$(OBJS))
TEST_TARGET = $(BUILD_DIR)/zenos_tests

.PHONY: all clean test valgrind

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

$(BUILD_DIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/%.o: src/%.S
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -rf $(BUILD_DIR)

test: $(TEST_TARGET)
	./$(TEST_TARGET)

$(TEST_TARGET): $(TEST_OBJS) $(TEST_SRCS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $(TEST_SRCS) $(TEST_OBJS)

valgrind: $(TEST_TARGET)
	valgrind --leak-check=full --error-exitcode=1 ./$(TEST_TARGET)
