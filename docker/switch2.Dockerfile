# Switch 2 (kaiHEN) build environment for PortZone: devkitPro's Switch image plus the Switch 2 devkit (libounce,
# OunceVK's EGL/OpenGL ES, libkaihen) from the [ounce] pacman repository, installed by ounce-devkit's install.sh.
# The same steps as ounce-devkit's own Dockerfile (https://github.com/ouncebrew/ounce-devkit), with install.sh taken
# from a pinned commit. Used by scripts/build.sh switch2. switch-curl, switch-zlib and switch-mbedtls come from the
# base image (Switch 1 portlibs that only use the C library and libnx work unchanged on Switch 2).
FROM docker.io/devkitpro/devkita64:20260219

# ounce-devkit 2026-11-27 ("Update devkitA64 to r30 (GCC 16) in the image"). install.sh installs the [ounce]
# repository's current packages; `dkp-pacman -Q libounce ouncevk libkaihen` in the image shows which.
ARG OUNCE_DEVKIT_COMMIT=707bcc9f2ce4042bd34eff03b6d3f7eb2670aa2b
ARG OUNCE_INSTALL_SHA256=802206c5436ff768344680d119a3e7df2318efcc86680772a98e2f770be8b922

# libounce's C++ library is built with the devkitA64 that devkitPro's repository serves now (r30), newer than the
# image's: programs must be built with at least that one.
RUN dkp-pacman -Sy --noconfirm devkitA64 && \
    /opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc --version | head -n 1

RUN apt-get update && \
    apt-get install -y --no-install-recommends glslang-tools curl ca-certificates && \
    rm -rf /var/lib/apt/lists/*

RUN curl -fsSL -o /tmp/install.sh \
      "https://raw.githubusercontent.com/ouncebrew/ounce-devkit/${OUNCE_DEVKIT_COMMIT}/install.sh" && \
    echo "${OUNCE_INSTALL_SHA256}  /tmp/install.sh" | sha256sum -c - && \
    sh /tmp/install.sh && rm /tmp/install.sh && \
    test -f /opt/devkitpro/libounce/cmake/Switch2.cmake && \
    test -f /opt/devkitpro/portlibs/switch2/lib/libEGL.a && \
    test -f /opt/devkitpro/portlibs/switch/lib/libcurl.a
