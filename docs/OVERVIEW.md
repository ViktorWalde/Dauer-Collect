# Visao Tecnica Geral

Explicacao tecnica do DauerCollect para quem quer entender o projeto por dentro:
desenvolvedor novo no codigo, revisor ou avaliador. Foca em stack, estrutura, modelo de
dominio, contratos e decisoes. Para o fluxo e as camadas em detalhe, ver
[ARCHITECTURE.md](ARCHITECTURE.md); para percorrer o projeto de forma linear -- qual
arquivo age em cada passo, qual variavel carrega o dado e quem chama quem -- ver
[MAPA.md](MAPA.md); e para estudar o raciocinio por tras de cada funcao, com as fontes
normativas e um roteiro, ver [ESTUDO.md](ESTUDO.md).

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
| CMake + Ninja | build e presets (`debug`, `debug-clang`, `debug-asan`, `debug-tidy`, `release`) |
| CTest | execucao de testes por terminal |
| clang-format | formatacao unica (estilo LLVM adaptado, coluna 100); versao fixada |
| clang-tidy | analise estatica ampla, com aviso tratado como erro; versao fixada |
| clangd | analise ao vivo no editor; include-cleaner estrito (IWYU) |
| sanitizers | preset `debug-asan` para erros de memoria/UB em runtime |
| GitHub Actions | mesma rotina em gcc e clang, mais sanitizers, portoes estaticos e broker real |
| systemd | servico com reinicio automatico, `StateDirectory` e endurecimento |

Filosofia de build: warning e erro (`-Werror`) e a analise e rigida por padrao. O objetivo
e que "compila" signifique "sem divida de qualidade". A fonte da verdade e o terminal, nao
uma IDE especifica.

## Mapa do repositorio

```text
apps/                          composicao da aplicacao (executavel)
include/dauercollect/          headers publicos, por camada
  acquisition/                   porta ReadingSource, J1939, fontes CAN e simulada
  app/                           Collector (caso de uso) e Config
  domain/                        Equipment, Spn, Reading, Timestamp, SequenceGenerator
  platform/                      log, sinais, CRC32, leitura de numero, erro POSIX
  queue/                         porta ReadingQueue, fila em memoria e journal
  serialization/                 JSON do payload e do registro de fila
  uplink/                        porta ReadingPublisher, codec MQTT e publicador
src/                           implementacao, espelhando include/
tests/                         uma suite por camada, via CTest
  support/                       harness proprio, fixtures e diretorio temporario
scripts/                       demonstracao com vcan, verificacao ponta a ponta
packaging/                     unidade systemd
docs/                          documentacao publica (esta pasta)
.github/workflows/             CI
CMakeLists.txt, CMakePresets.json
.clang-format, .clang-tidy, .clangd, .editorconfig
```

Convencao: o caminho do arquivo espelha o namespace. `include/dauercollect/uplink/x.hpp`
declara algo em `dauercollect::uplink`.

## Modelo de dominio

Tipos pequenos e explicitos, todos imutaveis ou de identidade forte:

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

- `Equipment`: identidade (frota + equipamento). Valida na construcao com lista branca de
  caracteres (`[A-Za-z0-9._-]`). Dado invalido lanca `std::invalid_argument`. A lista
  branca, e nao uma lista de proibidos, porque `/` quebra o topico, `+` e `#` sao curingas
  de assinatura MQTT, e aspas ou byte de controle exigiriam escape no JSON -- tres
  problemas resolvidos por uma unica regra na fronteira.
- `Spn`: identidade forte de um parametro J1939 (Suspect Parameter Number). Impede trocar um
  SPN por um inteiro qualquer.
- `Reading`: leitura imutavel (equipamento, SPN, valor bruto, timestamp de aquisicao,
  sequencia). O valor bruto nao recebe escala; o timestamp nao e recalculado.
- `Timestamp`: apelido de dominio para o instante de aquisicao, com `format_iso8601_utc` e
  `parse_iso8601_utc`. A ida e volta existe para a fila duravel: reiniciar o processo
  significa reconstruir leituras a partir do disco, e um timestamp que nao volta identico
  faria a releitura mentir sobre quando a maquina mediu.
- `SequenceGenerator`: numeracao monotonica por equipamento, com `observe()` para elevar a
  marca d'agua a partir do que a fila recuperou.

## Portas e adaptadores

O nucleo depende de tres interfaces (portas); implementacoes concretas (adaptadores) ficam
na borda. Dependencias apontam para dentro (Inversao de Dependencia).

```mermaid
flowchart LR
    CAN[SocketCAN / J1939]
    Sim[Fonte simulada]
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
  Implementada por `SocketCanReadingSource` (socket CAN cru, nao bloqueante) e
  `SimulatedReadingSource` (quadros fixos, deterministica).
- `ReadingQueue`: guarda pendentes; separa `peek` (ver) de `ack` (remover). E a fonte de
  verdade do que falta publicar. Implementada por `InMemoryReadingQueue` e
  `JournalReadingQueue`.
- `ReadingPublisher`: tenta publicar e diz se conseguiu (`bool`). Broker offline vira
  falha, nunca queda de processo. Implementada por `MqttReadingPublisher`.

As portas sao classes base polimorficas com copia/move deletadas (evita slicing) e
destrutor virtual.

## Fluxo resumido

Fonte -> Aplicacao -> grava na fila -> le pendente -> publica -> so entao `ack` na fila. O
`ack` depois da confirmacao e o que garante que nada aceito se perca. Detalhe e diagrama de
sequencia em [ARCHITECTURE.md](ARCHITECTURE.md).

Contrato MQTT: topico `dauer/{fleet}/{equipment}`, QoS 1, payload JSON com `spn`,
`raw_value`, `timestamp` (ISO 8601 UTC, milissegundos) e `sequence`.

## Duas dependencias que este projeto escolheu nao ter

**Stack `can-j1939` do kernel.** Resolveria transporte multi-quadro e enderecamento, que
um coletor de PGN de difusao de 8 bytes nao usa. Em troca, esconderia a conversao do
identificador de 29 bits em PGN e a extracao dos SPN -- justamente o que ha de
demonstravel aqui. `acquisition/j1939.hpp` faz isso em codigo puro, sem socket, e por isso
a decodificacao inteira e testavel sem interface de rede e sem privilegio.

**Biblioteca de MQTT.** Um coletor so publica: nao assina topico, nao recebe mensagem.
Isso reduz o protocolo necessario a CONNECT, PUBLISH, PUBACK, PINGREQ/PINGRESP e
DISCONNECT. `uplink/mqtt_codec.hpp` monta e le esses pacotes byte a byte, sem socket, e
`MqttReadingPublisher` cuida so do transporte -- incluindo o keep-alive, que o laco
principal aciona nos ciclos ociosos para que o silencio do barramento nao vire conexao
derrubada pelo broker. O risco dessa escolha -- interpretar a
especificacao errado e ter testes que concordam com o proprio erro -- e coberto por um job
de CI que publica contra um Mosquitto de verdade.

O build continua sem nenhuma dependencia externa: `cmake --workflow --preset debug` numa
maquina limpa com compilador e Ninja compila, testa e roda tudo.

## Build, testes e qualidade

```bash
# configure + build + testes
cmake --workflow --preset debug
./build/debug/dauercollect_app

# com sanitizers
cmake --workflow --preset debug-asan

# tudo, incluindo os portoes estaticos
cmake --workflow --preset gates
```

Considera-se "pronto" quando build (`-Werror`), testes, `check-format` e `tidy` passam, e o
editor (clangd) nao acusa include faltando/sobrando. Testes sao deterministicos: usam
timestamps fixos, nunca `now()`, e nao dependem de hardware real.

As suites sao separadas por camada (`domain`, `serialization`, `queue`, `acquisition`,
`uplink`, `app`), uma por executavel: a falha aponta a camada antes de alguem abrir a
saida, e `ctest -L` roda so o que interessa durante o desenvolvimento. Fora delas ha um
teste com rotulo proprio, `crash_safety_tests`, que cria um processo, mata com `SIGKILL`
no meio da gravacao em quatro pontos diferentes e verifica que toda leitura ja confirmada
volta do disco, na ordem e com o mesmo conteudo. Ele prova a durabilidade contra queda do
processo; o `fsync` estende a garantia para queda de energia, que nenhum teste em software
consegue simular.

Tres decisoes fazem esses portoes reprovarem de verdade, em vez de so parecerem rigorosos:

- `clang-tidy` roda com `WarningsAsErrors: '*'`, e o `HeaderFilterRegex` casa caminho
  absoluto — com a regex ancorada em `^include/`, todo aviso dentro dos headers era
  descartado em silencio;
- o preset com sanitizers usa `-fno-sanitize-recover=all`, porque por padrao o UBSan
  imprime o diagnostico e deixa o processo terminar com codigo 0, e o CTest reportaria
  PASS mesmo tendo detectado comportamento indefinido;
- `clang-format` e `clang-tidy` tem versao fixa na CI, senao o mesmo arquivo passa numa
  maquina e reprova em outra.

O harness de teste (`tests/support/test_harness.hpp`) e proprio e cabe em uma tela. Ele
roda todos os casos mesmo depois de uma falha, reporta cada violacao com arquivo e linha
(`std::source_location`), transforma excecao vazada em falha do caso e devolve o codigo de
saida pelo `return` do `main` — nunca por `std::exit`, para que destrutores rodem e o
preset com sanitizers analise um encerramento normal.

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

**V1.0 (MVP) fechada.** O caminho completo funciona: SocketCAN/J1939 -> fila duravel ->
MQTT QoS 1 com keep-alive, com log para journald, tratamento de sinais e unidade systemd.
O registro do que foi de fato exercitado, e por qual meio, esta em
[MAPA.md](MAPA.md#12-o-que-foi-exercitado-nesta-versao). A CI cobre gcc,
clang, sanitizers, os dois portoes estaticos, o teste de queda com `SIGKILL` e a publicacao
contra um broker real.

A seguir, em ordem de valor: consumidor MQTT em Go (exercita o contrato do outro lado);
varios equipamentos por processo, com uma fila por identidade; metricas e observabilidade;
DauerSim como fonte de quadros mais realista.
