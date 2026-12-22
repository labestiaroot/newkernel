ifeq ($(origin CC),default)
CC := $(CROSS_COMPILE)gcc
endif
BUILD_DIR ?= ../../work/build-panel-mute

CFLAGS ?= -O2
ALL_CFLAGS := -std=c99 -Wall -Wextra -Werror $(CFLAGS)

BIN := $(BUILD_DIR)/panel-mute

.PHONY: all clean

all: $(BIN)

$(BIN): panel-mute.c
	mkdir -p $(BUILD_DIR)
	$(CC) $(ALL_CFLAGS) -static $< -o $@

clean:
	rm -f $(BIN)
