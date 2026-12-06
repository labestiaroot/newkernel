ifeq ($(origin CC),default)
CC := $(CROSS_COMPILE)gcc
endif
BUILD_DIR ?= ../../work/build-diag

CFLAGS ?= -O2
ALL_CFLAGS := -std=c99 -Wall -Wextra -Werror $(CFLAGS)

BIN  := $(BUILD_DIR)/sp16-ramoops-probe
OBJS := $(BUILD_DIR)/sp16_ramoops.o $(BUILD_DIR)/sp16-ramoops-probe.o

.PHONY: all clean

all: $(BIN)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/sp16_ramoops.o: sp16_ramoops.c sp16_ramoops.h | $(BUILD_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(BUILD_DIR)/sp16-ramoops-probe.o: sp16-ramoops-probe.c sp16_ramoops.h | $(BUILD_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(BIN): $(OBJS)
	$(CC) $(ALL_CFLAGS) $(OBJS) -o $@

clean:
	rm -f $(OBJS) $(BIN)
