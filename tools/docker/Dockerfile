# SPDX-License-Identifier: GPL-3.0-only
# The compiler and the SDK that releases of GT7 Enhanced Edition are built with.
# Other versions may refuse to build it, or give another file.
#
#   docker build -t gt7-ee-build tools/docker
#   docker run --rm -v "$PWD:/src" gt7-ee-build make release

# The SDK's start code (crt1.o). That of v0.42 ends before main on firmware 14.00 and newer, that of v0.50 on 14.23 and
# newer. This is the first commit that knows all up to 14.42, "Added 14.42 Support". The very same file has run on 14.23
# (in a test build of Leonida Enhanced Edition). SDK issue 96 reports one built with clang 22 that does not run there, so
# the compiler matters and the finished file is checked, not only the source.
FROM ubuntu:26.04 AS crt
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates git make clang-18 lld-18 llvm-18 \
 && rm -rf /var/lib/apt/lists/*
ARG CRT_COMMIT=dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0
ARG CRT_SHA256=e1ab9d339c06381505adaa48d5b396c1300a3740c02c461fadc4cecbb711bb0b
RUN git init -q /tmp/sdk && cd /tmp/sdk \
 && git fetch -q --depth 1 https://github.com/ps5-payload-dev/sdk "${CRT_COMMIT}" && git checkout -q FETCH_HEAD \
 && make -C crt LLVM_CONFIG=/usr/bin/llvm-config-18 crt1.o \
 && echo "${CRT_SHA256}  crt/crt1.o" | sha256sum -c -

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

COPY --from=crt /tmp/sdk/crt/crt1.o /opt/ps5-payload-sdk/target/lib/crt1.o

ENV PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk LLVM_CONFIG=/usr/bin/llvm-config-22
WORKDIR /src
