# DauerCollect

[![CI](https://github.com/ViktorWalde/Dauer-Collect/actions/workflows/ci.yml/badge.svg)](https://github.com/ViktorWalde/Dauer-Collect/actions/workflows/ci.yml)

DauerCollect e um coletor de telemetria para maquinas agricolas em Linux.

A ideia e simples: ler dados CAN/J1939, guardar localmente o que ainda nao foi
enviado e publicar por MQTT quando a rede permitir. Em campo, queda de internet,
broker fora do ar e reinicio de processo nao sao excecao; fazem parte do problema.
Por isso a fila duravel e a peca central do projeto.

**Estado: V1.0 (MVP).** O caminho completo funciona ponta a ponta -- barramento CAN ate
broker MQTT, com fila duravel no meio -- e a CI verifica isso a cada commit, inclusive
matando o processo com `SIGKILL` durante a gravacao para provar que nada confirmado se
perde.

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
- MQTT usa entrega ao-menos-uma-vez; duplicatas sao resolvidas por sequencia.
- Hardware, disco, rede e Linux entram por adaptadores.

Duas decisoes merecem destaque porque contrariam o caminho mais curto:

- **CAN cru em vez do stack `can-j1939` do kernel.** O stack do kernel resolveria
  transporte multi-quadro e enderecamento, que este coletor nao precisa para PGN de
  difusao de 8 bytes. Em troca, esconderia exatamente a parte que vale entender e
  demonstrar: como o identificador de 29 bits vira PGN e como os SPN saem dos bytes.
- **Cliente MQTT proprio em vez de biblioteca.** Um coletor so publica -- nao assina, nao
  recebe. Isso reduz o protocolo necessario a CONNECT, PUBLISH, PUBACK, PINGREQ e
  DISCONNECT: pequeno o bastante para ser implementado e testado byte a byte, e sem
  nenhuma dependencia externa no build. A CI publica contra um Mosquitto de verdade,
  porque teste de codec so prova que os bytes seguem a especificacao *como este projeto a
  leu*.

## Arquitetura Resumida

Fluxo de dados, da maquina ao broker. O nucleo depende de portas (interfaces); hardware,
disco e rede entram por adaptadores na borda.

```mermaid
flowchart TD
    CAN[SocketCAN / J1939] --> Src["ReadingSource (porta)"]
    Sim[Fonte simulada] --> Src
    Src --> App[Aplicacao: Collector]
    App --> Q["ReadingQueue (porta)"]
    Q -.-> Store[(Journal em disco)]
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

Documentacao, em ordem de profundidade:

| Documento | Para que serve |
|---|---|
| [docs/OVERVIEW.md](docs/OVERVIEW.md) | visao tecnica: stack, dominio, contratos e decisoes |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | camadas, formato do journal, contrato MQTT e invariantes |
| [docs/MAPA.md](docs/MAPA.md) | mapa de consulta: qual arquivo age em cada passo, qual variavel carrega o dado, quem chama quem |

## Ecossistema

Este repositorio tambem hospeda o **DauerSim** (em [`DauerSim/`](DauerSim/README.md)), um
produto irmao: simulador deterministico headless que produz telemetria CAN/J1939 por
SocketCAN/vcan. Sao processos separados, sem acoplamento interno; o coletor nao depende
dele. Para a V1.0, a bancada usa `vcan` + `cansend` diretamente
([`scripts/vcan-demo.sh`](scripts/vcan-demo.sh)); o DauerSim e fase posterior.

## Estado Atual

| Area | Estado |
|------|--------|
| CMake, presets e CTest | pronto |
| clang-format, clang-tidy e clangd (IWYU estrito) | pronto |
| CI (gcc, clang, sanitizers, portoes estaticos e broker real) | pronto |
| Dominio (`Equipment`, `Spn`, `Reading`) com testes | pronto |
| Timestamp UTC (ISO 8601, ms) com ida e volta | pronto |
| Serializacao JSON (payload e registro de fila) | pronto |
| Sequencia por equipamento, com retomada apos reinicio | pronto |
| Fila em memoria | pronto |
| Fila duravel (journal + CRC + compactacao atomica) | pronto |
| Caso de uso do pipeline (`Collector`) | pronto |
| Aquisicao simulada, deterministica | pronto |
| SocketCAN/J1939 (CAN cru, decodificacao propria) | pronto |
| MQTT 3.1.1 QoS 1 (cliente proprio, com keep-alive) | pronto |
| Log para journald, sinais e unidade systemd | pronto |
| Teste de queda com `SIGKILL` em voo | pronto |
| Teto de tamanho/idade para o journal | **limitacao conhecida da V1.0** |
| Metricas/Prometheus, dashboard | fora do escopo da V1.0 |
| Consumidor MQTT em Go | proxima etapa |

## Estrutura

```text
apps/                         executavel
include/dauercollect/         headers publicos, por camada
  acquisition/                  porta, decodificacao J1939, fontes
  app/                          caso de uso e configuracao
  domain/                       Equipment, Spn, Reading, Timestamp, sequencia
  platform/                     log, sinais, CRC32, utilitarios POSIX
  queue/                        porta e as duas filas
  serialization/                JSON de payload e de registro
  uplink/                       porta, codec MQTT e publicador
src/                          implementacao, espelhando include/
tests/                        uma suite por camada, via CTest
tests/support/                harness proprio e fixtures
scripts/                      demonstracao com vcan e verificacao de ponta a ponta
packaging/                    unidade systemd
docs/                         documentacao publica
.github/workflows/            CI
```

## Build

Requisitos:

- CMake 3.25+
- Ninja
- compilador C++23
- clang-format e clang-tidy 19 ou mais novo, para os portoes estaticos

Nenhuma dependencia externa: o build nao baixa nada. O cliente MQTT e a
decodificacao J1939 sao deste repositorio, nao de biblioteca de terceiro.

Debian 13 (trixie) ja traz tudo em versao suficiente -- GCC 14, clang 19 e CMake 3.31:

```bash
sudo apt install build-essential cmake ninja-build clang clang-format clang-tidy
sudo apt install can-utils mosquitto-clients   # so para a bancada de scripts/
```

A configuracao mais antiga verificada e GCC 14 / clang 18, que e o que a CI roda. Em
Ubuntu 24.04 o `g++` padrao e a 13 e nao foi testado; instale `g++-14` e aponte a
alternativa, como a CI faz.

Configure, build e teste em um comando (workflow preset):

```bash
cmake --workflow --preset debug
./build/debug/dauercollect_app --help
```

Se preferir passo a passo, os presets individuais continuam valendo:

```bash
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

Outros workflows: `debug-clang` (mesmo build sob clang, para pegar divergencia de
compilador), `debug-asan` (address + undefined sanitizer) e `release`.

Rotina antes de fechar uma mudanca -- build, testes e os dois portoes estaticos:

```bash
cmake --workflow --preset gates
```

### CI local e GitHub Actions: o mesmo ponto de entrada

Todo job da CI e um script em [`ci/jobs/`](ci/jobs), executado dentro da imagem de
[`ci/image/`](ci/image/Dockerfile): Ubuntu 24.04 com base fixada por digest, pacotes do apt
fixados por snapshot datado (GCC 14, clang 18, CMake, Valgrind, cppcheck) e ferramentas
estaticas fixadas por versao e hash. O GitHub Actions so constroi essa imagem e chama
[`ci/run-local.sh`](ci/run-local.sh) -- o mesmo comando que roda aqui. Nao ha "passa aqui e
reprova la" por diferenca de toolchain ou de passo.

```bash
ci/run-local.sh quick            # static + gcc debug: antes de cada push
ci/run-local.sh pr               # exatamente o conjunto do PR
ci/run-local.sh asan valgrind    # jobs avulsos
```

Jobs: `static` (clang-format, clang-tidy, cppcheck, regra de camadas, shellcheck,
actionlint), `gcc-debug`, `clang-debug`, `gcc-release`, `asan`, `hardened` (libstdc++ em
modo depuracao + FORTIFY), `valgrind`, `coverage` (piso em `ci/coverage-floor.txt`, que so
sobe), `mqtt` (contrato contra Mosquitto) e, no noturno, `flaky`. No Actions, o `gcc-debug`
roda tambem num runner arm64, a arquitetura do alvo.

Os jobs rodam ao mesmo tempo, dentro de um orcamento unico que se adapta a maquina: no
minimo 80 % dos CPUs, mais o que estiver livre, e a RAM disponivel menos uma reserva para o
resto do sistema. Localmente, ccache e um cache do veredito do clang-tidy aceleram a volta;
no Actions e no `nightly` eles ficam desligados. Detalhes em
[docs/engenharia/05](docs/engenharia/05-verificacao-e-ci.md#31-paralelismo-e-orcamento-de-recursos).

Precisa apenas de docker no host. A arvore entra no container por tar, sem `build/` nem
`.git/`; relatorios (JUnit, cobertura) saem em `build/ci-out/<job>`. `scripts/ci-local.sh`
continua funcionando como atalho, com os nomes antigos de job.

Hooks opcionais, versionados em `tools/hooks/`: `tools/install-hooks.sh` liga um
`pre-commit` que confere formatacao dos arquivos do commit e um `pre-push` que roda
`ci/run-local.sh quick`.

## Rodando

Sem argumento nenhum, o coletor sobe com fonte simulada e broker em `127.0.0.1:1883`:

```bash
./build/debug/dauercollect_app
```

Contra um broker de verdade, com fila em disco e barramento CAN:

```bash
./build/debug/dauercollect_app \
  --source socketcan --can-interface can0 \
  --fleet fazenda-norte --equipment colheitadeira-01 \
  --journal /var/lib/dauercollect/queue.journal \
  --broker-host broker.exemplo.com
```

`--help` lista todas as opcoes com seus padroes.

### Bancada completa sem hardware

```bash
sudo scripts/vcan-demo.sh setup   # cria vcan0 (uma vez por boot)
scripts/vcan-demo.sh run          # broker em container, quadros J1939 reais, coleta
scripts/vcan-demo.sh offline      # broker cai no meio; o backlog escoa quando ele volta
```

O modo `offline` e a demonstracao que importa: o broker sai do ar, a fila cresce em
disco, o processo continua coletando, e quando a rede volta o backlog escoa **em ordem**,
sem perda.

Com uma ressalva que a V1.0 nao resolve: a fila **nao tem teto**. Broker inacessivel por
tempo suficiente enche o disco, e o coletor termina em vez de descartar dado. O porque de
isso ainda estar em aberto, e as saidas possiveis, estao em
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md#limitacao-conhecida-a-fila-nao-tem-teto).

Para verificar so o uplink contra um broker existente:

```bash
scripts/mqtt-e2e-check.sh 127.0.0.1 1883
```

### Como servico

[`packaging/dauercollect.service`](packaging/dauercollect.service) traz a unidade systemd,
com `Restart=always`, `StateDirectory` e endurecimento (`DynamicUser`, `ProtectSystem`,
filtro de chamadas de sistema). O log sai em stderr com prefixo de prioridade, entao
`journalctl -u dauercollect -p warning` funciona sem nenhuma biblioteca de log.

## Testes

```bash
ctest --preset debug              # tudo
ctest --preset debug -L unit      # so as suites de unidade
ctest --preset debug -L integration  # so o teste de queda
```

O teste de durabilidade (`crash_safety_tests`) cria um processo que grava no journal,
mata com `SIGKILL` no meio da gravacao em quatro pontos diferentes e verifica que toda
leitura ja confirmada volta do disco, na ordem e com o mesmo conteudo. Ele roda na CI,
inclusive sob sanitizers.

### Versao das ferramentas estaticas

`clang-format` 18 quebra trailing return type de um jeito e 19+ de outro, entao o mesmo
arquivo passa numa maquina e reprova em outra. O `clang-tidy` roda com
`WarningsAsErrors` ligado e ganha checks a cada versao, com o mesmo efeito. A CI fixa as
duas versoes (ver `ci/image/static-tools.txt`); localmente, use a mesma serie maior:

```bash
sudo apt-get install -y clang-format clang-tidy   # se o distro ja tiver 19+
```

Quando o distro for mais velho, a alternativa exata sao os wheels do PyPI, que e o que a
CI usa:

```bash
python3 -m venv ~/.static-tools
~/.static-tools/bin/pip install clang-format==21.1.8 clang-tidy==21.1.6
export PATH="$HOME/.static-tools/bin:$PATH"
```

Sem essas ferramentas no PATH o projeto ainda compila e testa; os alvos `format`,
`check-format` e `tidy` passam a falhar com uma mensagem dizendo o que instalar, em vez
de sumirem em silencio.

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
