# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# sea-mlir from source on a clean Ubuntu 24.04: LLVM + MLIR at the commit
# of LLVM_REVISION, the solvers at pinned versions, sea-mlir built and
# tested (check-sea), and a runtime image with the installed tools.
# docker/README.md describes the stages; `just docker-build` builds it.
#
#   docker build -f docker/Dockerfile -t sea-mlir .     # z3, Bitwuzla, Yices
#   docker build -f docker/Dockerfile --build-arg YICES=0 -t sea-mlir:no-yices .
#
# The pins: keep docker/README.md ("Pins") in sync.
ARG UBUNTU=ubuntu:24.04@sha256:fe81560990fae86dc4743202b2cb4d3df98d0bcf949173cecef15ce1127ef852
ARG LLVM_BASE=base
# z3: release z3-5.5.0, pinned by its commit (the tag names it)
ARG Z3_REVISION=a73b5d76aeb833b3e5a7cc4be0d5d4a300994b6c
ARG BITWUZLA_TAG=0.11.1
ARG YICES_TAG=yices-2.8.0
# CMake: LLVM needs 3.31 or later, Ubuntu 24.04 has 3.28; Kitware's binary
ARG CMAKE_VERSION=3.31.10
ARG CMAKE_SHA256=3cb3dd247b6a1de2d0f4b20c6fd4326c9024e894cebc9dc8699758887e566ca7

# ---------------------------------------------------------------- base
# the toolchain of every build stage (clang 18 and lld, as the tested
# builds use), CMake from Kitware's release tarball (CMAKE_VERSION)
FROM ${UBUNTU} AS base
ARG DEBIAN_FRONTEND=noninteractive
ARG CMAKE_VERSION
ARG CMAKE_SHA256
RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates git curl clang-18 lld-18 ninja-build make \
      python3 python3-yaml meson pkg-config autoconf gperf \
      libgmp-dev libmpfr-dev libboost-dev zlib1g-dev libzstd-dev \
  && rm -rf /var/lib/apt/lists/*
RUN set -eux; \
    name="cmake-${CMAKE_VERSION}-linux-x86_64"; \
    curl -fsSL -o /opt/cmake.tar.gz \
      "https://github.com/Kitware/CMake/releases/download/v${CMAKE_VERSION}/${name}.tar.gz"; \
    echo "${CMAKE_SHA256}  /opt/cmake.tar.gz" | sha256sum -c -; \
    mkdir /opt/cmake; \
    tar xzf /opt/cmake.tar.gz -C /opt/cmake --strip-components=1; \
    rm /opt/cmake.tar.gz; \
    ln -s /opt/cmake/bin/cmake /opt/cmake/bin/ctest /opt/cmake/bin/cpack /usr/local/bin/; \
    cmake --version
ENV CC=clang-18 CXX=clang++-18

# ---------------------------------------------------------------- llvm
# LLVM + MLIR at the commit of LLVM_REVISION (a shallow fetch of that
# commit), Release with assertions, installed to /opt/llvm with the test
# utilities (FileCheck, not, count) and lit (/opt/llvm/share/lit/lit.py).
# Only LLVM_REVISION is copied in: a sea-mlir change keeps this layer.
FROM ${LLVM_BASE} AS llvm
ARG JOBS=8
ARG REUSE_LLVM=0
COPY LLVM_REVISION /opt/llvm/LLVM_REVISION.expected
RUN set -eux; \
    commit="$(sed -n 's/^commit: *//p' /opt/llvm/LLVM_REVISION.expected)"; \
    test -n "$commit"; \
    if [ "$REUSE_LLVM" = 1 ]; then \
      cmp /opt/llvm/LLVM_REVISION.expected /opt/llvm/LLVM_REVISION; \
      test "$(/opt/llvm/bin/llvm-config --build-mode)" = Release; \
      test "$(/opt/llvm/bin/llvm-config --assertion-mode)" = ON; \
      test -f /opt/llvm/lib/cmake/mlir/MLIRConfig.cmake; \
      test -f /opt/llvm/share/lit/lit.py; \
      exit 0; \
    fi; \
    cp /opt/llvm/LLVM_REVISION.expected /opt/llvm/LLVM_REVISION; \
    mkdir /src && cd /src; \
    git init -q llvm-project && cd llvm-project; \
    git remote add origin https://github.com/llvm/llvm-project.git; \
    git fetch -q --depth 1 origin "$commit"; \
    git checkout -q FETCH_HEAD; \
    cmake -S llvm -B /src/build -GNinja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/opt/llvm \
      -DLLVM_ENABLE_PROJECTS=mlir -DLLVM_TARGETS_TO_BUILD=X86 \
      -DLLVM_ENABLE_ASSERTIONS=ON -DLLVM_INSTALL_UTILS=ON \
      -DLLVM_ENABLE_LLD=ON -DLLVM_ENABLE_ZLIB=ON -DLLVM_ENABLE_ZSTD=ON \
      -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF \
      -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_DOCS=OFF; \
    ninja -C /src/build -j"$JOBS" install; \
    mkdir -p /opt/llvm/share; \
    cp -r llvm/utils/lit /opt/llvm/share/lit; \
    cd / && rm -rf /src

# ---------------------------------------------------------------- solvers
# z3 and Bitwuzla (MIT) and Yices (BSD-3-Clause from 2.8.0) in
# /opt/solvers; --build-arg YICES=0 leaves Yices out. z3 is fetched by
# commit (a shallow fetch, as LLVM), so Z3_REVISION may be a commit or a tag.
# Yices is configured without MCSAT: it links GMP only (no LibPoly).
FROM base AS solvers
ARG JOBS=8
ARG Z3_REVISION
ARG BITWUZLA_TAG
RUN set -eux; \
    git init -q /src/z3 && cd /src/z3; \
    git remote add origin https://github.com/Z3Prover/z3.git; \
    git fetch -q --depth 1 origin "$Z3_REVISION"; \
    git checkout -q FETCH_HEAD; \
    cd /; \
    cmake -S /src/z3 -B /src/z3/build -GNinja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/opt/solvers -DZ3_BUILD_TEST_EXECUTABLES=OFF; \
    ninja -C /src/z3/build -j"$JOBS" install; \
    rm -rf /src/z3
RUN set -eux; \
    git clone -q --depth 1 --branch "$BITWUZLA_TAG" https://github.com/bitwuzla/bitwuzla.git /src/bitwuzla; \
    cd /src/bitwuzla; \
    meson setup build --buildtype=release --prefix=/opt/solvers \
      --libdir=lib -Ddefault_library=shared \
      -Dtesting=disabled -Dunit_testing=disabled -Dmimalloc=disabled; \
    ninja -C build -j"$JOBS" install; \
    mkdir -p /opt/solvers/share/pins; \
    cp subprojects/cadical.wrap subprojects/symfpu.wrap /opt/solvers/share/pins/; \
    cd / && rm -rf /src/bitwuzla
# declared here, so that z3 and Bitwuzla stay cached across YICES=0/1
ARG YICES_TAG
ARG YICES=1
RUN set -eux; \
    if [ "$YICES" = 1 ]; then \
      git clone -q --depth 1 --branch "$YICES_TAG" https://github.com/SRI-CSL/yices2.git /src/yices2; \
      cd /src/yices2; \
      autoconf; \
      ./configure --prefix=/opt/solvers; \
      make -j"$JOBS"; \
      make install; \
      cd / && rm -rf /src/yices2; \
    fi; \
    ls /opt/solvers/lib

# ---------------------------------------------------------------- sea-mlir
# configure against /opt/llvm and /opt/solvers, build, check-sea, install
# to /opt/sea-mlir. The build tree stays in /sea-mlir-build (`just docker-check`).
# Not /build: no-source-paths.test looks for the build dir in the tools, and
# the tablegen paths in LLVM's libraries (/src/build/...) contain "/build/".
FROM base AS sea-mlir
ARG JOBS=8
ARG YICES=1
ARG SEA_GIT_DESCRIBE=docker
COPY --from=llvm /opt/llvm /opt/llvm
COPY --from=solvers /opt/solvers /opt/solvers
COPY . /src/sea-mlir
RUN set -eux; \
    if [ "$YICES" = 1 ]; then yices=ON; else yices=OFF; fi; \
    cmake -S /src/sea-mlir -B /sea-mlir-build -GNinja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_C_COMPILER=clang-18 -DCMAKE_CXX_COMPILER=clang++-18 \
      -DLLVM_ENABLE_LLD=ON \
      -DMLIR_DIR=/opt/llvm/lib/cmake/mlir \
      -DLLVM_EXTERNAL_LIT=/opt/llvm/share/lit/lit.py \
      -DLLVM_LIT_ARGS="-sv -j4" \
      -DZ3_ROOT=/opt/solvers -DSEA_Z3=/opt/solvers/bin/z3 \
      -DBITWUZLA_ROOT=/opt/solvers \
      -DSEA_ENABLE_YICES="$yices" -DYICES2_ROOT=/opt/solvers \
      -DSEA_GIT_DESCRIBE="$SEA_GIT_DESCRIBE" \
      -DCMAKE_INSTALL_PREFIX=/opt/sea-mlir; \
    ninja -C /sea-mlir-build -j"$JOBS"; \
    ninja -C /sea-mlir-build -j"$JOBS" check-sea; \
    ninja -C /sea-mlir-build install; \
    /opt/sea-mlir/bin/sea-vc --version

# ---------------------------------------------------------------- runtime
# the installed tools and the solver libraries (z3, Bitwuzla, Yices unless
# YICES=0), nothing else
FROM ${UBUNTU} AS runtime
ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
      libgmp10 libgmpxx4ldbl libmpfr6 zlib1g libzstd1 libstdc++6 python3 \
  && rm -rf /var/lib/apt/lists/*
COPY --from=solvers /opt/solvers /opt/solvers
COPY --from=sea-mlir /opt/sea-mlir /opt/sea-mlir
ENV PATH=/opt/sea-mlir/bin:/opt/solvers/bin:$PATH
RUN sea-vc --version && ! ldd /opt/sea-mlir/bin/sea-vc | grep 'not found'
WORKDIR /work
CMD ["sea-vc", "--help"]
