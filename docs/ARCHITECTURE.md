# Arquitetura

DauerCollect e organizado para manter a regra de negocio longe das bordas instaveis:
hardware, arquivo, rede e sistema operacional.

O dominio sabe representar uma leitura. Ele nao sabe abrir uma interface CAN, gravar
em disco, publicar MQTT ou rodar como servico. Essas partes entram por portas pequenas
e adaptadores.

## Visao Geral

```mermaid
flowchart LR
  Machine[Maquina CAN/J1939] --> Source[Adaptador SocketCAN]
  Sim[Simulador] --> SourcePort[ReadingSource]
  Source --> SourcePort
  SourcePort --> App[Aplicacao]
  App --> QueuePort[ReadingQueue]
  QueuePort --> Store[(Fila duravel)]
  App --> PubPort[ReadingPublisher]
  PubPort --> Mqtt[MQTT broker]
```

## Camadas

### Domain

Tipos atuais:

- `Equipment`: identifica fazenda/frota e equipamento.
- `Spn`: identifica o parametro J1939.
- `Reading`: leitura imutavel com equipamento, SPN, valor bruto, timestamp de
  aquisicao e sequencia.

Regras do dominio:

- nao depende de Linux, MQTT, arquivo, thread ou JSON;
- valor bruto nao recebe escala ou offset;
- timestamp nao e recalculado depois da aquisicao;
- identidade usada em topico nao pode conter `/`.

### Application

Coordena o fluxo sem conhecer implementacao concreta:

- recebe leituras por `ReadingSource`;
- grava em `ReadingQueue`;
- publica por `ReadingPublisher`;
- so confirma a fila depois que a publicacao for confirmada.

### Adapters

Ficam nas bordas:

- SocketCAN/J1939;
- simulador deterministico;
- fila em arquivo ou SQLite;
- MQTT;
- systemd, logs e metricas.

## Fluxo Esperado

```mermaid
sequenceDiagram
  participant Source as ReadingSource
  participant App as Aplicacao
  participant Queue as ReadingQueue
  participant Pub as ReadingPublisher
  participant Broker as MQTT broker

  Source->>App: Reading
  App->>Queue: push(reading)
  App->>Queue: peek()
  Queue-->>App: Reading pendente
  App->>Pub: publish(reading)
  Pub->>Broker: publish QoS 1
  Broker-->>Pub: ack
  Pub-->>App: sucesso
  App->>Queue: ack(reading)
```

## Contrato MQTT Inicial

Topico:

```text
dauer/{fleet}/{equipment}
```

Payload planejado:

```json
{
  "spn": 190,
  "raw_value": 1234,
  "timestamp": "2026-07-07T12:34:56.789Z",
  "sequence": 42
}
```

## Invariantes

1. Leitura aceita nao pode sumir silenciosamente.
2. Fila duravel e a fonte de verdade do que ainda falta publicar.
3. `ack` da fila so acontece depois de confirmacao de publicacao.
4. Broker offline aumenta fila, nao derruba o processo.
5. Falha de um equipamento nao para os demais.
6. Build e testes devem funcionar por terminal.

## Proxima Direcao

A ordem mais segura continua:

1. serializacao JSON de `Reading`;
2. fila em memoria;
3. caso de uso ligando fonte, fila e publicador;
4. fila duravel;
5. simulador;
6. SocketCAN com `vcan`;
7. MQTT;
8. systemd, logs e metricas.
