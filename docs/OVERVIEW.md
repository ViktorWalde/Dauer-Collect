# Visao Tecnica Geral

Explicacao tecnica do DauerCollect para quem quer entender o projeto por dentro:
desenvolvedor novo no codigo, revisor ou avaliador. Foca em stack, estrutura, modelo de
dominio, contratos e decisoes. Para o fluxo e as camadas em detalhe, ver
[ARCHITECTURE.md](ARCHITECTURE.md).

## O que e

DauerCollect e um coletor de telemetria headless para maquinas e equipamentos agricolas,
em C++ sobre Linux. Le CAN/J1939, guarda localmente o que ainda nao foi enviado e publica
por MQTT quando a rede permite. Em campo, queda de internet, broker fora do ar e reinicio
de processo sao a regra, nao a excecao; por isso a fila duravel e a peca central.

O nucleo (dominio e aplicacao) nao conhece hardware, disco, rede nem sistema operacional.
Essas partes instaveis entram por portas (interfaces) e adaptadores.

## Stack e ferramentas

| Ferramenta | Papel |
|---|---|
| C++23 | linguagem; tipos fortes, `std::chrono`, `std::format`, `std::optional` |
| CMake + Ninja | build e presets (`debug`, `debug-asan`, `debug-tidy`, `release`) |
| CTest | execucao de testes por terminal |
| clang-format | formatacao unica (estilo LLVM adaptado, coluna 100) |
| clang-tidy | analise estatica ampla (bugprone, cert, cppcoreguidelines, modernize...) |
| clangd | analise ao vivo no editor; include-cleaner estrito (IWYU) |
| sanitizers | preset `debug-asan` para erros de memoria/UB em runtime |

Filosofia de build: warning e erro (`-Werror`) e a analise e rigida por padrao. O objetivo
e que "compila" signifique "sem divida de qualidade". A fonte da verdade e o terminal, nao
uma IDE especifica.

## Mapa do repositorio

```text
apps/                          composicao da aplicacao (executavel)
include/dauercollect/          headers publicos, por camada
  acquisition/                   porta ReadingSource
  domain/                        Equipment, Spn, Reading
  queue/                         porta ReadingQueue
  uplink/                        porta ReadingPublisher
src/domain/                    implementacao do dominio
tests/                         testes via CTest (harness proprio, sem framework externo)
docs/                          documentacao publica (esta pasta)
CMakeLists.txt, CMakePresets.json
.clang-format, .clang-tidy, .clangd, .editorconfig
```

Convencao: o caminho do arquivo espelha o namespace. `include/dauercollect/uplink/x.hpp`
declara algo em `dauercollect::uplink`.

## Modelo de dominio

Tres tipos pequenos e explicitos, todos imutaveis ou de identidade forte:

```mermaid
classDiagram
    class Equipment {
      -string fleet_
      -string id_
      +fleet() string
      +id() string
      +topic_name() string
    }
    class Spn {
      -uint32 value_
      +value() uint32
    }
    class Reading {
      -Equipment equipment_
      -Spn spn_
      -uint64 raw_value_
      -Timestamp timestamp_
      -uint64 sequence_
      +raw_value() uint64
      +timestamp() Timestamp
      +sequence() uint64
      +mqtt_topic() string
    }
    Reading o-- Equipment : contem
    Reading o-- Spn : contem
```

- `Equipment`: identidade (frota + equipamento). Valida na construcao: partes nao vazias,
  em branco, nem com `/` (separador de topico). Dado invalido lanca `std::invalid_argument`.
- `Spn`: identidade forte de um parametro J1939 (Suspect Parameter Number). Impede trocar um
  SPN por um inteiro qualquer.
- `Reading`: leitura imutavel (equipamento, SPN, valor bruto, timestamp de aquisicao,
  sequencia). O valor bruto nao recebe escala; o timestamp nao e recalculado.

## Portas e adaptadores

O nucleo depende de tres interfaces (portas); implementacoes concretas (adaptadores) ficam
na borda. Dependencias apontam para dentro (Inversao de Dependencia).

```mermaid
flowchart LR
    CAN[SocketCAN / J1939]
    Sim[Simulador]
    Store[(Fila duravel)]
    Broker[MQTT broker]

    Src["ReadingSource (porta)"]
    App[Aplicacao]
    Q["ReadingQueue (porta)"]
    Pub["ReadingPublisher (porta)"]

    CAN --> Src
    Sim --> Src
    Src --> App
    App --> Q
    Q -.-> Store
    App --> Pub
    Pub --> Broker
```

- `ReadingSource`: entrega a proxima leitura, se houver (`std::optional<Reading>`).
- `ReadingQueue`: guarda pendentes; separa `peek` (ver) de `ack` (remover). E a fonte de
  verdade do que falta publicar.
- `ReadingPublisher`: tenta publicar e diz se conseguiu (`bool`). Broker offline vira
  falha, nunca queda de processo.

As portas sao classes base polimorficas com copia/move deletadas (evita slicing) e
destrutor virtual.

## Fluxo resumido

Fonte -> Aplicacao -> grava na fila -> le pendente -> publica -> so entao `ack` na fila. O
`ack` depois da confirmacao e o que garante que nada aceito se perca. Detalhe e diagrama de
sequencia em [ARCHITECTURE.md](ARCHITECTURE.md).

Contrato MQTT: topico `dauer/{fleet}/{equipment}`, QoS 1, payload JSON com `spn`,
`raw_value`, `timestamp` (ISO 8601 UTC, milissegundos) e `sequence`.

## Build, testes e qualidade

```bash
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
./build/debug/dauercollect_app

# com sanitizers
cmake --preset debug-asan && cmake --build --preset debug-asan && ctest --preset debug-asan

# portoes de qualidade
cmake --build build/debug --target check-format
cmake --build build/debug --target tidy
```

Considera-se "pronto" quando build (`-Werror`), testes, `check-format` e `tidy` passam, e o
editor (clangd) nao acusa include faltando/sobrando. Testes sao deterministicos: usam
timestamps fixos, nunca `now()`, e nao dependem de hardware real.

## Convencoes de codigo

- `#pragma once` em todo header; header deve compilar sozinho (auto-contido).
- Include-what-you-use: inclua direto o header de cada simbolo que usa, sem depender de
  include transitivo.
- Trailing return type (`auto f() -> T`) como estilo padrao.
- Nomes: `snake_case` para variaveis/funcoes/arquivos; `PascalCase` para tipos; sufixo `_`
  em membros privados; booleanos como pergunta (`is_empty`, `publish_succeeded`).
- Sem `using namespace` em header; sem Linux/MQTT/disco/JSON em `domain`.

## Decisoes de design

- Tipos fortes em vez de primitivos crus: o compilador vira parte da validacao.
- Valor coletado permanece bruto: escala/unidade sao responsabilidade do consumidor.
- Timestamp e o instante da aquisicao, nao o da publicacao.
- Entrega ao-menos-uma-vez com dedup por sequencia: duplicata e aceitavel; perda nao.
- Portas so nas fronteiras instaveis reais (hardware, disco, rede); sem abstracao por
  ritual.

## Estado e proximos passos

Prontos: fundacao CMake/C++ rigorosa, dominio (`Equipment`, `Spn`, `Reading`) com testes,
e as tres portas. A seguir, em ordem: timestamp UTC -> serializacao JSON -> sequencia por
equipamento -> fila em memoria -> caso de uso do pipeline -> fila duravel -> aquisicao
simulada -> SocketCAN/J1939 -> MQTT -> observabilidade e systemd.
