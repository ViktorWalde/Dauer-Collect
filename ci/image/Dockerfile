# Imagem unica da CI: o GitHub Actions e o ci/run-local.sh rodam os mesmos jobs aqui dentro.
#
# Tres camadas de fixacao, cada uma fechando uma fonte de divergencia:
#   1. imagem base por digest (a tag 24.04 se move a cada atualizacao do Ubuntu);
#   2. toolchain do apt por versao explicita (GCC, clang, CMake, Valgrind, cppcheck) e, em
#      amd64, todo o resto por snapshot datado (snapshot.ubuntu.com);
#   3. ferramentas estaticas e actionlint por versao e hash.
#
# Atualizar a toolchain e mudar um destes valores num PR, que passa pela propria CI.
FROM ubuntu:24.04@sha256:168a88cc61bdd95c8f871e3903d4e0a525e340c2b28a70dadd6d1503ecc7c391

ARG UBUNTU_SNAPSHOT=20261201T000000Z
ARG ACTIONLINT_VERSION=1.7.12
ARG ACTIONLINT_SHA256_AMD64=8aca8db96f1b94770f1b0d72b6dddcb1ebb8123cb3712530b08cc387b349a3d8
ARG TARGETARCH

ENV DEBIAN_FRONTEND=noninteractive \
    TZ=UTC \
    LC_ALL=C.UTF-8

# O snapshot e servido por HTTPS, entao os certificados vem antes, do arquivo corrente. E o
# unico pacote fora do snapshot, e nao participa do build.
RUN apt-get update -qq \
 && apt-get install -y -qq --no-install-recommends ca-certificates \
 && rm -rf /var/lib/apt/lists/*

# Duas travas sobre o apt, porque nenhuma sozinha cobre as duas arquiteturas:
#
#   - Versao explicita (pacote=versao) para a toolchain que decide o veredito: GCC, clang e
#     seu runtime de sanitizers/cobertura, CMake, Valgrind, cppcheck. Vale em amd64 e arm64.
#     Se a versao sumir do repositorio, o build reprova -- nunca sobe de versao sozinho.
#   - Snapshot datado (snapshot.ubuntu.com), so em amd64: fixa tambem todas as dependencias.
#     O arm64 le ports.ubuntu.com, que o apt nao sabe mapear para snapshot e cujo snapshot nao
#     e publico (HTTP 401, 2026-12-10). La a toolchain e a mesma; dependencias flutuam.
#
# O snapshot falha de forma intermitente (500/503 e lentidao na primeira construcao,
# 2026-12-10). Falha transitoria e o caso esperado: o apt tenta de novo com espera crescente
# e desiste por timeout, nunca fica pendurado. O que NAO se faz e cair para o arquivo vivo
# quando o snapshot falha -- isso trocaria as dependencias em silencio. Na CI o snapshot so
# e consultado quando ci/image muda ou o cache da imagem expira.
#
# Este passo roda sem -qq: quando o snapshot fica lento, o log precisa mostrar qual
# download parou e em qual tentativa estava (primeira execucao no GitHub, 2026-12-10).
#
# Para subir a toolchain: trocar as versoes abaixo e UBUNTU_SNAPSHOT no mesmo PR.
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

# O CMakeLists descobre a instalacao de GCC perguntando ao `g++`, e e dela que o clang tira
# headers e libstdc++. Apontar `g++` para a 14 mantem os dois compiladores sobre a mesma
# stdlib.
RUN update-alternatives --install /usr/bin/g++ g++ /usr/bin/g++-14 100 \
 && update-alternatives --install /usr/bin/c++ c++ /usr/bin/g++-14 100

COPY static-tools.txt /tmp/static-tools.txt
RUN python3 -m venv /static-tools \
 && /static-tools/bin/pip install --quiet --no-cache-dir --require-hashes --only-binary=:all: \
      -r /tmp/static-tools.txt \
 && rm /tmp/static-tools.txt

# actionlint so e usado pelo job `static`, que roda em x86_64.
RUN if [ "${TARGETARCH:-amd64}" = "amd64" ]; then \
      curl -fsSL -o /tmp/actionlint.tar.gz \
        "https://github.com/rhysd/actionlint/releases/download/v${ACTIONLINT_VERSION}/actionlint_${ACTIONLINT_VERSION}_linux_amd64.tar.gz" \
   && echo "${ACTIONLINT_SHA256_AMD64}  /tmp/actionlint.tar.gz" | sha256sum -c - \
   && tar -xzf /tmp/actionlint.tar.gz -C /usr/local/bin actionlint \
   && rm /tmp/actionlint.tar.gz; \
    fi

ENV PATH="/static-tools/bin:${PATH}"
