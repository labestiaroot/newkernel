CROSS_COMPILE ?= arm-linux-gnueabi-
ifeq ($(strip $(CROSS_COMPILE)),)
override CROSS_COMPILE := arm-linux-gnueabi-
endif

CC      := $(CROSS_COMPILE)gcc
OBJCOPY := $(CROSS_COMPILE)objcopy
READELF := $(CROSS_COMPILE)readelf
OBJDUMP := $(CROSS_COMPILE)objdump

BUILD_DIR ?= ../work/build-stub
OBJ       := $(BUILD_DIR)/kexec_trampoline.o
BIN       := $(BUILD_DIR)/kexec_trampoline.bin
MAX_BYTES := 4096

ASFLAGS := -march=armv7-a -msoft-float -mabi=aapcs-linux -D__ASSEMBLY__ -Wall -Wextra -Werror

.PHONY: all clean verify

all: $(BIN) verify

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(OBJ): kexec_trampoline.S kexec_trampoline_abi.h | $(BUILD_DIR)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BIN): $(OBJ)
	$(OBJCOPY) -O binary -j .text $< $@

verify: $(OBJ) $(BIN)
	@sz=$$(wc -c < $(BIN)); \
	echo "stub .text size: $${sz} bytes (max: $(MAX_BYTES))"; \
	if [ "$${sz}" -eq 0 ] || [ "$${sz}" -gt "$(MAX_BYTES)" ]; then \
		echo "ERROR: stub .text size ($${sz} B) exceeds $(MAX_BYTES) B limit" >&2; \
		exit 1; \
	fi

clean:
	rm -rf $(BUILD_DIR)
