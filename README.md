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

```text
SocketCAN/J1939 ou simulador
          |
          v
   ReadingSource
          |
          v
   ReadingQueue  ---> armazenamento duravel
          |
          v
 ReadingPublisher ---> MQTT QoS 1

Domain: Equipment, Spn, Reading
```

Mais detalhes: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Estado Atual

| Area | Estado |
|------|--------|
| CMake, presets e CTest | pronto |
| clang-format, clang-tidy e clangd | pronto |
| Dominio inicial | pronto |
| Validacao de `Equipment` | pronto |
| Portas de aquisicao, fila e uplink | pronto |
| Serializacao JSON | proximo |
| Fila em memoria | planejado |
| Fila duravel | planejado |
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
