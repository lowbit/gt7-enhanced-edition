# SPDX-License-Identifier: GPL-3.0-only
# The compiler and the SDK that releases of GT7 Enhanced Edition are built with.
# Other versions may refuse to build it, or give another file.
#
#   docker build -t gt7-ee-build tools/docker
#   docker run --rm -v "$PWD:/src" gt7-ee-build make release
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates curl unzip \
 && curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key -o /etc/apt/trusted.gpg.d/apt.llvm.org.asc \
 && echo "deb https://apt.llvm.org/noble/ llvm-toolchain-noble-22 main" > /etc/apt/sources.list.d/llvm.list \
 && apt-get update && apt-get install -y --no-install-recommends \
      make gcc libc6-dev python3 "clang-22=1:22.1.8~*" "lld-22=1:22.1.8~*" "llvm-22-dev=1:22.1.8~*" \
 && rm -rf /var/lib/apt/lists/*

ARG SDK_TAG=v0.42
ARG SDK_SHA256=8cfbc7cd5811e719eb4f0c47eea668d3dc7b40bc8ab11c4a5031d40c23ec02da
RUN curl -fsSL -o /tmp/sdk.zip "https://github.com/ps5-payload-dev/sdk/releases/download/${SDK_TAG}/ps5-payload-sdk.zip" \
 && echo "${SDK_SHA256}  /tmp/sdk.zip" | sha256sum -c - \
 && unzip -q /tmp/sdk.zip -d /opt \
 && rm /tmp/sdk.zip

ENV PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk LLVM_CONFIG=/usr/bin/llvm-config-22
WORKDIR /src
