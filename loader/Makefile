.PHONY: all clean

all:
	sh "$(CURDIR)/build-loader.sh"

clean:
	rm -f "$(CURDIR)/../out/kexec_ram.ko"
	rm -f "$(CURDIR)/../work/build-kexec-ram/"*.o \
	      "$(CURDIR)/../work/build-kexec-ram/"*.ko \
	      "$(CURDIR)/../work/build-kexec-ram/"*.mod.c \
	      "$(CURDIR)/../work/build-kexec-ram/"*.c \
	      "$(CURDIR)/../work/build-kexec-ram/"*.h \
	      "$(CURDIR)/../work/build-kexec-ram/"*.S \
	      "$(CURDIR)/../work/build-kexec-ram/Kbuild" \
	      "$(CURDIR)/../work/build-kexec-ram/modules.order" \
	      "$(CURDIR)/../work/build-kexec-ram/Module.symvers"
