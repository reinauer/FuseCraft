FROM ubuntu:24.04@sha256:168a88cc61bdd95c8f871e3903d4e0a525e340c2b28a70dadd6d1503ecc7c391

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential ca-certificates clang-16 emscripten file gnat-13 \
    gprbuild libxml2 llvm-16-dev lld-16 make patch python3 xz-utils \
    && rm -rf /var/lib/apt/lists/*

ENV PATH=/usr/lib/llvm-16/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
