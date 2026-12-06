ifeq ($(origin CC),default)
CC := $(CROSS_COMPILE)gcc
endif
BUILD_DIR ?= ../../work/build-diag

CFLAGS ?= -O2
ALL_CFLAGS := -std=c99 -Wall -Wextra -Werror $(CFLAGS)

BIN  := $(BUILD_DIR)/sp16-rt-tune
OBJS := $(BUILD_DIR)/sp16_rt_guard.o $(BUILD_DIR)/sp16-rt-tune.o

.PHONY: all clean

all: $(BIN)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/sp16_rt_guard.o: sp16_rt_guard.c sp16_rt_guard.h | $(BUILD_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(BUILD_DIR)/sp16-rt-tune.o: sp16-rt-tune.c sp16_rt_guard.h | $(BUILD_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(BIN): $(OBJS)
	$(CC) $(ALL_CFLAGS) $(OBJS) -o $@

clean:
	rm -f $(OBJS) $(BIN)
