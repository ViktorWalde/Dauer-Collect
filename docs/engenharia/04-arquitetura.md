# 04 -- Arquitetura Alvo

Arquitetura para a continuacao do DauerCollect depois da V1.0. Responde ao diagnostico
([01](01-diagnostico.md)), cumpre os requisitos ([02](02-requisitos.md)) e trata cada modo de
falha do [03](03-modelo-de-falhas.md). Decisoes estruturais estao nos ADRs em
[`adr/`](adr/).

Status: **proposta para revisao**. Nada aqui foi implementado.

## 1. Principios

Derivados do modelo de falhas. Cada decisao abaixo cita o principio que a sustenta.

| # | Principio | Consequencia concreta |
|---|---|---|
| P1 | **Falha e estado, nao excecao.** | Cada componente tem maquina de estados de modo (Normal, Degradado-*, Sobrecarga, Encerrando), publicada. Erro de ambiente nunca termina processo. |
| P2 | **Toda fila tem teto e toda espera tem prazo.** | Nenhuma estrutura cresce sem limite configurado; nenhuma chamada bloqueia sem prazo monotonico. |
| P3 | **Pressao se propaga para tras ate um ponto de descarte declarado.** | Backpressure explicita; o unico lugar onde se descarta antes do aceite e o buffer da aquisicao, e la se conta. |
| P4 | **Quem le hardware nao espera ninguem.** | Aquisicao isolada em processo proprio, sem disco e sem rede. |
| P5 | **Um ponto de aceite, explicito.** | Dado e "aceito" quando o commit em grupo do armazenamento sincroniza (ADR-0003). Antes: perda limitada e contada. Depois: nenhuma, salvo a politica do teto. |
| P6 | **Estado duravel tem um unico dono.** | So o armazenamento escreve o log, o cursor de entrega e a marca d'agua da sequencia (ADR-0004). |
| P7 | **Nenhuma perda silenciosa.** | Toda perda vira contador + log por transicao + lacuna declarada no fluxo. |
| P8 | **Operacoes idempotentes e monotonicas entre componentes.** | Mensagens de controle carregam "ate onde" (maximo), nunca "mais um": duplicata e reordenacao nao causam dano. |
| P9 | **Isolamento por compartimento (bulkhead).** | Um processo por recurso instavel (CAN, disco, rede); a morte de um nao derruba os outros. |
| P10 | **Determinismo testavel.** | Relogio, barramento, disco e rede entram por portas; os testes usam adaptadores deterministicos (barramento em processo, relogio falso, disco com falha injetada). |

## 2. Contexto (C4 nivel 1)

```mermaid
flowchart LR
    ECU["ECUs da maquina<br/>(J1939)"] -- CAN --> DC["DauerCollect<br/>(gateway no alvo)"]
    Sim["DauerSim<br/>(bancada, SIL)"] -. vcan .-> DC
    DC -- "MQTT 3.1.1 QoS 1 + TLS" --> Broker["Broker MQTT"]
    Broker --> Consumer["Consumidor/backend"]
    Ops["Operador<br/>(journalctl, systemctl)"] --> DC
```

Nada muda nas fronteiras externas: CAN entra, MQTT sai. O que muda e o interior.

## 3. Conteineres (C4 nivel 2)

Tres processos, cada um dono de um recurso instavel, ligados por um **barramento DDS restrito
ao host** (ADR-0001) e por um **log segmentado em disco** (ADR-0002).

```mermaid
flowchart LR
    subgraph host["Alvo Linux (um host)"]
        direction LR
        ACQ["dc-acquire<br/>CAN -> observacoes<br/>sem disco, sem rede"]
        STO["dc-store<br/>aceite, sequencia,<br/>log segmentado"]
        UPL["dc-uplink<br/>MQTT/TLS,<br/>janela em voo"]
        LOG[("log segmentado<br/>+ cursor duravel")]
        SD["systemd<br/>watchdog + restart"]

        ACQ -- "ObservationBatch" --> STO
        STO -- "Accepted" --> ACQ
        STO -- "Committed" --> UPL
        UPL -- "Delivered" --> STO
        STO -- escreve --> LOG
        UPL -- "le (somente leitura)" --> LOG
        ACQ & STO & UPL -- "HealthStatus" --> BUS(("DDS local"))
        SD -. supervisiona .- ACQ & STO & UPL
    end
    CAN["can0"] --> ACQ
    UPL --> BRK["Broker"]
```

| Processo | Dono de | Nunca toca | Morre -> efeito nos outros |
|---|---|---|---|
| `dc-acquire` | socket CAN, relogio, decodificacao | disco, rede externa | store e uplink seguem; observacoes do intervalo sao perdidas e **contadas** no reinicio (lacuna de aquisicao) |
| `dc-store` | log, cursor, sequencia, teto | CAN, rede externa | acquire retem lotes nao aceitos no buffer limitado e reenvia; uplink segue drenando o que ja esta no log |
| `dc-uplink` | conexao MQTT, TLS, credencial | CAN, escrita no log | acquire e store seguem; backlog cresce no disco ate o teto |

Por que processos e nao threads: P9. Um defeito de memoria no parser TLS ou no cliente MQTT
nao pode corromper a memoria de quem esta escrevendo o log. O custo (tres binarios, IPC) e
pago pelo DDS, que ja entrega contrato tipado, deteccao de vida e prazo.

Para bancada e testes existe ainda o **modo monoprocesso** (`dauercollect`): os tres
componentes no mesmo processo, ligados pelo adaptador de barramento em memoria. Mesmo codigo
de componente, outra composicao (P10).

## 4. Barramento de eventos (DDS)

### 4.1 Papel do DDS e o que ele nao faz

O DDS e o **plano de controle e de transferencia curta**: leva lotes de observacao da
aquisicao ao armazenamento, e eventos de progresso, saude e estado entre os tres processos.

Ele **nao** e o armazenamento duravel. O servico de durabilidade `TRANSIENT`/`PERSISTENT` do
DDS nao substitui um log com `fsync`, CRC e recuperacao testada contra corte de energia; e
manter dias de backlog no historico do DDS colocaria o backlog em RAM, que e o defeito D-04.
O dado de longo prazo vive no log (ADR-0002).

### 4.2 Topicos

Tipos definidos em IDL versionada (`idl/dauer/`), um modulo por versao de contrato. Codigo
gerado vive so no diretorio de build.

| Topico | De -> Para | Chave | Conteudo |
|---|---|---|---|
| `dauer::acq::ObservationBatch` | acquire -> store | `acquire_instance` | `batch_id` (crescente por instancia), `boot_id`, observacoes (PGN, SA, SPN, valor bruto, monotonico, parede, qualidade do relogio), descartes desde o lote anterior por causa |
| `dauer::store::Accepted` | store -> acquire | `acquire_instance` | maior `batch_id` aceito (duravel) |
| `dauer::store::Committed` | store -> uplink | `equipment` | maior sequencia duravel, menor nao entregue, bytes do log, lacunas abertas |
| `dauer::uplink::Delivered` | uplink -> store | `equipment` | maior sequencia do **prefixo contiguo** entregue |
| `dauer::health::Status` | todos -> todos | `component` | modo, causa, contadores, instante monotonico |

Todos os eventos de progresso sao **monotonicos** (P8): carregam "ate onde", e o receptor
aplica `max`. Duplicata, reordenacao e reentrega depois de reinicio sao inofensivas.

### 4.3 QoS por topico

| Topico | Reliability | History | Resource limits | Durability | Deadline | Liveliness |
|---|---|---|---|---|---|---|
| `ObservationBatch` | RELIABLE | KEEP_ALL | 64 lotes [provisorio] | VOLATILE | 1 s (lote vazio conta) | AUTOMATIC, lease 2 s |
| `Accepted` | RELIABLE | KEEP_LAST 1 | 1 por instancia | TRANSIENT_LOCAL | -- | AUTOMATIC, lease 2 s |
| `Committed` | RELIABLE | KEEP_LAST 1 | 1 por equipamento | TRANSIENT_LOCAL | 1 s | AUTOMATIC, lease 2 s |
| `Delivered` | RELIABLE | KEEP_LAST 1 | 1 por equipamento | TRANSIENT_LOCAL | -- | AUTOMATIC, lease 2 s |
| `health::Status` | RELIABLE | KEEP_LAST 1 | 1 por componente | TRANSIENT_LOCAL | 2 s | AUTOMATIC, lease 3 s |

Por que cada escolha, em uma linha:

- **KEEP_ALL + RESOURCE_LIMITS** no unico topico de dados: o escritor bloqueia (com prazo)
  quando o armazenamento atrasa -- e o mecanismo de backpressure (P3), com teto (P2);
- **KEEP_LAST 1 + TRANSIENT_LOCAL** nos eventos de progresso: um processo que reinicia
  recebe o ultimo estado ao entrar, sem replay de historico, e o valor e monotonico;
- **DEADLINE** nos topicos periodicos: "parou de publicar" vira evento (`deadline missed`),
  nao silencio -- detecta travamento mesmo com o processo vivo;
- **LIVELINESS** com lease curto: morte de processo detectada em segundos, independente do
  systemd.

### 4.4 Isolamento do barramento

O barramento so existe dentro do host (RNF-50, F-44): descoberta sem multicast, peers
restritos a localhost, interface `lo` (ou memoria compartilhada), dominio DDS dedicado. A
configuracao do DDS e arquivo versionado e verificada por teste de integracao que tenta
descobrir o dominio a partir de outro namespace de rede e precisa falhar.

### 4.5 DDS e a regra de dependencia

O DDS e um **adaptador**, como o socket CAN e o MQTT. O nucleo conhece uma porta de
barramento (`bus::Publisher<Evento>`, `bus::Subscriber<Evento>`), com dois adaptadores:

| Adaptador | Uso |
|---|---|
| `bus/dds` | producao: tipos IDL <-> tipos do dominio, QoS da tabela 4.3 |
| `bus/inproc` | testes e modo monoprocesso: filas limitadas em memoria, entrega deterministica, mesma semantica de teto e de prazo |

Dominio e aplicacao nao incluem header de DDS (RNF-62). Os testes de componente rodam sobre
`bus/inproc`, sem descoberta, sem rede e sem tempo real.

## 5. Componentes

### 5.1 `dc-acquire`

```mermaid
flowchart LR
    CAN["socket CAN<br/>SO_RCVBUF alto<br/>SO_RXQ_OVFL<br/>SO_TIMESTAMPING"] --> RX["fio RX<br/>epoll + decodificacao"]
    RX -- "anel SPSC limitado" --> PUB["fio PUB<br/>monta lote a cada 50 ms"]
    PUB --> DDS["ObservationBatch"]
    ACC["Accepted"] --> PUB
```

- **Fio RX** so le e decodifica. Nao aloca no caminho quente (anel pre-alocado), nao faz log
  por quadro, nao espera nada alem do `epoll` do socket.
- **Anel limitado** entre RX e PUB. Cheio: RX descarta o **mais novo** e conta (`ring_full`).
  Descarta o mais novo, e nao o mais antigo, porque o mais antigo ja pode estar em transito
  para o armazenamento e numerado no lote.
- **Fio PUB** monta lotes e os **retem ate o `Accepted`** correspondente. Se o armazenamento
  reinicia, os lotes nao aceitos sao reenviados (ao-menos-uma-vez ate o aceite); o
  armazenamento deduplica por `(acquire_instance, batch_id)`.
- **Tempo** (ADR-0006): instante monotonico do kernel na recepcao, instante de
  parede, `boot_id` e qualidade do relogio lida do kernel. Nenhuma decisao interna usa
  relogio de parede.
- **Estados**: Normal, Silencioso (F-01), Sobrecarga (F-02, com histerese), Degradado-Interface
  (F-03/F-04, reabertura com backoff), Sem-Armazenamento (lease do store expirou: segue
  coletando ate o anel encher).

### 5.2 `dc-store`

- **Log segmentado** (ADR-0002): segmentos de tamanho fixo [provisorio: 4 MiB], registros
  binarios com CRC-32C, cabecalho de segmento com versao de formato, `boot_id` e primeira
  sequencia. Remover o que foi entregue e apagar segmentos inteiros: O(1) por segmento, sem
  reescrever pendente (corrige D-05).
- **Commit em grupo** (ADR-0003): acumula lotes por ate 250 ms ou 64 KiB [provisorio], uma
  escrita + `fdatasync` por grupo, entao publica `Accepted` e `Committed`. O `fsync` deixa de
  ser por observacao (corrige o fator de disco do D-02).
- **Sequencia duravel** (ADR-0004): atribuida aqui, no aceite. A marca d'agua vive no cursor
  duravel e nunca e derivada de dado apagavel (corrige D-01).
- **Cursor duravel**: entregue-ate, marca d'agua por equipamento, ultimo lote aceito por
  instancia de aquisicao. Gravado em dois slots alternados com geracao e CRC -- atualiza sem
  `rename`, e um corte no meio deixa o slot anterior valido.
- **Teto** (ADR-0005): ao passar do limite de bytes, aplica a politica, grava um registro
  `GAP` com a faixa de sequencia afetada e conta. A lacuna vai ao consumidor pelo uplink.
- **Memoria**: so o segmento corrente e indices pequenos. Backlog de qualquer tamanho nao
  muda o RSS (RNF-20); a abertura so le o cursor e o segmento do rabo (RNF-21).
- **Lock** exclusivo do diretorio do log (`F_OFD_SETLK`) na partida (RF-12).
- **Estados**: Normal, Degradado-Disco (F-22/F-23: recusa lotes com motivo, o que segura o
  `Accepted` e faz a aquisicao reter e depois descartar contando), Teto-Ativo.

### 5.3 `dc-uplink`

- Le o log **somente leitura**, a partir do cursor entregue-ate, acordado por `Committed`
  (com temporizador de seguranca caso o evento se perca).
- **Janela em voo** de N PUBLISH QoS 1 [provisorio: 32]; mapa identificador -> faixa de
  sequencia; PUBACK fora de ordem e registrado, mas `Delivered` so anda no prefixo contiguo
  (RF-24).
- **Lote por mensagem** sob contrato `v2` versionado (ADR futuro): varias observacoes e
  lacunas por PUBLISH. O topico `v1` atual continua disponivel durante a migracao.
- **Conexao** como maquina de estados: Desconectado -> Conectando (backoff exponencial com
  jitter, teto, sem reset no primeiro sucesso -- F-36) -> Conectado -> Drenando. Todo `connect`,
  handshake TLS, envio e espera tem prazo monotonico.
- **Falha permanente** de uma mensagem (F-35): quarentena em arquivo proprio, contada,
  `Delivered` avanca sobre ela com registro de lacuna -- a fila nunca para por uma mensagem.
- **Credenciais** via `LoadCredential=` do systemd, nunca argv (RF-25).

## 6. Backpressure: onde a pressao para

Cadeia completa, do kernel ao broker. Cada elo tem teto e politica; em nenhum lugar a pressao
some sem contador.

| Elo | Teto | Quando enche | Contador |
|---|---|---|---|
| socket CAN (kernel) | `SO_RCVBUF` configurado | kernel descarta | `kernel_overflow` (`SO_RXQ_OVFL`) |
| anel RX->PUB | N quadros [provisorio] | descarta o mais novo | `ring_full` |
| lotes retidos ate `Accepted` | M lotes | PUB para de drenar o anel -> anel enche -> elo anterior | `unaccepted_batches` |
| historico DDS `ObservationBatch` | 64 lotes | `write` bloqueia com prazo | `bus_blocked_ms` |
| commit em grupo | 64 KiB / 250 ms | escreve | `commit_latency` |
| log em disco | teto em bytes (ADR-0005) | politica do teto + `GAP` | `gap_sequences` |
| janela MQTT | N em voo | para de enviar | `inflight_full_ms` |

Leitura: com o broker fora do ar, a pressao para **no disco** (elo 6), sem tocar a aquisicao.
Com o disco fora, a pressao volta ate o anel da aquisicao (elo 2) e ali e contada. O socket do
kernel so transborda se a propria aquisicao nao acompanhar o barramento -- que e defeito de
desempenho, medido pelo RNF-10.

## 7. Supervisao e saude

- **systemd** e o supervisor: uma unidade por processo, `Type=notify`, `WatchdogSec`
  [provisorio: 10 s], `Restart=always` com `StartLimit*` para nao virar laco rapido. `sd_notify
  WATCHDOG=1` so e enviado pelo laco principal **depois de progresso real** (um lote
  processado ou um tique ocioso conferido) -- watchdog alimentado por thread propria nao
  detecta travamento.
- **DDS** e o detector entre pares: liveliness e deadline geram eventos que mudam o modo do
  vizinho (store morto -> acquire em Sem-Armazenamento).
- **`dauer.target`** agrupa as tres unidades; ordem de partida nao importa (cada um tolera a
  ausencia dos outros, P1).

## 8. Orcamento de recursos no alvo [provisorio]

| Recurso | acquire | store | uplink | Total |
|---|---|---|---|---|
| RSS | 24 MB | 24 MB | 32 MB | <= 96 MB (RNF-20) |
| CPU media a 250 kbit/s, 100 % | 15 % | 10 % | 10 % | < 50 % de um nucleo (RNF-10) |
| Escrita em disco | 0 | <= 2 GB/dia | 0 | RNF-22 |

Numeros a substituir pela medicao do RNF-90, inclusive o custo de memoria do proprio DDS --
se o DDS escolhido nao couber, a decisao do ADR-0001 volta a mesa com o dado na mao.

## 9. Estrutura de codigo

Ver [07](07-estrutura-de-pastas.md). Em resumo: as camadas atuais (`domain`, `acquisition`,
`queue`, `serialization`, `uplink`, `platform`, `app`) continuam; entram `bus` (porta +
adaptadores `dds` e `inproc`), `store` (log segmentado, substitui `queue/journal`), `health`,
`timebase`, e `apps/` passa a ter um executavel por processo mais o monoprocesso.

## 10. Migracao, em incrementos

Cada incremento entra por PR com a CI de [05](05-verificacao-e-ci.md) verde e fecha os
requisitos listados. Nenhum incremento comeca antes de o anterior estar em `main`.

| Inc. | Conteudo | Fecha |
|---|---|---|
| M0 | CI local + GitHub Actions, ambiente, `.gitattributes`, `.clangd` portavel. **Sem mudanca de C++.** | E-01..E-06, RNF-64 |
| M1 | Trabalho congelado (fuzz, presets de verificacao, D-06, D-07) reavaliado e integrado; correcao pontual de D-01 e D-09 na arquitetura atual, por serem criticos ja em producao | D-01, D-06, D-07, D-09 |
| M2 | Bancada de falha e de pressao (disco injetado, rede injetada, carga de barramento via DauerSim/`cangen`), **medindo a V1.0** -- os numeros [provisorio] viram medidos | RNF-90, base de comparacao |
| M3 | `store`: log segmentado, commit em grupo, cursor duravel, teto, ainda monoprocesso | D-04, D-05, RNF-14, RNF-20, RNF-21 |
| M4 | Porta `bus` + adaptador `inproc`; aquisicao e uplink em fios separados com filas limitadas; janela em voo e backoff no uplink | D-02, D-03, RNF-12, RNF-13 |
| M5 | Spike DDS no alvo (memoria, CPU, cross-compile) -> confirma ADR-0001 -> adaptador `bus/dds`, tres processos, unidades systemd com watchdog | D-11, RNF-40, RNF-50 |
| M6 | Modelo de tempo, TLS, credenciais, metricas, contrato v2 | D-08, D-10, RF-25, RF-31 |

A ordem segue o risco: primeiro a rede de seguranca (M0), depois os criticos que ja afetam a
V1.0 (M1), depois medir antes de redesenhar (M2), e so entao as mudancas estruturais.
