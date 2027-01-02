# Single CI image: both GitHub Actions and ci/run-local.sh run the same jobs inside it.
#
# Three pinning layers, each closing a source of drift:
#   1. base image by digest (the 24.04 tag moves with every Ubuntu update);
#   2. apt toolchain by explicit version (GCC, Clang, CMake, Valgrind, cppcheck) and, on
#      amd64, everything else via a dated snapshot (snapshot.ubuntu.com);
#   3. static analysis tools and actionlint by version and hash.
#
# Updating the toolchain means changing one of these values in a PR, which runs through CI.
FROM ubuntu:24.04@sha256:168a88cc61bdd95c8f871e3903d4e0a525e340c2b28a70dadd6d1503ecc7c391

ARG UBUNTU_SNAPSHOT=20261201T000000Z
ARG ACTIONLINT_VERSION=1.7.12
ARG ACTIONLINT_SHA256_AMD64=8aca8db96f1b94770f1b0d72b6dddcb1ebb8123cb3712530b08cc387b349a3d8
ARG TARGETARCH

ENV DEBIAN_FRONTEND=noninteractive \
    TZ=UTC \
    LC_ALL=C.UTF-8

# The snapshot is served over HTTPS, so certificates come first from the live archive.
# It is the only package outside the snapshot and does not participate in the build.
RUN apt-get update -qq \
 && apt-get install -y -qq --no-install-recommends ca-certificates \
 && rm -rf /var/lib/apt/lists/*

# Two locks on apt, because neither alone covers both architectures:
#
#   - Explicit version (package=version) for the toolchain that determines the verdict: GCC,
#     Clang and its sanitizer/coverage runtime, CMake, Valgrind, cppcheck. Applies to both
#     amd64 and arm64. If a version disappears from the archive, the build fails -- it never
#     silently upgrades.
#   - Dated snapshot (snapshot.ubuntu.com), amd64 only: pins all transitive dependencies too.
#     arm64 reads ports.ubuntu.com, which apt cannot map to snapshot and whose snapshot is
#     not public (HTTP 401, 2026-12-10). There the toolchain is pinned; dependencies float.
#
# The snapshot fails intermittently (500/503 and slowness on the first build, 2026-12-10).
# Transient failure is expected: apt retries with backoff and gives up on timeout instead of
# hanging. What we do NOT do is fall back to the live archive on snapshot failure -- that
# would silently swap dependencies. In CI the snapshot is only hit when ci/image changes or
# the image cache expires.
#
# This step runs without -qq: when the snapshot stalls, the log must show which download
# paused and on which attempt (first GitHub run, 2026-12-10).
#
# To bump the toolchain: update the versions below and UBUNTU_SNAPSHOT in the same PR.
ARG GCC_VERSION=14.2.0-4ubuntu2~24.04.1
ARG LLVM_VERSION=1:18.1.3-1ubuntu1
ARG CMAKE_VERSION=3.28.3-1build7
ARG VALGRIND_VERSION=1:3.22.0-0ubuntu3
ARG CPPCHECK_VERSION=2.13.0-2ubuntu3
ARG CCACHE_VERSION=4.9.1-1

RUN printf '%s\n' \
      'Acquire::Retries "10";' \
      'Acquire::Retries::Delay::Maximum "60";' \
      'Acquire::http::Timeout "60";' \
      'Acquire::https::Timeout "60";' \
      > /etc/apt/apt.conf.d/50retries \
 && if [ "${TARGETARCH:-amd64}" = "amd64" ]; then \
      printf 'APT::Snapshot "%s";\n' "${UBUNTU_SNAPSHOT}" > /etc/apt/apt.conf.d/50snapshot; \
    fi \
 && apt-get update \
 && apt-get install -y -q --no-install-recommends \
      "g++-14=${GCC_VERSION}" "libstdc++-14-dev=${GCC_VERSION}" \
      "clang-18=${LLVM_VERSION}" "libclang-rt-18-dev=${LLVM_VERSION}" "llvm-18=${LLVM_VERSION}" \
      "cmake=${CMAKE_VERSION}" "valgrind=${VALGRIND_VERSION}" "cppcheck=${CPPCHECK_VERSION}" \
      "ccache=${CCACHE_VERSION}" \
      clang shellcheck \
      python3 python3-venv \
      mosquitto-clients curl \
 && rm -rf /var/lib/apt/lists/*

# CMakeLists discovers the GCC installation by querying `g++`, and Clang pulls its headers
# and libstdc++ from there. Pointing `g++` to 14 keeps both compilers on the same stdlib.
RUN update-alternatives --install /usr/bin/g++ g++ /usr/bin/g++-14 100 \
 && update-alternatives --install /usr/bin/c++ c++ /usr/bin/g++-14 100

COPY static-tools.txt /tmp/static-tools.txt
RUN python3 -m venv /static-tools \
 && /static-tools/bin/pip install --quiet --no-cache-dir --require-hashes --only-binary=:all: \
      -r /tmp/static-tools.txt \
 && rm /tmp/static-tools.txt

# actionlint is only used by the `static` job, which runs on x86_64.
RUN if [ "${TARGETARCH:-amd64}" = "amd64" ]; then \
      curl -fsSL -o /tmp/actionlint.tar.gz \
        "https://github.com/rhysd/actionlint/releases/download/v${ACTIONLINT_VERSION}/actionlint_${ACTIONLINT_VERSION}_linux_amd64.tar.gz" \
   && echo "${ACTIONLINT_SHA256_AMD64}  /tmp/actionlint.tar.gz" | sha256sum -c - \
   && tar -xzf /tmp/actionlint.tar.gz -C /usr/local/bin actionlint \
   && rm /tmp/actionlint.tar.gz; \
    fi

ENV PATH="/static-tools/bin:${PATH}"
