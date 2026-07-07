# DauerCollect

Coletor de telemetria resiliente para máquinas e equipamentos agrícolas em C++ sobre Linux.

DauerCollect lê dados CAN/J1939, grava as leituras em uma fila durável e publica via
MQTT quando houver conectividade. A rede instável do campo e a falha parcial de
equipamentos são tratadas como condições normais de operação.

## Objetivo

O projeto existe para demonstrar engenharia de sistemas embarcados/Linux aplicada ao
AgTech: aquisição de dados, persistência local, publicação assíncrona, observabilidade
e disciplina de qualidade em C++.

A propriedade central é durabilidade: dado lido do barramento não deve ser descartado
porque a rede caiu, o broker ficou indisponível ou o processo reiniciou.

## Decisões de engenharia

- **Fila durável:** aquisição e publicação têm ritmos diferentes. A fila em disco é a
  fronteira entre elas e a fonte de verdade para leituras ainda não publicadas.
- **Valor bruto:** o coletor preserva o valor recebido do barramento. Escala, offset e
  significado físico ficam na camada consumidora.
- **Timestamp de aquisição:** o instante registrado é o da leitura no barramento, não o
  da publicação.
- **MQTT QoS 1:** a entrega é ao-menos-uma-vez. Duplicatas são resolvidas por sequência
  por equipamento no consumidor.
- **Degradação parcial:** falha de um equipamento não deve interromper os demais.
- **C++ disciplinado:** warnings como erro, C++ sem extensões do compilador, testes e
  sanitizers desde o início.

## Estrutura

```text
.
├── apps/                         # executaveis
│   └── dauercollect.cpp
├── include/dauercollect/         # headers publicos da biblioteca
│   └── domain/
├── src/                          # implementacao da biblioteca
│   └── domain/
├── tests/                        # testes executaveis pelo CTest
├── docs/
│   ├── ARCHITECTURE.md
│   └── TASKS.md
├── CMakeLists.txt
└── CMakePresets.json
```

## Build

Pré-requisitos:

- compilador C++ com suporte a C++23;
- CMake 3.25 ou superior;
- Ninja;
- Linux para as etapas futuras de SocketCAN/J1939.

```bash
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
./build/debug/dauercollect_app
```

Build com sanitizers:

```bash
cmake --preset debug-asan
cmake --build --preset debug-asan
ctest --preset debug-asan
```

## Rigor de compilação

O projeto compila com `-Werror` e um conjunto amplo de warnings:

- `-Wall -Wextra -Wpedantic`;
- conversões perigosas: `-Wconversion -Wsign-conversion`;
- legibilidade e manutenção: `-Wshadow -Wold-style-cast -Wformat=2`;
- checks adicionais por compilador quando disponíveis.

A regra prática é simples: se o compilador reclamou, o código ainda não está pronto.

## Estado

| Componente                     | Estado          |
|--------------------------------|-----------------|
| Build CMake rigoroso           | Feito           |
| Tipos de domínio iniciais      | Feito           |
| Testes de domínio              | Feito           |
| Serialização JSON              | Planejado       |
| Fila durável                   | Planejado       |
| Aquisição SocketCAN/J1939      | Planejado       |
| Uplink MQTT                    | Planejado       |
| Observabilidade                | Planejado       |
| Serviço systemd                | Planejado       |

Veja [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) para a arquitetura e
[docs/TASKS.md](docs/TASKS.md) para a trilha de implementação e estudo.
