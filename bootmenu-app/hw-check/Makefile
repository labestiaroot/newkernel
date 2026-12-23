ifeq ($(origin CC),default)
CC := $(CROSS_COMPILE)gcc
endif
BUILD_DIR ?= ../../work/build-hw-check

CFLAGS ?= -O2
ALL_CFLAGS := -std=c99 -Wall -Wextra -Werror $(CFLAGS)

BIN := $(BUILD_DIR)/hw-check

.PHONY: all clean

all: $(BIN)

$(BIN): hw-check.c font.h ../../initramfs/djs_panel.h
	mkdir -p $(BUILD_DIR)
	$(CC) $(ALL_CFLAGS) -static $< -o $@ -lm -lpthread

clean:
	rm -f $(BIN)
