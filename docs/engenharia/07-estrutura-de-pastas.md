# 07 -- Estrutura de Pastas

Organizacao alvo do repositorio inteiro. Regra herdada do DauerSim e mantida aqui: **pasta
nasce com o primeiro conteudo real dela**, nunca vazia. A arvore abaixo e o destino; cada
incremento ([04](04-arquitetura.md), secao 10) cria so as pastas que usa.

## 1. Arvore alvo

```text
Dauer-Collect/
|-- .github/
|   |-- workflows/            ci.yml, nightly.yml, security.yml                    (M0)
|   |-- actions/ci-image/     receita unica de construcao da imagem nos jobs      (M0)
|   `-- dependabot.yml        atualizacao das actions por SHA                     (M0)
|-- ci/                                                                           (M0)
|   |-- image/Dockerfile      toolchain da CI: base por digest, apt por snapshot
|   |-- jobs/                 um script por job; chamado pelo Actions e pelo local
|   |-- checks/layers.py      regra de dependencia entre camadas
|   |-- checks/compile_db.py  base de compilacao: fonte unica, um so -std
|   |-- lib.sh                comum aos jobs (preset, ctest no orcamento, ccache)
|   |-- jobserver.sh          orcamento de CPU/RAM e jobserver dos jobs concorrentes
|   |-- tidy_cache.py         cache de veredito do clang-tidy, por conteudo
|   `-- run-local.sh          ponto de entrada unico; jobs em paralelo
|-- cmake/                    modulos do build, hoje dentro do CMakeLists.txt     (M0)
|   |-- Warnings.cmake  Sanitizers.cmake  Hardening.cmake
|   |-- Coverage.cmake  Fuzzing.cmake  StaticAnalysis.cmake
|   `-- cppcheck-suppressions.txt  ubsan-ignorelist.txt
|-- docs/
|   |-- OVERVIEW.md  ARCHITECTURE.md  MAPA.md  HARDWARE_RESEARCH.md   (V1.0, mantidos)
|   `-- engenharia/           diagnostico, requisitos, falhas, arquitetura, CI, ambiente
|       `-- adr/              decisoes de arquitetura
|-- idl/dauer/                contratos de evento DDS, versionados               (M5)
|-- include/dauercollect/     headers publicos, por camada
|   |-- domain/               (existe)
|   |-- acquisition/          (existe)
|   |-- serialization/        (existe)
|   |-- uplink/               (existe)
|   |-- platform/             (existe)
|   |-- app/                  (existe)
|   |-- queue/                (existe; substituido por store/ no M3)
|   |-- store/                log segmentado, cursor duravel, teto               (M3)
|   |-- bus/                  porta de barramento + eventos                      (M4)
|   |-- health/               modos, maquina de estados, metricas                (M4)
|   `-- timebase/             relogio monotonico/parede, qualidade               (M6)
|-- src/                      espelha include/; adaptadores em subpastas
|   |-- bus/dds/  bus/inproc/                                                    (M4/M5)
|   `-- ...
|-- apps/
|   |-- dauercollect.cpp      monoprocesso (bancada, testes de sistema)          (existe)
|   |-- dc-acquire/  dc-store/  dc-uplink/                                       (M5)
|-- tests/
|   |-- support/              harness, fixtures, portas falsas                   (existe)
|   |-- unit/                 uma suite por camada (move as atuais)              (M1)
|   |-- fault/                injecao de falha deterministica                    (M1)
|   |-- crash/                crash enumerado (substitui crash_safety)           (M1/M3)
|   |-- contract/             MQTT contra Mosquitto, DDS entre processos         (M1/M5)
|   `-- soak/                 carga e longa duracao (so noturno/bancada)         (M2)
|-- fuzz/                     alvos, support/, corpus/ (trabalho congelado)      (M1)
|-- bench/                    medicoes do RNF-90 e microbenchmarks              (M2)
|-- tools/
|   |-- hooks/  install-hooks.sh                                                 (M0)
|   |-- deps/                 construcao fixada do DDS                           (M5)
|   `-- trace/                rastreabilidade requisito -> teste                 (M0)
|-- scripts/                  bancada: vcan-demo.sh, mqtt-e2e-check.sh          (existe)
|-- packaging/
|   |-- dauercollect.service  (existe; V1.0 monoprocesso)
|   `-- systemd/              dc-*.service + dauer.target, Type=notify, watchdog (M5)
|-- DauerSim/                 produto irmao, intocado                            (existe)
|-- .gitattributes                                                               (M0)
|-- .clang-format  .clang-tidy  .clangd  .editorconfig  .gitignore              (existem)
|-- CMakeLists.txt  CMakePresets.json  README.md
```

Local, fora do git (decisao do dono): `.vscode/`, `.claude/`, `CLAUDE.md`, `AGENTS.md`,
`docsprivate/`, `build/`.

## 2. Regras de dependencia entre pastas

Verificadas na CI (portao "camadas", [05](05-verificacao-e-ci.md)):

```text
domain       <- nada alem da stdlib
timebase     <- domain
store, bus   <- domain, timebase                  (portas e logica; sem syscall direta)
health       <- domain
app          <- domain, store, bus, health, timebase (so portas)
acquisition, uplink, serialization <- domain, timebase
src/**/adaptadores (dds, socketcan, mqtt, arquivo) <- qualquer camada acima + sistema
apps/        <- tudo: unico lugar que conhece os adaptadores concretos
```

## 3. Movimentos a partir de hoje

| De | Para | Quando | Cuidado |
|---|---|---|---|
| `scripts/ci-local.sh` | `ci/run-local.sh` + `ci/jobs/` | M0 | manter `scripts/ci-local.sh` como atalho ate o README mudar |
| blocos do `CMakeLists.txt` | `cmake/*.cmake` | M0 | so mover, sem mudar comportamento; diff de `compile_commands.json` vazio prova isso |
| `tests/*_tests.cpp` | `tests/unit/` | M1 | rotulos CTest preservados |
| `tests/crash_safety_tests.cpp` | `tests/crash/` | M1 | evolui para crash enumerado |
| `queue/journal_*` | `store/` | M3 | leitor do journal v1 mantido para migrar dado existente em campo |
| `packaging/dauercollect.service` | `packaging/systemd/` | M5 | unidade monoprocesso continua para bancada |
