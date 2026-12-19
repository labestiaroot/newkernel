# Cross-compilation environment for stock 3.0.101 (imx_3.0.101_4.1.1) out-of-tree modules (kexec_ram.ko).
# Produces ARMv7 EABI soft-float (armel) objects matching vermagic:
#   3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7

FROM debian:bookworm-slim@sha256:e67eeead736ff7bbe258ef088bff683635c561b1fcfefad0806c1df4ab49ce0e

ENV DEBIAN_FRONTEND=noninteractive \
    ARCH=arm \
    CROSS_COMPILE=arm-linux-gnueabi-

RUN apt-get update && apt-get install -y --no-install-recommends \
      bc \
      binutils-arm-linux-gnueabi \
      bison \
      ca-certificates \
      cpio \
      curl \
      file \
      flex \
      gcc \
      gcc-arm-linux-gnueabi \
      git \
      kmod \
      libc6-dev \
      libelf-dev \
      libssl-dev \
      make \
      patch \
      python3 \
      u-boot-tools \
      xz-utils \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace
