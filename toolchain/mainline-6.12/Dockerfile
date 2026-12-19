# Cross-compilation and QEMU smoke-test environment for mainline Linux 6.12.y (i.MX6Q TORAIZ SP-16).
# Builds imx_v7_defconfig + sp16.config + appended DTB (imx6q-toraiz-sp16.dtb) and runs QEMU vexpress/sabrelite checks.

FROM debian:bookworm-slim@sha256:e67eeead736ff7bbe258ef088bff683635c561b1fcfefad0806c1df4ab49ce0e

ENV DEBIAN_FRONTEND=noninteractive \
    ARCH=arm \
    CROSS_COMPILE=arm-linux-gnueabihf-

RUN apt-get update && apt-get install -y --no-install-recommends \
      bc \
      binutils-arm-linux-gnueabi \
      binutils-arm-linux-gnueabihf \
      bison \
      busybox-static \
      ca-certificates \
      ccache \
      clang \
      cpio \
      curl \
      device-tree-compiler \
      dwarves \
      file \
      flex \
      gcc \
      gcc-arm-linux-gnueabi \
      gcc-arm-linux-gnueabihf \
      git \
      kmod \
      libc6-dev \
      libc6-dev-armhf-cross \
      libelf-dev \
      libssl-dev \
      linux-libc-dev-armhf-cross \
      lzop \
      make \
      patch \
      python3 \
      qemu-system-arm \
      u-boot-tools \
      xz-utils \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace
