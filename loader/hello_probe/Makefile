obj-m += hello_probe.o

KDIR ?= ../../work/linux-3.0.101
ARCH ?= arm
CROSS_COMPILE ?= arm-linux-gnueabi-

.PHONY: all clean

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) clean
