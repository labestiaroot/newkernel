ifeq ($(origin CC),default)
CC := $(CROSS_COMPILE)gcc
endif
BUILD_DIR ?= ../../work/build-diag

CFLAGS ?= -O2
ALL_CFLAGS := -std=c99 -Wall -Wextra -Werror $(CFLAGS)

BIN  := $(BUILD_DIR)/sp16-fb-postcode
OBJS := $(BUILD_DIR)/fb_postcode.o $(BUILD_DIR)/sp16-fb-postcode.o

.PHONY: all clean

all: $(BIN)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/fb_postcode.o: fb_postcode.c fb_postcode.h | $(BUILD_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(BUILD_DIR)/sp16-fb-postcode.o: sp16-fb-postcode.c fb_postcode.h | $(BUILD_DIR)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

$(BIN): $(OBJS)
	$(CC) $(ALL_CFLAGS) $(OBJS) -o $@

clean:
	rm -f $(OBJS) $(BIN)
