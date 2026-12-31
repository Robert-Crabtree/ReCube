# The environment for building and testing gcbuilder: the tools, and the libraries of the handheld.
#
# The handheld (Anbernic RG DS Plus, BananaOS) is aarch64 with glibc, so the program is built for aarch64-linux-gnu.
# The host stays x86_64: clang cross-compiles, and the target's headers and libraries come from the arm64 packages
# of Ubuntu, installed beside the host's own. The tests run on the host, so the image has both.
#
# Nothing is built here: build.sh, test.sh and package.sh are the steps, and they run in this image. The image is
# the environment; the steps are the process.
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

# Ubuntu keeps the arm64 packages on ports.ubuntu.com, the host's own on archive.ubuntu.com.
RUN printf '%s\n' \
      'Types: deb' \
      'URIs: http://archive.ubuntu.com/ubuntu/' \
      'Suites: noble noble-updates noble-backports' \
      'Components: main restricted universe multiverse' \
      'Architectures: amd64' \
      'Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg' \
      '' \
      'Types: deb' \
      'URIs: http://ports.ubuntu.com/ubuntu-ports/' \
      'Suites: noble noble-updates noble-backports noble-security' \
      'Components: main restricted universe multiverse' \
      'Architectures: arm64' \
      'Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg' \
      > /etc/apt/sources.list.d/ubuntu.sources

# The tools. The libstdc++ is GCC 14's, the one the recorded profile was made with: libgcc-14-dev and
# libstdc++-14-dev also bring the start-up files the linker needs.
#
# The arm64 libraries are the ones the program links against; the host's own are for the tests. qemu-user-static is
# for the check that the program starts. meson, bison, flex and the Python modules are for the graphics driver.
RUN dpkg --add-architecture arm64 \
 && apt-get update \
 && apt-get install -y --no-install-recommends \
      ca-certificates \
      git \
      patch \
      cmake \
      ninja-build \
      python3 \
      zip \
      unzip \
      tar \
      clang \
      lld \
      binutils \
      qemu-user-static \
      llvm \
      meson \
      pkg-config \
      python3-mako \
      python3-packaging \
      python3-yaml \
      bison \
      flex \
      binutils-aarch64-linux-gnu \
      libgcc-14-dev:arm64 \
      libstdc++-14-dev:arm64 \
      libc6-dev:arm64 \
      libsdl2-dev:arm64 \
      libgles2-mesa-dev:arm64 \
      zlib1g-dev:arm64 \
      libdrm-dev:arm64 \
      libsdl2-dev \
      libgles-dev \
      libgles2-mesa-dev \
      zlib1g-dev \
      python3-pil \
      xvfb \
      ffmpeg \
 && rm -rf /var/lib/apt/lists/*
