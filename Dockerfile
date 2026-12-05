# syntax=docker/dockerfile:1.7
# Build toolchain for the firmware: Simplicity SDK 2025.6.3, slc-cli, Arm GNU
# Toolchain 12.2.rel1 and ZAP 2025.06.09. Build with --platform linux/amd64.
#
# slc-cli is behind a Silicon Labs login, so download slc_cli_linux.zip yourself
# and put it in dl/ before building. Everything else is fetched and checksummed.

ARG BASE=eclipse-temurin:21-jre-jammy@sha256:9e5b452b9c76fa3d7bc9b641e628ac017c100159545afc1edaba3e4787480c05

FROM ${BASE} AS fetch
RUN apt-get update && apt-get install -y --no-install-recommends unzip xz-utils \
 && rm -rf /var/lib/apt/lists/*
ADD --checksum=sha256:84be93d0f9e96a15addd490b6e237f588c641c8afdf90e7610a628007fc96867 \
    https://developer.arm.com/-/media/Files/downloads/gnu/12.2.rel1/binrel/arm-gnu-toolchain-12.2.rel1-x86_64-arm-none-eabi.tar.xz /dl/arm-gcc.tar.xz
ADD --checksum=sha256:c7cf5c002e26f6561fbbd392b9c6e159c607f77d92cbb55abad0ff7b0ff4cbf8 \
    https://github.com/SiliconLabs/simplicity_sdk/releases/download/v2025.6.3/simplicity-sdk.zip /dl/simplicity-sdk.zip
ADD --checksum=sha256:2a2ba7d107b94873bcf420f4852cfa2e731cfb72a9545225d46e6d2493afb5ad \
    https://github.com/project-chip/zap/releases/download/v2025.06.09/zap-linux-x64.zip /dl/zap-linux-x64.zip
COPY dl/slc_cli_linux.zip /dl/
# unzip exits 1 on harmless warnings in these archives, so accept 0 or 1.
RUN mkdir -p /opt/arm-gcc /opt/simplicity_sdk /opt/zap \
 && tar -C /opt/arm-gcc --strip-components=1 -xf /dl/arm-gcc.tar.xz \
 && rm -rf /opt/arm-gcc/share/doc /opt/arm-gcc/share/info /opt/arm-gcc/share/man /opt/arm-gcc/bin/arm-none-eabi-gdb* \
 && (unzip -q /dl/slc_cli_linux.zip -d /opt || [ $? -le 1 ]) && test -x /opt/slc_cli/slc \
 && (unzip -q /dl/simplicity-sdk.zip -d /opt/simplicity_sdk || [ $? -le 1 ]) \
 && test -d /opt/simplicity_sdk/app -a -d /opt/simplicity_sdk/platform \
 && (unzip -q /dl/zap-linux-x64.zip -d /opt/zap || [ $? -le 1 ]) && test -x /opt/zap/zap-cli

FROM ${BASE}
ARG DEBIAN_FRONTEND=noninteractive
# make/python3/git for the build; the libraries are what ZAP (an Electron app) needs to start.
RUN apt-get update && apt-get install -y --no-install-recommends \
    make python3 git ca-certificates libgl1 \
    libglib2.0-0 libnss3 libnspr4 libdbus-1-3 libatk1.0-0 libatk-bridge2.0-0 \
    libcups2 libdrm2 libgbm1 libasound2 libpango-1.0-0 libcairo2 libxkbcommon0 \
    libatspi2.0-0 libx11-6 libxcomposite1 libxdamage1 libxext6 libxfixes3 \
    libxrandr2 libxcb1 \
 && apt-get clean && rm -rf /var/lib/apt/lists/*
COPY --from=fetch /opt/arm-gcc /opt/arm-gcc
COPY --from=fetch /opt/slc_cli /opt/slc_cli
COPY --from=fetch /opt/simplicity_sdk /opt/simplicity_sdk
COPY --from=fetch /opt/zap /opt/zap
ENV PATH="/opt/slc_cli:/opt/arm-gcc/bin:/opt/zap:$PATH" \
    STUDIO_ADAPTER_PACK_PATH=/opt/zap \
    ARM_GCC_DIR=/opt/arm-gcc \
    SI_SDK=/opt/simplicity_sdk
WORKDIR /build
