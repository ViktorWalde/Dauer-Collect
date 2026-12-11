# Mapa da V1.0

Documento linear de referencia: percorre o projeto do primeiro byte no barramento ate a
confirmacao do broker, dizendo em cada passo **qual arquivo age**, **qual variavel carrega
o dado** e **quem chama quem**. Nao substitui [OVERVIEW.md](OVERVIEW.md) (visao tecnica e
decisoes) nem [ARCHITECTURE.md](ARCHITECTURE.md) (camadas, formatos e invariantes); serve
de indice executavel entre os dois, para quem precisa localizar uma funcionalidade ou
seguir um valor atraves das camadas.

Convencao usada aqui: `arquivo:simbolo` aponta o lugar exato. Os caminhos sao relativos a
raiz do repositorio.

---

## 1. O caminho de um dado, em uma passada

Esta e a espinha do projeto. Todo o resto do documento detalha um dos sete passos abaixo.

```mermaid
flowchart TD
    F["1. quadro CAN de 8 bytes<br/>chega em can0/vcan0"]
    D["2. identificador de 29 bits vira PGN<br/>bytes viram SPN + valor bruto"]
    R["3. valor bruto vira Reading<br/>ganha equipamento, instante e sequencia"]
    Q["4. Reading e gravada no journal<br/>com CRC, e so entao aceita em memoria"]
    P["5. a primeira pendente e lida por peek()<br/>e publicada com QoS 1"]
    A["6. o broker responde PUBACK"]
    K["7. so agora a fila grava a marca de ack<br/>e a leitura sai de pendente"]

    F --> D --> R --> Q --> P --> A --> K
```

O ponto que organiza o desenho inteiro esta entre os passos 4 e 7: a leitura **entra** na
fila antes de qualquer tentativa de rede, e **sai** dela so depois da confirmacao do
broker. Queda de energia entre 5 e 7 reapresenta a leitura (duplicata, que o consumidor
resolve por `sequence`); a ordem inversa transformaria a mesma queda em perda.

| Passo | Arquivo que age | Simbolo | O que produz |
|---|---|---|---|
| 1 | `src/acquisition/socketcan_reading_source.cpp` | `fill_buffer()` | `::can_frame` do kernel -> `CanFrame` |
| 2 | `src/acquisition/j1939.cpp` | `decode_header()`, `read_field()`, `decode_frame()` | `std::vector<DecodedSignal>` |
| 3 | `src/acquisition/socketcan_reading_source.cpp` | `next_reading()` | `domain::Reading` |
| 4 | `src/queue/journal_reading_queue.cpp` | `push()` -> `append_line()` | linha `P <crc> <json>` em disco |
| 5 | `src/uplink/mqtt_reading_publisher.cpp` | `publish()` -> `encode_publish()` | pacote PUBLISH no socket |
| 6 | `src/uplink/mqtt_codec.cpp` | `decode_puback()` | identificador confirmado |
| 7 | `src/queue/journal_reading_queue.cpp` | `ack()` | linha `A` em disco |

A coordenacao dos passos 3 a 7 nao esta em nenhum desses arquivos: esta em
`src/app/collector.cpp:Collector::run_cycle`, que so conhece as tres portas.

---

## 2. As tres portas e a regra de dependencia

O nucleo (`domain/` e `app/`) nao inclui um unico header de Linux, socket, arquivo ou
JSON. Tudo que e instavel entra por uma destas tres interfaces:

| Porta | Arquivo | Pergunta que responde | Implementacoes |
|---|---|---|---|
| `ReadingSource` | `include/dauercollect/acquisition/reading_source.hpp` | "ha leitura disponivel agora?" | `SocketCanReadingSource`, `SimulatedReadingSource` |
| `ReadingQueue` | `include/dauercollect/queue/reading_queue.hpp` | "o que ainda falta publicar?" | `JournalReadingQueue`, `InMemoryReadingQueue` |
| `ReadingPublisher` | `include/dauercollect/uplink/reading_publisher.hpp` | "consegui entregar?" | `MqttReadingPublisher` |

As tres tem a mesma forma: copia e move deletados (evita fatiamento), destrutor virtual,
metodos `[[nodiscard]]`. As tres devolvem *resposta*, nunca lancam por condicao esperada:
fonte sem dado devolve `std::nullopt`, broker fora do ar devolve `false`.

**A regra que isso compra:** o teste do caso mais importante do projeto -- broker fora do
ar, fila crescendo, backlog escoando em ordem quando a rede volta -- roda inteiro em
`tests/app_tests.cpp`, com fila em memoria e um publicador de teste, sem subir broker, sem
socket e sem privilegio.

---

## 3. Mapa de arquivos

Cada `.cpp` em `src/` implementa o `.hpp` de mesmo nome em `include/dauercollect/`. O
caminho espelha o namespace: `include/dauercollect/uplink/x.hpp` declara em
`dauercollect::uplink`.

### Dominio -- `domain/`

Nao depende de nada fora do dominio e da biblioteca padrao.

| Arquivo | O que define | Detalhe que importa |
|---|---|---|
| `equipment.hpp/.cpp` | `Equipment` (frota + id) | valida na construcao com lista branca `[A-Za-z0-9._-]`; lanca `std::invalid_argument` |
| `spn.hpp/.cpp` | `Spn` | identidade forte sobre `uint32_t`; `constexpr`, sem custo em execucao |
| `reading.hpp/.cpp` | `Reading` | imutavel; agrega equipamento, SPN, valor bruto, instante e sequencia |
| `timestamp.hpp/.cpp` | `Timestamp`, `format_iso8601_utc`, `parse_iso8601_utc` | ida e volta exata; trunca para baixo, nunca arredonda |
| `sequence_generator.hpp/.cpp` | `SequenceGenerator` | contador monotonico por equipamento; `observe()` eleva a marca d'agua |

### Aquisicao -- `acquisition/`

| Arquivo | O que define | Detalhe que importa |
|---|---|---|
| `reading_source.hpp` | porta `ReadingSource` | so `next_reading()` |
| `j1939.hpp/.cpp` | `CanFrame`, `J1939Header`, `DecodedSignal`, `SpnField`, `PgnDefinition`, `decode_header`, `read_field`, `decode_frame` | decodificacao pura, sem socket -- por isso testavel sem hardware |
| `socketcan_reading_source.hpp/.cpp` | `SocketCanReadingSource` | socket `AF_CAN`/`CAN_RAW` nao bloqueante |
| `simulated_reading_source.hpp/.cpp` | `SimulatedReadingSource` | quadros fixos; instante vem de `start + step * tick`, nunca de `now()` |

### Fila -- `queue/`

| Arquivo | O que define | Detalhe que importa |
|---|---|---|
| `reading_queue.hpp` | porta `ReadingQueue` | separa `peek()` de `ack()` |
| `in_memory_reading_queue.hpp/.cpp` | `InMemoryReadingQueue` | `std::deque`; existe para os testes das camadas de cima terem uma implementacao real da porta |
| `journal_reading_queue.hpp/.cpp` | `JournalReadingQueue` | append-only + CRC + compactacao atomica; a peca central do projeto |

### Uplink -- `uplink/`

| Arquivo | O que define | Detalhe que importa |
|---|---|---|
| `reading_publisher.hpp` | porta `ReadingPublisher` | `publish()` devolve `bool`, nunca lanca |
| `mqtt_codec.hpp/.cpp` | `encode_connect`, `encode_publish`, `encode_pingreq`, `encode_disconnect`, `decode_connack`, `decode_puback`, `is_pingresp`, varint | MQTT 3.1.1 byte a byte, sem socket |
| `mqtt_reading_publisher.hpp/.cpp` | `MqttReadingPublisher` | so o transporte: conexao preguicosa, auto-recuperavel, com prazos |

### Serializacao -- `serialization/`

| Arquivo | O que define | Detalhe que importa |
|---|---|---|
| `reading_json.hpp/.cpp` | `to_mqtt_payload`, `to_journal_record`, `parse_journal_record` | dois formatos distintos; o leitor recusa tudo que este projeto nao escreve |

### Plataforma -- `platform/`

| Arquivo | O que define | Detalhe que importa |
|---|---|---|
| `logging.hpp/.cpp` | `log`, `log_error/warning/info/debug`, `set_debug_enabled` | prefixo `<N>` que o journald le como prioridade |
| `signal_handling.hpp/.cpp` | `install_shutdown_handlers`, `shutdown_requested`, `request_shutdown` | o tratador so marca um `volatile sig_atomic_t` |
| `crc32.hpp/.cpp` | `crc32` | tabela `consteval`, polinomio 0xEDB88320 visivel no fonte |
| `number_scanning.hpp/.cpp` | `scan_unsigned`, `parse_fixed_hex`, `parse_exact<T>` | recusa sinal, zero a esquerda e estouro |
| `posix_error.hpp` | `is_would_block` | `EAGAIN`/`EWOULDBLOCK` sem disparar `-Wlogical-op` |

### Aplicacao e composicao

| Arquivo | O que define | Detalhe que importa |
|---|---|---|
| `include/dauercollect/app/collector.hpp`, `src/app/collector.cpp` | `Collector`, `CycleReport` | o caso de uso; so conhece as tres portas |
| `include/dauercollect/app/config.hpp`, `src/app/config.cpp` | `Config`, `SourceKind`, `parse_config`, `usage_text` | devolve erro, nao lanca |
| `apps/dauercollect.cpp` | `main`, `run`, `make_source`, `restore_sequences`, `demonstration_frames` | **o unico arquivo que conhece todos os tipos concretos** |

Essa ultima linha e a que sustenta a arquitetura: a escolha de qual adaptador usar existe
em um lugar so, e nenhuma camada abaixo dele sabe que existe alternativa.

### Fora do codigo

| Caminho | Papel |
|---|---|
| `CMakeLists.txt` | build, avisos como erro, sanitizers, portoes `format`/`check-format`/`tidy`/`gates` |
| `ci/run-local.sh`, `ci/jobs/`, `ci/image/` | jobs da CI em scripts, na imagem fixada; o mesmo ponto de entrada no host e no Actions |
| `scripts/ci-local.sh` | atalho para `ci/run-local.sh`, com os nomes antigos de job |
| `CMakePresets.json` | presets `debug`, `debug-clang`, `debug-asan`, `debug-tidy`, `release` e workflows |
| `.clang-format`, `.clang-tidy`, `.clangd`, `.editorconfig` | estilo, analise estatica, indice do editor |
| `.github/workflows/ci.yml` | static, depois matriz (gcc, clang, release, arm64, asan, hardened, valgrind, cobertura, mqtt) e `ci-ok` |
| `.github/workflows/nightly.yml`, `security.yml` | matriz completa + caca a intermitencia; CodeQL |
| `packaging/dauercollect.service` | unidade systemd com `Restart=always`, `StateDirectory` e endurecimento |
| `scripts/vcan-demo.sh` | bancada completa sem hardware: `setup`, `run`, `offline`, `teardown` |
| `scripts/mqtt-e2e-check.sh` | verificacao do uplink contra um broker existente |
| `tests/support/` | harness proprio, fixtures deterministicas, diretorio temporario |

---

## 4. Sequencia de execucao do processo

Linear, do primeiro simbolo executado ate o encerramento. Tudo em `apps/dauercollect.cpp`
salvo indicacao contraria.

### 4.1 Entrada -- `main`

```text
main(argc, argv)
  |- std::span{argv, argc}.subspan(1)      converte argv cru em span uma unica vez
  |- parse_config(arguments)               src/app/config.cpp
  |    |- --help  -> imprime usage_text() em stdout, sai com EXIT_SUCCESS
  |    |- erro    -> imprime mensagem + usage_text() em stderr, sai com EXIT_FAILURE
  |    +- ok      -> Config preenchida
  +- run(*parsed.config)  dentro de try/catch
       +- excecao -> log_error("falha fatal: ...") e EXIT_FAILURE
```

A aritmetica de ponteiro sobre `argv` fica confinada a essa primeira linha; de
`parse_config` para dentro so existem `std::string_view`.

### 4.2 Inicializacao -- `run`

A ordem aqui nao e arbitraria. Cada passo depende do anterior:

```text
run(config)
  1. set_debug_enabled(config.debug)          liga <7> no log
  2. install_shutdown_handlers()              SIGINT/SIGTERM marcam flag; SIGPIPE ignorado
  3. Equipment{config.fleet, config.equipment}  valida a identidade -- lanca se invalida
  4. JournalReadingQueue{...}                 abre o arquivo e faz replay do disco
     +- discarded_on_open() > 0 -> log_warning com o numero de bytes cortados
  5. make_source(config, equipment)           escolhe SocketCAN ou simulada
  6. restore_sequences(queue, *sequences)     realimenta o numerador com o que voltou
  7. MqttReadingPublisher{...}                so guarda opcoes; nao conecta ainda
  8. Collector{source, queue, publisher}      amarra as tres portas
  9. log_info("dauercollect iniciado: ...")
 10. laco de ciclos
 11. publisher.disconnect()
 12. log_info("dauercollect encerrado; backlog preservado=N")
```

**O passo 6 e o menos obvio e o mais facil de perder.** Sem ele, um processo reiniciado
emitiria sequencia 1 de novo para leituras novas, e o consumidor as descartaria como
duplicatas de algo que ja tinha recebido -- perda de dado causada pelo proprio mecanismo
que existe para evitar perda. Por isso `make_source` devolve `SelectedSource`, que carrega
o ponteiro para o `SequenceGenerator` de dentro do adaptador: a porta `ReadingSource`,
corretamente, nao expoe esse detalhe, e a composicao precisa dele.

**O passo 7 nao abre socket.** A conexao e preguicosa: quem conecta e o primeiro
`publish()` que tiver algo a entregar. Um coletor que subisse sem broker no ar e falhasse
na inicializacao seria inutil justamente no cenario para o qual foi feito.

### 4.3 O laco

```text
para cada ciclo, enquanto !shutdown_requested():
  |- se config.max_cycles > 0 e ciclo >= max_cycles -> termina
  |- report = collector.run_cycle(config.max_readings_per_cycle)
  |- transicao de estado do uplink:
  |    caiu agora   -> log_warning("uplink indisponivel (...); fila crescendo, backlog=N")
  |    voltou agora -> log_info("uplink restabelecido; backlog=N")
  |- log_debug("ciclo=N coletadas=N publicadas=N backlog=N")
  +- se report.collected == 0 e report.published == 0:   ciclo ocioso
       |- publisher.keep_alive()          mantem a sessao viva no silencio do barramento
       +- sleep_for(config.cycle_interval)
```

Tres decisoes visiveis nesse bloco:

- **Log por transicao, nao por ciclo.** Um aviso a cada 200 ms com o broker fora do ar
  encheria o journal em minutos e esconderia o momento em que a rede voltou, que e a unica
  informacao que alguem procura depois.
- **Dormir so quando o ciclo nao teve trabalho.** Com backlog para escoar, pausar
  atrasaria a recuperacao justamente depois de a rede voltar.
- **Ping no ciclo ocioso.** Ciclo ocioso e exatamente quando o broker deixa de ver trafego
  nosso e comeca a contar o keep-alive; a chamada e barata e so faz algo quando o prazo se
  aproxima.

### 4.4 O ciclo -- `Collector::run_cycle`

```text
run_cycle(max_readings)
  |- collect(max_readings)
  |    repete ate max_readings ou ate a fonte devolver nullopt:
  |      source_->next_reading()  ->  queue_->push(reading)
  |
  +- flush(max_readings)
       repete ate max_readings ou ate a fila esvaziar:
         pending = queue_->peek()
         se !publisher_->publish(pending):
             report.uplink_failed = true
             PARA o ciclo                <-- nao pula para a proxima leitura
         queue_->ack(pending)
       report.backlog = queue_->depth()
```

**Parar na primeira falha e regra, nao detalhe.** Seguir tentando as proximas entregaria
fora de ordem e, com o broker fora do ar, gastaria um timeout de rede por leitura da fila
inteira a cada ciclo. Parar preserva a ordem por equipamento e transforma queda de rede em
fila que cresce -- o comportamento documentado.

**`collect` antes de `flush`, sempre.** Leitura nova entra na fila antes de qualquer
tentativa de publicacao, e nunca fica presa em memoria esperando a rede.

---

## 5. Quem conversa com quem

Tabela de acoplamento real, por simbolo. Ler de cima para baixo da o fluxo; ler uma linha
diz exatamente onde procurar.

| Quem chama | O que chama | Por que |
|---|---|---|
| `main` | `app::parse_config` | traduzir argumentos em `Config` |
| `main` | `run` | executar com a configuracao pronta |
| `run` | `platform::set_debug_enabled`, `install_shutdown_handlers` | log e sinais antes de abrir recurso |
| `run` | `domain::Equipment` (construtor) | validar a identidade antes de tudo |
| `run` | `JournalReadingQueue` (construtor) | abrir o arquivo e recuperar pendentes |
| `run` | `make_source` | escolher o adaptador de aquisicao |
| `make_source` | `SocketCanReadingSource` ou `SimulatedReadingSource` | unico ponto que conhece os concretos |
| `make_source` | `demonstration_frames` | quadros da fonte simulada |
| `run` | `restore_sequences` | ligar o disco ao numerador |
| `restore_sequences` | `queue.recovered()`, `sequences.observe()` | elevar a marca d'agua |
| `run` | `MqttReadingPublisher` (construtor) | guardar opcoes de uplink |
| `run` | `Collector::run_cycle` | um ciclo de coleta e escoamento |
| `run` | `publisher.keep_alive()`, `publisher.last_error()`, `publisher.disconnect()` | manter e encerrar a sessao |
| `Collector::collect` | `ReadingSource::next_reading`, `ReadingQueue::push` | fonte -> fila |
| `Collector::flush` | `ReadingQueue::peek`, `ReadingPublisher::publish`, `ReadingQueue::ack`, `ReadingQueue::depth` | fila -> broker -> fila |
| `SocketCanReadingSource::next_reading` | `fill_buffer`, `SequenceGenerator::next` | quadros -> sinais -> `Reading` |
| `SocketCanReadingSource::fill_buffer` | `::read`, `to_can_frame`, `decode_frame`, `is_would_block` | socket -> `DecodedSignal` |
| `SimulatedReadingSource::next_reading` | `advance`, `decode_frame`, `SequenceGenerator::next` | lista fixa -> `Reading` |
| `acquisition::decode_frame` | `decode_header`, `find_pgn_definition`, `read_field` | identificador + bytes -> SPN e valor |
| `JournalReadingQueue::push` | `to_journal_record`, `append_line` | grava antes de aceitar |
| `JournalReadingQueue::ack` | `append_line`, `compact` | marca e, no limite, reescreve |
| `JournalReadingQueue::replay` | `parse_push_line`, `compact`, `ftruncate` | disco -> `pending_` |
| `JournalReadingQueue` (construtor) | `sync_directory`, `replay` | durabilidade do proprio nome do arquivo |
| `append_line` | `format_push_line`, `write_all`, `::fsync` | uma linha completa e durada |
| `format_push_line` / `parse_push_line` | `platform::crc32`, `parse_fixed_hex` | integridade por linha |
| `parse_push_line` | `serialization::parse_journal_record` | so depois do CRC conferir |
| `parse_journal_record` | `scan_unsigned`, `parse_iso8601_utc`, `Equipment`, `Spn`, `Reading` | texto -> dominio |
| `MqttReadingPublisher::publish` | `ensure_connected`, `to_mqtt_payload`, `encode_publish`, `send_all`, `receive_packet`, `decode_puback` | entrega confirmada |
| `MqttReadingPublisher::keep_alive` | `encode_pingreq`, `send_all`, `receive_packet`, `is_pingresp` | sessao viva sem trafego |
| `MqttReadingPublisher::open_connection` | `::getaddrinfo`, `::connect`, `encode_connect`, `decode_connack` | conexao com prazo |
| `send_all` / `receive_exactly` | `wait_ready` -> `poll_until` -> `::poll` | prazo da operacao inteira, nao por chamada |
| `Reading::mqtt_topic` | `Equipment::topic_name` | `dauer/` + `fleet/id` |
| `app::parse_config` | `platform::parse_exact`, `takes_value` | numeros com limite por tipo; nome antes de valor |

**Ninguem chama para tras.** `domain/` nao chama `queue/`, `queue/` nao chama `uplink/`,
e nenhum dos tres chama `app/`. As setas apontam sempre para dentro ou para o lado.

---

## 6. Estado que sobrevive entre chamadas

Toda variavel que guarda estado, quem escreve e quem le. Esta e a lista para consultar
quando um comportamento parece nao ter causa visivel.

### `JournalReadingQueue` -- `include/dauercollect/queue/journal_reading_queue.hpp`

| Membro | Tipo | Quem escreve | Quem le | O que significa |
|---|---|---|---|---|
| `options_` | `Options` | construtor | tudo | caminho, limite de compactacao, `sync_on_write` |
| `descriptor_` | `int` | construtor, `compact`, destrutor | `append_line`, `replay` | descritor aberto; `-1` quando fechado |
| `pending_` | `deque<Reading>` | `push`, `ack`, `replay` | `peek`, `depth`, `recovered`, `compact` | **a fila viva**; espelha o que o disco diz |
| `acks_since_compaction_` | `size_t` | `ack`, `compact` | `ack` | dispara a compactacao no limite |
| `discarded_on_open_` | `size_t` | `replay` | `discarded_on_open()`, `run` | **bytes** cortados do fim, nao registros |

`Options` completo: `path` (o arquivo; o diretorio precisa existir), `compaction_threshold`
(padrao 1024 marcas de `ack`), `sync_on_write` (padrao ligado -- e o que faz "aceitou"
significar "sobrevive a queda de energia").

### `MqttReadingPublisher` -- `include/dauercollect/uplink/mqtt_reading_publisher.hpp`

| Membro | Tipo | Quem escreve | Quem le | O que significa |
|---|---|---|---|---|
| `options_` | `Options` | construtor | tudo | host, porta, credenciais, prazos, keep-alive |
| `descriptor_` | `int` | `open_connection`, `fail`, `disconnect` | `is_connected`, `publish`, `keep_alive` | socket; `-1` desconectado |
| `packet_identifier_` | `uint16_t` | `next_packet_identifier` | `publish` | 1..65535, pula o zero reservado |
| `last_error_` | `string` | `fail`, `publish`, `open_connection`, `keep_alive` | `last_error()`, log do laco | motivo da ultima falha |
| `last_activity_` | `steady_clock::time_point` | `open_connection`, `publish`, `keep_alive` | `keep_alive` | quando algo saiu por esta conexao |

`last_activity_` usa `steady_clock` e nao `system_clock` de proposito: um ajuste de relogio
(NTP, fuso) nao pode nem adiantar o ping nem, pior, adia-lo para depois do prazo do broker.

### `SocketCanReadingSource`

| Membro | Quem escreve | O que significa |
|---|---|---|
| `descriptor_` | construtor, destrutor | socket `AF_CAN` nao bloqueante |
| `sequences_` | `next_reading` | numerador; exposto por `sequences()` para o replay |
| `ready_` | `fill_buffer`, `next_reading` | sinais ja decodificados, esperando virar `Reading` |
| `ignored_frames_` | `fill_buffer` | quadros de PGN que este projeto nao decodifica |

`ignored_frames()` e diagnostico de campo: numero alto com zero leituras significa
barramento vivo e tabela de PGN incompleta, que e um problema muito diferente de cabo
solto.

### `SimulatedReadingSource`

| Membro | O que significa |
|---|---|
| `frame_index_` | quadro atual na lista |
| `tick_` | quadros entregues **desde o inicio**, sem reiniciar quando a lista da a volta |
| `signal_index_` | sinal atual dentro do quadro |
| `current_signals_` | sinais do quadro atual |
| `release_at_` | quando o quadro atual pode sair, se `paced` |
| `exhausted_` | fim definitivo da fonte |

`tick_` e separado de `frame_index_` porque com `repeat` ligado usar o indice para calcular
o instante faria a segunda volta repetir os timestamps da primeira, e o coletor publicaria
leituras novas com hora antiga.

### Estado global

Dois, os dois justificados:

| Onde | Simbolo | Por que e global |
|---|---|---|
| `src/platform/signal_handling.cpp` | `volatile sig_atomic_t shutdown_flag` | e o unico tipo que a linguagem garante ser seguro escrever de dentro de um tratador de sinal; um estatico local exigiria chamada de funcao dentro do tratador, que nao e operacao segura nesse contexto |
| `src/platform/logging.cpp` | `debug_flag()` (estatico local) | nasce na primeira chamada e so pode ser tocado pelas duas funcoes do arquivo |

### `SequenceGenerator`

Um unico membro, `last_by_equipment_` (`std::map<Equipment, Reading::Sequence>`), e as tres
operacoes que o tocam: `next()` pre-incrementa (a primeira sequencia e 1, zero fica
reservado para "nunca emitiu"), `observe()` toma o maximo (replay reordenado nao pode fazer
o contador andar para tras), `last_issued()` le.

---

## 7. Formatos

### 7.1 Identificador CAN de 29 bits -> PGN

```text
 28..26   25    24    23..16      15..8      7..0
priority  EDP   DP   PDU Format  PDU Spec  Source Address
```

`PGN = (EDP << 17) | (DP << 16) | (PF << 8) | PS`, com **uma excecao**: quando `PF < 240` o
quadro e enderecado (PDU1) e `PS` e o **destino**, nao parte do PGN. Incluir o destino faria
cada par de nos parecer um grupo de parametros diferente, e nenhuma tabela casaria.

Implementado em `src/acquisition/j1939.cpp:decode_header`.

### 7.2 PGN suportados na V1.0

Todos de difusao (PDU2) e com SPN alinhado a byte, o que evita trazer extracao a nivel de
bit antes de existir um caso que a exija.

| PGN | Nome | SPN | Offset | Bytes | Parametro |
|---|---|---|---|---|---|
| 61444 | EEC1 | 513 | 2 | 1 | torque atual do motor |
| 61444 | EEC1 | 190 | 3 | 2 | rotacao do motor |
| 65262 | ET1 | 110 | 0 | 1 | temperatura do arrefecimento |
| 65262 | ET1 | 174 | 1 | 1 | temperatura do combustivel |
| 65263 | EFL/P1 | 98 | 2 | 1 | nivel de oleo |
| 65263 | EFL/P1 | 100 | 3 | 1 | pressao de oleo |
| 65266 | LFE | 183 | 0 | 2 | consumo de combustivel |
| 65276 | DD | 96 | 1 | 1 | nivel do tanque |

Campos multibyte sao lidos em **little-endian**. O byte mais significativo igual a `0xFF`
significa "parametro nao disponivel" e `0xFE` significa "erro do sensor"; nos dois casos o
campo e descartado em vez de virar medida -- publicar esses codigos mandaria 255 graus de
temperatura para o broker toda vez que um sensor faltasse.

**O valor permanece bruto.** SPN 190 com `raw_value` 12000 sao 1500 rpm a 0,125 rpm/bit,
mas a conversao e responsabilidade do consumidor. Escalar aqui perderia informacao de forma
irreversivel.

### 7.3 Journal

Arquivo de texto append-only, uma linha por operacao:

```text
P 3fa8c1d2 {"fleet":"fazenda-norte","equipment":"colheitadeira-01","spn":190,"raw_value":12000,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42}
A
```

| Elemento | Regra |
|---|---|
| `P` | enfileira; seguido de espaco, CRC-32 em 8 digitos hex minusculos, espaco, registro JSON |
| `A` | confirma que a primeira pendente saiu; linha de um caractere |
| CRC | sobre o registro JSON apenas, conferido **antes** do parse |
| ordem | posicional; `A` nao diz qual leitura confirmou porque `peek()` so entrega a primeira |

O registro JSON carrega `fleet` e `equipment`, que o payload MQTT nao carrega: em disco nao
existe topico, e sem eles o processo reiniciado nao saberia para onde publicar o pendente.

`parse_journal_record` e um leitor do formato proprio, e nao um parser JSON de proposito
geral. Aceita espaco em branco e ordem de chaves livre; **recusa** escape, aninhamento,
numero fracionario, zero a esquerda, sinal, chave repetida, chave desconhecida e chave
faltando. Registro fora do formato e dado corrompido em disco, nao erro de programacao:
a resposta e `std::nullopt` e cabe a fila decidir.

### 7.4 Contrato MQTT

```text
topico:   dauer/{fleet}/{equipment}
payload:  {"spn":190,"raw_value":12000,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42}
QoS:      1
RETAIN:   desligado
```

A identidade fica **so** no topico. Repeti-la no corpo criaria duas fontes de verdade que
podem divergir. `RETAIN` desligado porque em telemetria mensagem retida vira dado velho
servido como se fosse atual.

O timestamp e ISO 8601 UTC com exatamente tres digitos de milissegundo, truncado para baixo
-- o instante formatado jamais e posterior ao instante da aquisicao.

### 7.5 Pacotes MQTT implementados

Um coletor so publica: nao assina topico, nao recebe mensagem. Isso reduz o protocolo a:

| Pacote | Funcao no codec | Direcao |
|---|---|---|
| CONNECT | `encode_connect` | envia |
| CONNACK | `decode_connack` | recebe |
| PUBLISH | `encode_publish` | envia |
| PUBACK | `decode_puback` | recebe |
| PINGREQ | `encode_pingreq` | envia |
| PINGRESP | `is_pingresp` | recebe |
| DISCONNECT | `encode_disconnect` | envia |

O comprimento restante e um varint de 7 bits por byte, ate quatro bytes (268 435 455).
Errar essa codificacao e o modo classico de um cliente MQTT escrito a mao funcionar em
teste e falhar em campo: payloads pequenos cabem em um byte e escondem o erro ate a
primeira mensagem com mais de 127 bytes. `tests/uplink_tests.cpp` cobre as nove fronteiras.

---

## 8. Funcionalidades, uma a uma

### 8.1 Aquisicao por SocketCAN

Abre `AF_CAN`/`CAN_RAW` **nao bloqueante** e vincula a interface nomeada. Nao bloqueante
porque a porta promete "a proxima leitura, *se houver*": uma leitura bloqueante impediria o
mesmo laco de escoar a fila enquanto o barramento estivesse quieto.

Interface inexistente lanca `std::runtime_error` na construcao -- sem barramento nao ha o
que coletar, e seguir em silencio produziria um coletor que nunca coleta e nunca reclama.

Descarta quadro que nao seja estendido, de erro ou RTR: J1939 usa exclusivamente
identificador de 29 bits, e um quadro padrao no mesmo barramento pertence a outro
protocolo.

`frames_per_batch` (padrao: o mesmo `--max-readings`) limita quantos quadros um ciclo le do
socket. O teto conta quadros **efetivamente lidos**, nao voltas do laco: uma sequencia de
`EINTR` nao pode consumir o orcamento do ciclo e devolver o controle sem ter lido nada.

### 8.2 Aquisicao simulada

Reproduz uma lista fixa de quadros, sem barramento nenhum. Sem relogio interno nem
aleatoriedade: o instante de cada leitura vem de `start + step * tick`, nunca de `now()`.
Um teste que dependesse do relogio da maquina falharia de vez em quando, e um teste que
falha de vez em quando ensina a ignorar falha.

Duas opcoes mudam o comportamento:

- `repeat`: ao chegar ao fim da lista, recomeca em vez de se esgotar.
- `paced`: entrega no ritmo de `step`, medido em `steady_clock`. Desligado nos testes;
  ligado no binario, porque uma fonte sem ritmo produz mais rapido do que o uplink escoa e
  o backlog nunca chega a zero -- o oposto do que um barramento real faz.

O construtor decide de uma vez se a lista rende algum sinal. Com `repeat` ligado, uma lista
em que nenhum quadro rende sinal giraria para sempre; decidir na construcao mantem
`next_reading` incapaz de travar.

### 8.3 Fila duravel

Quatro mecanismos, cada um resolvendo um modo de falha distinto:

| Mecanismo | Modo de falha que cobre |
|---|---|
| append-only | queda no meio da escrita deixa o arquivo truncado, nunca inconsistente |
| CRC por registro | setor meio gravado que devolve JSON valido mas conteudo trocado |
| recuperacao com corte | rabo invalido que faria toda abertura futura parar no mesmo ponto |
| compactacao atomica (`fsync` + `rename` + `fsync` do diretorio) | queda no meio da reescrita |

Somados aos dois `fsync` de percurso: **um por registro** (`sync_on_write`, que faz
"aceitou a leitura" significar "sobrevive a queda de energia", nao apenas "chegou no cache
do sistema") e **um do diretorio na abertura** (uma entrada de diretorio recem-criada vive
no cache; sem sincroniza-la, uma queda logo apos o primeiro `push` levaria junto o proprio
nome do journal).

A recuperacao e idempotente: o rabo invalido e cortado com `ftruncate`, entao a segunda
abertura nao encontra residuo nenhum. `discarded_on_open()` reporta quantos **bytes**
foram cortados, e o laco principal transforma isso em `log_warning` -- e exatamente o tipo
de evento que precisa aparecer no log em vez de ser absorvido.

Na abertura, se houve `ack` no replay, o arquivo e compactado: as marcas ja aplicadas sao
peso morto, e sem essa limpeza reinicios sucessivos herdariam o historico inteiro para
sempre. Um journal so de pendentes ja esta na forma minima e nao e reescrito.

`ack` confirma **apenas a frente, e apenas se for a mesma leitura**. Um `ack` fora de ordem
e ignorado em vez de descartar a frente: descartar perderia uma leitura aceita, que e o
unico erro que este projeto trata como inaceitavel.

### 8.4 Uplink MQTT

Cliente proprio sobre socket TCP, sem biblioteca de terceiro. A regra que organiza a classe
inteira: **`publish` nunca lanca.** A porta promete `false` quando a entrega falha, e o
coletor conta com isso para transformar broker fora do ar em fila que cresce. Excecao
vazando dali derrubaria o processo exatamente no cenario que o projeto existe para
sobreviver.

| Comportamento | Como |
|---|---|
| conexao preguicosa | `publish` conecta se preciso; `keep_alive` nunca abre conexao |
| auto-recuperacao | qualquer erro fecha o socket, e a proxima tentativa reconecta |
| prazo por operacao | `poll` sobre o prazo inteiro, nao `SO_RCVTIMEO` por chamada |
| todos os enderecos | percorre o retorno de `getaddrinfo`, nao so o primeiro |
| `connect` nao bloqueante | host sem rota so desistiria depois de ~2 min do timeout do TCP |
| `MSG_NOSIGNAL` + `SIGPIPE` ignorado | escrita em conexao fechada vira erro, nao morte |
| PUBACK conferido | aceita so o identificador *deste* pacote, nunca qualquer PUBACK |
| keep-alive | PINGREQ na metade do prazo anunciado no CONNECT |

Duas dessas merecem o porque explicito:

**Prazo por operacao, e nao por chamada de socket.** Com timeout por chamada, um broker que
mandasse um byte por vez renovaria o prazo indefinidamente e a operacao nunca terminaria.

**PUBACK conferido pelo identificador.** Aceitar qualquer PUBACK confirmaria uma leitura
pela entrega de outra, e a fila descartaria algo que o broker nunca recebeu.

`clean_session` fica ligado: a durabilidade deste projeto mora na fila em disco, nao na
sessao do broker. Depender do broker guardar estado por nos criaria uma segunda fonte de
verdade justamente para o dado que a primeira ja garante.

### 8.5 Log, sinais e servico

O log sai em **stderr** com prefixo `<N>` de prioridade. Sob systemd, stderr ja vai para o
journal, com rotacao, carimbo e limite de tamanho resolvidos; um arquivo proprio recriaria
tudo isso pior. O prefixo e a convencao que o journald usa para extrair a prioridade, entao
`journalctl -u dauercollect -p warning` funciona sem nenhuma biblioteca de log.

| Nivel | Prefixo | Usado para |
|---|---|---|
| Error | `<3>` | falha fatal na inicializacao |
| Warning | `<4>` | uplink caiu; bytes descartados na abertura do journal |
| Info | `<6>` | inicio, encerramento, uplink restabelecido |
| Debug | `<7>` | um resumo por ciclo; so com `--debug` |

O tratador de sinal **so marca uma flag**. E a unica coisa segura de fazer dentro de um
sinal: alocar memoria, escrever em stream ou gravar em arquivo de dentro do tratador pode
pegar um `malloc` no meio de uma operacao e travar o processo. Quem desliga de fato e o
laco principal, que consulta `shutdown_requested()` entre ciclos. `SA_RESTART` fica
desligado de proposito, para que o sinal interrompa uma espera em `poll` agora e nao no fim
do proximo timeout.

A unidade em `packaging/dauercollect.service` traz `Restart=always` (em campo nao ha quem
perceba o servico parado; a fila duravel torna o reinicio seguro), `StateDirectory`,
`DynamicUser`, `ProtectSystem=strict`, `SystemCallFilter=@system-service` e
`RestrictAddressFamilies=AF_CAN AF_INET AF_INET6 AF_UNIX` -- `AF_CAN` e obrigatorio e nao
esta no conjunto usual; sem ele o socket falha na criacao.

---

## 9. Configuracao: da flag ao consumidor

Cada opcao, o campo de `Config` que preenche e quem de fato a consome. Tudo tem padrao
utilizavel: rodar sem argumento nenhum produz um coletor funcional com fonte simulada.

| Flag | Campo | Padrao | Quem consome |
|---|---|---|---|
| `--source` | `source` | `simulated` | `make_source` |
| `--can-interface` | `can_interface` | `vcan0` | `SocketCanReadingSource::Options::interface_name` |
| `--fleet` | `fleet` | `fazenda-norte` | `Equipment` -> topico e registro do journal |
| `--equipment` | `equipment` | `colheitadeira-01` | idem |
| `--journal` | `journal_path` | `dauercollect.journal` | `JournalReadingQueue::Options::path` |
| `--no-sync` | `sync_on_write` | ligado | `JournalReadingQueue::Options::sync_on_write` |
| `--broker-host` | `broker_host` | `127.0.0.1` | `MqttReadingPublisher::Options::host` |
| `--broker-port` | `broker_port` | `1883` | `Options::port` |
| `--client-id` | `client_id` | `dauercollect` | `Options::client_id` |
| `--username` | `username` | vazio | `Options::username` |
| `--password` | `password` | vazio | `Options::password` |
| `--cycle-interval-ms` | `cycle_interval` | `200` | `sleep_for` no ciclo ocioso |
| `--max-readings` | `max_readings_per_cycle` | `256` | **dois consumidores**: `Collector::collect`/`flush` e `frames_per_batch` |
| `--max-cycles` | `max_cycles` | `0` (sem limite) | condicao de parada do laco |
| `--debug` | `debug` | desligado | `platform::set_debug_enabled` |
| `--help` | -- | -- | imprime `usage_text()` e sai com sucesso |

Tres regras de validacao que valem registrar:

- **Limite por tipo, nao por 64 bits.** `--broker-port 70000` e recusado, nao truncado para
  4464. `parse_exact<Integer>` confere contra `numeric_limits<Integer>::max()`.
- **Nome antes de valor.** Uma opcao inexistente e reportada como desconhecida mesmo
  quando aparece no fim da linha, em vez de virar "exige um valor" -- as duas falhas se
  parecem na linha de comando e nao se parecem em nada para quem le a mensagem.
- **Erro devolvido, nao lancado.** Argumento errado e uso incorreto, e a resposta util e
  uma mensagem mais o texto de ajuda.

---

## 10. Build, testes e portoes

Nenhuma dependencia externa: o build nao baixa nada. Requisitos sao CMake 3.25+, Ninja,
compilador C++23 e -- para os portoes estaticos -- clang-format e clang-tidy 19+.

| Comando | O que faz |
|---|---|
| `cmake --workflow --preset debug` | configura, compila e testa |
| `cmake --workflow --preset debug-clang` | o mesmo sob clang, para pegar divergencia de compilador |
| `cmake --workflow --preset debug-asan` | address + undefined sanitizer |
| `cmake --workflow --preset release` | `-O3 -DNDEBUG`, mesmos avisos como erro |
| `cmake --workflow --preset gates` | build, testes e os dois portoes estaticos |
| `cmake --workflow --preset debug-hardened` | libstdc++ em modo depuracao, FORTIFY, pilha endurecida |
| `cmake --workflow --preset debug-valgrind` | cada teste sob Valgrind memcheck |
| `cmake --workflow --preset coverage` | build instrumentado; o relatorio sai de `ci/jobs/coverage.sh` |
| `ctest --preset debug -L unit` | so as suites de unidade |
| `ctest --preset debug -L integration` | so o teste de queda |
| `ci/run-local.sh pr` | o conjunto do PR, na imagem fixada da CI |

`ci/run-local.sh` existe porque a CI roda sobre o GCC 14 e o clang 18 do Ubuntu 24.04 e a
maquina de desenvolvimento raramente e essa. Os jobs sao scripts em `ci/jobs/`, executados
na imagem de `ci/image/`; o GitHub Actions chama o mesmo script, entao nao existe uma
segunda descricao dos jobs que possa divergir da primeira.

### Suites

| Suite | Arquivo | Rotulos | O que cobre |
|---|---|---|---|
| `domain_tests` | `tests/domain_tests.cpp` | `unit;domain` | identidade, sequencia, timestamp com ida e volta |
| `serialization_tests` | `tests/serialization_tests.cpp` | `unit;serialization` | os dois formatos e as recusas do leitor |
| `queue_tests` | `tests/queue_tests.cpp` | `unit;queue` | contrato comum das duas filas, CRC, truncamento, compactacao |
| `acquisition_tests` | `tests/acquisition_tests.cpp` | `unit;acquisition` | PGN, PDU1 vs PDU2, little-endian, marcadores 0xFF/0xFE |
| `uplink_tests` | `tests/uplink_tests.cpp` | `unit;uplink` | pacotes MQTT byte a byte e fronteiras do varint |
| `app_tests` | `tests/app_tests.cpp` | `unit;app` | o ciclo inteiro, incluindo broker fora do ar; parsing |
| `crash_safety_tests` | `tests/crash_safety_tests.cpp` | `integration;durability` | `SIGKILL` em voo, quatro pontos diferentes |

O contrato comum de fila e escrito uma vez e rodado duas, sobre as duas implementacoes: e o
que impede a fila em memoria e a duravel de divergirem em silencio, que arruinaria seu uso
como substitutas uma da outra nos testes.

`crash_safety_tests` cria um processo que grava no journal e avisa o pai a cada `push`
confirmado, mata com `SIGKILL` apos 3, 17, 41 e 96 confirmacoes, reabre o arquivo e
verifica que **toda leitura ja confirmada volta do disco, na ordem e com o mesmo
conteudo**. Variar o ponto da morte importa: um ponto fixo testaria uma unica posicao de
escrita e poderia passar por sorte. O teste prova durabilidade contra queda do *processo*;
o `fsync` estende a garantia para queda de energia, que nenhum teste em software simula.

### Por que os portoes reprovam de verdade

- `-Werror` com `-Wconversion`, `-Wsign-conversion`, `-Wold-style-cast`,
  `-Wnull-dereference`, `-Wnon-virtual-dtor` e mais.
- `clang-tidy` com `WarningsAsErrors: '*'` e `HeaderFilterRegex` casando caminho absoluto
  -- com a regex ancorada em `^include/`, todo aviso dentro dos headers sumiria em silencio.
- Sanitizers com `-fno-sanitize-recover=all`, porque por padrao o UBSan imprime o
  diagnostico e deixa o processo terminar com codigo 0, e o CTest reportaria PASS.
- Versao fixa de `clang-format` e `clang-tidy` na CI, senao o mesmo arquivo passa numa
  maquina e reprova em outra.

### Bancada sem hardware

```bash
sudo scripts/vcan-demo.sh setup   # cria vcan0, uma vez por boot
scripts/vcan-demo.sh run          # broker em container, quadros J1939 reais, coleta
scripts/vcan-demo.sh offline      # broker cai no meio; o backlog escoa quando volta
scripts/mqtt-e2e-check.sh 127.0.0.1 1883   # so o uplink, contra um broker existente
```

---

## 11. Invariantes e o que os sustenta

Cada invariante do projeto e o mecanismo concreto que o mantem. Quebrar qualquer um deles
e uma regressao, nao uma escolha de implementacao.

| # | Invariante | O que o sustenta |
|---|---|---|
| 1 | Leitura aceita nao pode sumir silenciosamente | `push` grava e `fsync` **antes** de aceitar em memoria |
| 2 | A fila duravel e a fonte de verdade do que falta publicar | `flush` sempre le de `peek()`, nunca de um buffer paralelo |
| 3 | `ack` so acontece depois da confirmacao de publicacao | `Collector::flush` chama `ack` apenas apos `publish` devolver `true` |
| 4 | Broker offline aumenta a fila, nao derruba o processo | `publish` nunca lanca; falha interrompe o ciclo e o laco segue |
| 5 | Sequencia por equipamento nunca retrocede, nem apos reinicio | `restore_sequences` alimenta `observe()` antes de aceitar leitura nova |
| 6 | Build e testes funcionam por terminal | CMake e a fonte da verdade; nenhuma IDE e necessaria |

O invariante 5 e o mais facil de perder de vista porque depende de um passo na composicao,
nao numa classe: sem ele, o processo reiniciado emitiria sequencia 1 de novo e o consumidor
descartaria dado novo achando que era repeticao -- perda causada justamente pelo mecanismo
que existe para evitar perda.

---

## 12. O que foi exercitado nesta versao

Registro do que a V1.0 comprova, e por qual meio. Serve para separar "funciona" de "compila
e tem teste".

| Area | Como foi verificado |
|---|---|
| gcc debug, clang debug, sanitizers, release | os quatro workflows, 7/7 testes em cada |
| portoes estaticos | `check-format` e `tidy` com as versoes fixadas da CI |
| uplink contra broker real | `scripts/mqtt-e2e-check.sh` contra Mosquitto 2, topico e payload conferidos |
| caminho SocketCAN completo | `scripts/vcan-demo.sh run` em `vcan0`, quadros J1939 reais -> broker |
| resiliencia a broker fora do ar | `scripts/vcan-demo.sh offline`: 20 registros em disco, escoados em ordem |
| retomada de sequencia apos reinicio | processo reiniciado sobre journal existente continua a numeracao |
| durabilidade sob `SIGKILL` | `crash_safety_tests`, quatro pontos de morte, tambem sob sanitizers |
| keep-alive MQTT | conexao ociosa alem de 1,5x o prazo sobrevive e a publicacao seguinte confirma |
| unidade systemd | validada com `systemd-analyze verify`; execucao sob o endurecimento declarado, com o prefixo `<N>` filtrando por `journalctl -p` |
| caminhos de erro do binario | opcao desconhecida, valor faltando, porta fora de faixa, identidade invalida, interface CAN inexistente, journal inacessivel |

### Limitacao conhecida

A fila **nao tem teto**: a compactacao remove marcas de `ack`, nao pendentes, e nada limita
tamanho, idade ou profundidade. Broker inacessivel por tempo suficiente enche o disco, o
`push` falha, e o coletor termina -- na queda de rede prolongada que ele existe para
atravessar. Nao e descuido: qualquer teto obriga a decidir o que descartar, o que contraria
o invariante 1 e precisa ser desenhado. O raciocinio completo e as saidas possiveis estao em
[ARCHITECTURE.md](ARCHITECTURE.md#limitacao-conhecida-a-fila-nao-tem-teto).

### Fora do escopo da V1.0

Registrado para nao ser confundido com lacuna: metricas e Prometheus, dashboard, varios
equipamentos por processo, consumidor MQTT em Go, TLS no uplink e o DauerSim como fonte de
quadros. A ordem util de continuacao esta no fim de
[ARCHITECTURE.md](ARCHITECTURE.md#proxima-direcao).
