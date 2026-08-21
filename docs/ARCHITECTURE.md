# Arquitetura

DauerCollect e organizado para manter a regra de negocio longe das bordas instaveis:
hardware, arquivo, rede e sistema operacional.

Para percorrer o projeto de forma linear -- qual arquivo age em cada passo, qual variavel
carrega o dado e quem chama quem -- ver [MAPA.md](MAPA.md). Para o raciocinio por tras de
cada funcao, com as fontes normativas de MQTT, J1939 e POSIX, ver [ESTUDO.md](ESTUDO.md).

O dominio sabe representar uma leitura. Ele nao sabe abrir uma interface CAN, gravar
em disco, publicar MQTT ou rodar como servico. Essas partes entram por portas pequenas
e adaptadores.

## Visao Geral

```mermaid
flowchart LR
  Machine[Maquina CAN/J1939] --> Source[SocketCanReadingSource]
  Sim[SimulatedReadingSource] --> SourcePort[ReadingSource]
  Source --> SourcePort
  SourcePort --> App[Collector]
  App --> QueuePort[ReadingQueue]
  QueuePort --> Store[(JournalReadingQueue)]
  App --> PubPort[ReadingPublisher]
  PubPort --> Mqtt[MqttReadingPublisher]
  Mqtt --> Broker[MQTT broker]
```

## Camadas

### Domain

Tipos atuais:

- `Equipment`: identifica fazenda/frota e equipamento.
- `Spn`: identifica o parametro J1939.
- `Reading`: leitura imutavel com equipamento, SPN, valor bruto, timestamp de
  aquisicao e sequencia.
- `Timestamp`: instante de aquisicao, com formatacao e leitura em ISO 8601 UTC.
- `SequenceGenerator`: numeracao monotonica, independente por equipamento.

Regras do dominio:

- nao depende de Linux, MQTT, arquivo, thread ou JSON;
- valor bruto nao recebe escala ou offset;
- timestamp nao e recalculado depois da aquisicao;
- identidade usa apenas `[A-Za-z0-9._-]`, por causa do topico MQTT e do JSON.

A restricao de alfabeto em `Equipment` resolve tres problemas de uma vez: `/` quebraria
a hierarquia do topico, `+` e `#` transformariam a publicacao em curinga de assinatura, e
aspas ou caractere de controle exigiriam escape em toda camada que tocasse o nome.
Validar na fronteira do dominio dispensa escape repetido nas camadas de cima.

### Application

`Collector` coordena o fluxo sem conhecer implementacao concreta:

- recebe leituras por `ReadingSource`;
- grava em `ReadingQueue`;
- publica por `ReadingPublisher`;
- so confirma a fila depois que a publicacao for confirmada.

`Config` interpreta a linha de comando e devolve erro em vez de lancar: argumento errado e
uso incorreto, e a resposta util e uma mensagem, nao um `std::terminate`.

### Adapters

Ficam nas bordas:

- `SocketCanReadingSource` -- socket `AF_CAN`/`CAN_RAW`, nao bloqueante;
- `SimulatedReadingSource` -- quadros fixos, deterministica nos testes;
- `JournalReadingQueue` -- arquivo append-only com CRC e compactacao;
- `MqttReadingPublisher` -- MQTT 3.1.1 QoS 1 sobre TCP, com keep-alive por PINGREQ;
- `platform` -- log para journald, tratamento de sinais, CRC32.

## Fluxo Esperado

```mermaid
sequenceDiagram
  participant Source as ReadingSource
  participant App as Collector
  participant Queue as ReadingQueue
  participant Pub as ReadingPublisher
  participant Broker as MQTT broker

  Source->>App: Reading
  App->>Queue: push(reading)
  Note over Queue: grava + fsync antes de aceitar
  App->>Queue: peek()
  Queue-->>App: Reading pendente
  App->>Pub: publish(reading)
  Pub->>Broker: PUBLISH QoS 1
  Broker-->>Pub: PUBACK
  Pub-->>App: sucesso
  App->>Queue: ack(reading)
```

Falha de publicacao **interrompe** o escoamento do ciclo em vez de pular para a proxima
leitura. Seguir em frente entregaria fora de ordem e, com o broker fora do ar, gastaria um
timeout de rede por leitura da fila inteira a cada ciclo. Parar na primeira falha preserva
a ordem por equipamento e transforma queda de rede em fila que cresce.

## Decodificacao J1939

O identificador de 29 bits e separado assim:

```text
 28..26   25    24    23..16    15..8     7..0
priority  EDP   DP   PDU Format PDU Spec  Source Address
```

O PGN e montado como `(EDP << 17) | (DP << 16) | (PF << 8) | PS`, com uma excecao que
engana quem le a especificacao rapido: quando `PF < 240` o quadro e enderecado (PDU1) e o
byte `PS` e o **destino**, nao parte do PGN. Incluir o destino no PGN faria cada par de
nos parecer um grupo de parametros diferente, e nenhuma tabela casaria.

PGN suportados na V1.0, todos de difusao e com SPN alinhado a byte:

| PGN | Nome | SPN extraidos |
|-----|------|---------------|
| 61444 | EEC1 | 513 (torque atual), 190 (rotacao, 2 bytes) |
| 65262 | ET1 | 110 (arrefecimento), 174 (temperatura do combustivel) |
| 65263 | EFL/P1 | 98 (nivel de oleo), 100 (pressao de oleo) |
| 65266 | LFE | 183 (consumo, 2 bytes) |
| 65276 | DD | 96 (nivel do tanque) |

Campos multibyte sao lidos em little-endian. O byte mais significativo igual a `0xFF`
significa "parametro nao disponivel" e `0xFE` significa "erro do sensor"; nos dois casos o
campo e descartado em vez de virar medida. Publicar esses codigos mandaria 255 graus de
temperatura para o broker toda vez que um sensor faltasse.

## Fila Duravel

Arquivo de texto append-only, uma linha por operacao:

```text
P <crc32 em 8 digitos hex> <registro JSON>
A
```

`P` enfileira uma leitura; `A` confirma que a primeira pendente saiu. A marca de
confirmacao nao carrega qual leitura foi confirmada porque nao precisa: o contrato da
porta so permite confirmar a leitura devolvida por `peek()`, que e sempre a primeira.

Cinco decisoes sustentam a garantia de durabilidade:

1. **Append-only.** Gravar sempre no fim transforma "atualizar a fila" em uma escrita
   sequencial. Uma estrutura atualizada no lugar precisaria de escrita atomica de varios
   setores para nao ficar inconsistente numa queda; um append so pode terminar completo ou
   truncado, e truncado e detectavel pela falta do fim de linha.
2. **CRC por registro.** Escrita completa nao e o mesmo que escrita integra: cartao SD e
   eMMC devolvem setor meio gravado depois de queda de energia. Sem CRC, uma linha
   corrompida que por acaso continuasse sendo JSON valido viraria uma leitura
   silenciosamente errada.
3. **Recuperacao com corte.** Na abertura, o replay para na primeira linha invalida e o
   arquivo e truncado ali. Sem o corte, o proximo append ficaria depois de uma linha
   quebrada e toda abertura futura pararia no mesmo ponto, descartando tudo o que foi
   gravado depois da queda.
4. **Compactacao atomica.** Passado o limite de confirmacoes acumuladas, o arquivo e
   reescrito so com o que esta pendente, em arquivo temporario, com `fsync` antes do
   `rename` e `fsync` do diretorio depois. Ou o arquivo novo aparece inteiro, ou o antigo
   continua valendo.
5. **`fsync` do diretorio na abertura.** Um `O_CREAT` deixa a entrada nova no cache do
   diretorio, nao em disco. Sem sincroniza-la, uma queda de energia logo apos o primeiro
   `push` levaria junto o proprio nome do journal, e a fila perderia leituras que ja tinha
   confirmado como duraveis -- com o arquivo gravado corretamente e invisivel. O custo e um
   `fsync` por abertura, e nao por registro.

Consequencia aceita: `push` gravado e `ack` gravado sao pontos distintos, entao uma queda
entre publicar e confirmar reapresenta a leitura. Isso e a entrega ao-menos-uma-vez do
contrato -- duplicata e resolvida por sequencia no consumidor, enquanto perda nao teria
conserto.

### Limitacao conhecida: a fila nao tem teto

A compactacao remove as marcas de `ack` ja aplicadas, e nao as leituras pendentes. Nada no
codigo limita o tamanho do journal, a idade do que esta nele ou a profundidade da fila:
com o broker fora do ar, o arquivo cresce enquanto houver disco.

O modo de falha e concreto. Num cartao SD de equipamento em campo, dias de broker
inacessivel enchem o cartao; o `write` do proximo `push` falha, `JournalReadingQueue`
lanca `std::runtime_error` -- corretamente, porque nao ha fila utilizavel sem arquivo -- e
o processo termina. O systemd reinicia, a abertura falha de novo, e o coletor entra em
laco de reinicio. Ou seja: o mecanismo que existe para sobreviver a queda de rede prolongada
e o que quebra numa queda de rede prolongada.

A V1.0 nao trata isso, e a escolha e explicita: qualquer politica de teto obriga a decidir
**o que descartar**, e essa decisao contraria o invariante 1 (leitura aceita nao some) de
uma forma que precisa ser desenhada, e nao improvisada. As saidas plausiveis, todas com
custo:

- **teto por tamanho, descartando o mais antigo.** Preserva o dado recente, que costuma ser
  o mais util, mas transforma "nada confirmado se perde" em "nada se perde ate o teto" --
  e isso precisa aparecer no log e na documentacao, nunca em silencio;
- **teto por tamanho, recusando leitura nova.** Mantem intacto o que ja foi aceito, ao
  custo de parar de coletar; honesto, e provavelmente pior em campo;
- **teto por idade.** Telemetria de semanas atras raramente vale o disco que ocupa, mas a
  regra depende do consumidor, que ainda nao existe.

Antes de escolher, falta medir: quanto o journal cresce por hora de coleta real, e quanto
disco um equipamento tipico tem sobrando. Sem esses dois numeros, qualquer teto seria um
palpite com aparencia de decisao.

## Contrato MQTT

Topico:

```text
dauer/{fleet}/{equipment}
```

Payload:

```json
{
  "spn": 190,
  "raw_value": 12000,
  "timestamp": "2026-07-07T12:34:56.789Z",
  "sequence": 42
}
```

A identidade fica so no topico, e nao no corpo: repeti-la criaria duas fontes de verdade
que podem divergir. QoS 1 e o unico nivel coerente com o resto do desenho -- QoS 0 nao
confirma nada, e sem confirmacao o `ack` da fila nao teria em que se basear; QoS 2
acrescentaria duas viagens de rede para eliminar duplicata que a sequencia ja resolve.
`RETAIN` fica desligado: em telemetria, mensagem retida vira dado velho servido como se
fosse atual.

### Keep-alive

O CONNECT anuncia um prazo de keep-alive ao broker (padrao 60 s), e a secao 3.1.2.10 da
especificacao obriga o *cliente* a mandar um PINGREQ dentro dele: passado uma vez e meia o
prazo sem trafego, o broker derruba a conexao por conta propria.

Um coletor cuja unica fonte de trafego e a publicacao cai exatamente nessa situacao quando
o barramento emudece -- maquina desligada, chave fora. A maquina religando encontraria a
conexao ja morta, gastando uma reconexao e um aviso de "uplink indisponivel" que nao
descrevem falha nenhuma.

Por isso o laco principal chama `keep_alive()` nos ciclos ociosos, e o publicador manda o
PINGREQ na **metade** do prazo anunciado: o ping precisa chegar antes de o broker desistir,
e a folga cobre a viagem de rede e um ciclo atrasado. A resposta e conferida com
`is_pingresp`, e nao apenas aguardada -- um broker que devolvesse outro pacote deixaria um
byte orfao no fluxo, e o proximo PUBACK seria lido deslocado.

`keep_alive()` nunca abre conexao: sem nada a publicar, sustentar um canal que nenhuma
leitura espera so gastaria rede. Quem conecta e `publish`.

## Invariantes

1. Leitura aceita nao pode sumir silenciosamente.
2. Fila duravel e a fonte de verdade do que ainda falta publicar.
3. `ack` da fila so acontece depois de confirmacao de publicacao.
4. Broker offline aumenta fila, nao derruba o processo.
5. Sequencia por equipamento nunca retrocede, nem depois de reinicio.
6. Build e testes devem funcionar por terminal.

O invariante 5 depende de um passo facil de esquecer: ao abrir a fila duravel, as leituras
recuperadas passam pelo `SequenceGenerator` antes de qualquer leitura nova ser aceita. Sem
isso, o processo reiniciado emitiria sequencia 1 de novo, e o consumidor descartaria dado
novo achando que era repeticao -- perda causada justamente pelo mecanismo que existe para
evitar perda.

## Proxima Direcao

Fechada a V1.0, a ordem util e:

1. **teto para o journal**, com a medicao que a decisao exige (ver a limitacao conhecida
   acima). Vem primeiro porque e a unica lacuna que derruba o coletor em campo, e nao uma
   funcionalidade a mais;
2. consumidor MQTT em Go, que exercita o contrato do outro lado e cobre a area de
   backend/distribuidos;
3. varios equipamentos por processo, com uma fila por identidade;
4. metricas e observabilidade -- profundidade da fila e tamanho do journal sao as duas
   primeiras a valer a pena, justamente por causa de (1);
5. DauerSim como fonte de quadros mais realista.
