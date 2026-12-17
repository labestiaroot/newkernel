ifeq ($(origin CC),default)
CC := $(CROSS_COMPILE)gcc
endif
BUILD_DIR ?= ../../work/build-diag

CFLAGS ?= -O2
ALL_CFLAGS := -std=c99 -Wall -Wextra -Werror $(CFLAGS)

BIN_RT  := $(BUILD_DIR)/sp16-rt-tune
BIN_DSF := $(BUILD_DIR)/sp16-dsf-probe
BINS    := $(BIN_RT) $(BIN_DSF)

OBJS_RT  := $(BUILD_DIR)/sp16_rt_guard.o $(BUILD_DIR)/sp16-rt-tune.o
OBJS_DSF := $(BUILD_DIR)/sp16_rt_guard.o $(BUILD_DIR)/sp16-dsf-probe.o
ALL_OBJS := $(BUILD_DIR)/sp16_rt_guard.o $(BUILD_DIR)/sp16-rt-tune.o $(BUILD_DIR)/sp16-dsf-probe.o

.PHONY: all clean

all: $(BINS)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/sp16_rt_guard.o: sp16_rt_guard.c sp16_rt_guard.h | $(BUILD_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(BUILD_DIR)/sp16-rt-tune.o: sp16-rt-tune.c sp16_rt_guard.h | $(BUILD_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(BUILD_DIR)/sp16-dsf-probe.o: sp16-dsf-probe.c sp16_rt_guard.h | $(BUILD_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(BIN_RT): $(OBJS_RT)
	$(CC) $(ALL_CFLAGS) $(OBJS_RT) -o $@

$(BIN_DSF): $(OBJS_DSF)
	$(CC) $(ALL_CFLAGS) $(OBJS_DSF) -o $@

clean:
	rm -f $(ALL_OBJS) $(BINS)
