# DauerCollect

DauerCollect e um coletor de telemetria para maquinas agricolas em Linux.

A ideia e simples: ler dados CAN/J1939, guardar localmente o que ainda nao foi
enviado e publicar por MQTT quando a rede permitir. Em campo, queda de internet,
broker fora do ar e reinicio de processo nao sao excecao; fazem parte do problema.
Por isso a fila duravel e a peca central do projeto.

## O Que Este Projeto Treina

- C++ moderno com build rigoroso.
- Modelagem de dominio com tipos pequenos e explicitos.
- Separacao entre dominio, aplicacao e adaptadores.
- Persistencia local antes de rede.
- SocketCAN/J1939, MQTT, systemd e observabilidade em Linux.
- Desenvolvimento reproduzivel sem depender de IDE.

## Decisoes de Base

- O dominio trabalha com `Equipment`, `Spn` e `Reading`.
- O valor coletado permanece bruto; escala e unidade ficam para consumidores ou
  camadas futuras.
- O timestamp pertence ao momento de aquisicao, nao ao momento de publicacao.
- MQTT usa entrega ao-menos-uma-vez; duplicatas devem ser resolvidas por sequencia.
- Hardware, disco, rede e Linux entram por adaptadores.

## Arquitetura Resumida

Fluxo de dados, da maquina ao broker. O nucleo depende de portas (interfaces); hardware,
disco e rede entram por adaptadores na borda.

```mermaid
flowchart TD
    CAN[SocketCAN / J1939] --> Src["ReadingSource (porta)"]
    Sim[Simulador] --> Src
    Src --> App[Aplicacao]
    App --> Q["ReadingQueue (porta)"]
    Q -.-> Store[(Fila duravel)]
    App --> Pub["ReadingPublisher (porta)"]
    Pub --> Broker[MQTT broker QoS 1]
```

Modelo de dominio (imutavel, tipos fortes):

```mermaid
classDiagram
    class Equipment {
      +fleet() string
      +id() string
      +topic_name() string
    }
    class Spn {
      +value() uint32
    }
    class Reading {
      +raw_value() uint64
      +timestamp() Timestamp
      +sequence() uint64
      +mqtt_topic() string
    }
    Reading o-- Equipment
    Reading o-- Spn
```

Mais detalhes: [docs/OVERVIEW.md](docs/OVERVIEW.md) (visao tecnica) e
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) (camadas e fluxo).

## Ecossistema

Este repositorio tambem hospeda o **DauerSim** (em [`DauerSim/`](DauerSim/README.md)), um
produto irmao: simulador deterministico headless que produz telemetria CAN/J1939 por
SocketCAN/vcan para validar o DauerCollect sem hardware fisico. Sao processos separados, sem
acoplamento interno; o coletor nao depende do simulador nem de OpenGL. Ele serve para
consolidar o DauerCollect ate uma V1.0/MVP; sua propria fisica e visualizacao sao fases
posteriores.

## Estado Atual

| Area | Estado |
|------|--------|
| CMake, presets e CTest | pronto |
| clang-format, clang-tidy e clangd (IWYU estrito) | pronto |
| Dominio (`Equipment`, `Spn`, `Reading`) com testes | pronto |
| Validacao de `Equipment` | pronto |
| Portas de aquisicao, fila e uplink | pronto |
| Timestamp UTC (ISO 8601, ms) | proximo |
| Serializacao JSON | planejado |
| Sequencia por equipamento | planejado |
| Fila em memoria e duravel | planejado |
| SocketCAN/vcan | planejado |
| MQTT | planejado |
| systemd e metricas | planejado |

## Estrutura

```text
apps/                         executavel
include/dauercollect/         headers publicos
src/                          implementacao
tests/                        testes via CTest
docs/                         documentacao publica
CMakeLists.txt
CMakePresets.json
```

## Build

Requisitos:

- CMake 3.25+
- Ninja
- compilador C++23
- clang-format e clang-tidy recomendados

```bash
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
./build/debug/dauercollect_app
```

Com sanitizers:

```bash
cmake --preset debug-asan
cmake --build --preset debug-asan
ctest --preset debug-asan
```

Rotina antes de fechar uma mudanca:

```bash
cmake --build --preset debug
ctest --preset debug
cmake --build build/debug --target check-format
cmake --build build/debug --target tidy
```

## IDE

O projeto nao depende de CLion, VS Code ou qualquer editor especifico. A fonte da
verdade e CMake. O CLion deve abrir o projeto direto pelo `CMakeLists.txt`; `clangd`
usa `build/debug/compile_commands.json` quando o preset `debug` ja foi configurado.

## Pesquisa Paralela

[docs/HARDWARE_RESEARCH.md](docs/HARDWARE_RESEARCH.md) guarda uma avaliacao separada
de hardware barato para pequenos produtores. Ela nao muda o dominio atual baseado em
SPN/J1939; qualquer mudanca de premissa precisa virar decisao explicita.

## Licenca

Ainda nao definida. Antes de publicar como open source de fato, escolher e commitar
uma licenca explicita.
