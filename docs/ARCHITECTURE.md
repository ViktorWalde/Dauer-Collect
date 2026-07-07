# Arquitetura

## Visão Geral

DauerCollect é um daemon Linux para coletar telemetria CAN/J1939 de máquinas
agrícolas, armazenar localmente quando a rede estiver indisponível e publicar as
leituras via MQTT.

O sistema é organizado como um pipeline com fronteiras explícitas:

```text
CAN/J1939 -> Acquisition -> Durable Queue -> Uplink -> MQTT Broker
                 |              |             |
                 +---------- Domain ----------+
                                |
                         Observability
```

Cada componente tem um ritmo e um modo de falha diferente. A arquitetura separa essas
responsabilidades para impedir que uma falha de rede, disco ou equipamento derrube o
sistema inteiro.

## Camadas

### Domain

Contém os tipos centrais do projeto, sem dependência de Linux, MQTT, banco local ou
framework externo.

Tipos atuais:

- `Equipment`: identifica frota/fazenda e equipamento;
- `Spn`: identifica o parâmetro J1939 lido;
- `Reading`: representa uma leitura imutável com equipamento, SPN, valor bruto,
  timestamp de aquisição e sequência.

Regra: `domain` não conhece transporte, persistência, thread, arquivo ou rede.

### Acquisition

Responsável por ler frames CAN/J1939, validar o mínimo necessário e transformar o dado
em `Reading`.

Responsabilidades futuras:

- abrir interface CAN;
- isolar leitura por equipamento;
- capturar timestamp no momento da aquisição;
- manter contadores de erro por interface/equipamento;
- nunca bloquear a aplicação inteira por causa de um equipamento ruim.

### Durable Queue

Responsável por persistir leituras ainda não publicadas.

Invariantes:

- leitura aceita na fila deve sobreviver a reinício do processo;
- publicação confirmada remove ou marca a leitura como entregue;
- queda de rede aumenta profundidade da fila, mas não descarta dado;
- corrupção ou erro de disco deve ser visível por log e métrica.

### Uplink

Responsável por consumir a fila e publicar via MQTT.

Contrato inicial:

- tópico: `dauer/{fleet}/{equipment}`;
- payload JSON;
- QoS 1;
- reconexão com backoff;
- deduplicação possível no consumidor via sequência por equipamento.

Exemplo de payload planejado:

```json
{
  "spn": 190,
  "raw_value": 1234,
  "timestamp": "2026-06-17T14:32:05.123Z",
  "sequence": 42
}
```

### Observability

Transversal ao sistema.

Métricas mínimas:

- profundidade da fila;
- leituras por segundo;
- publicações confirmadas por segundo;
- falhas de aquisição;
- falhas de publicação;
- tempo desde a última publicação confirmada.

Logs devem responder: qual equipamento falhou, qual interface falhou, se a fila está
crescendo e se o uplink está reconectando.

## Organização de Código

```text
include/dauercollect/
  domain/          # contratos publicos da biblioteca

src/
  domain/          # implementacao dos tipos de dominio
  acquisition/     # planejado
  queue/           # planejado
  uplink/          # planejado
  observability/   # planejado

apps/
  dauercollect.cpp # composicao da aplicacao

tests/
  *_tests.cpp      # testes pequenos, executados por CTest
```

## Regras de Arquitetura

1. `domain` não depende de nenhuma camada.
2. `apps` compõe dependências, mas não concentra regra de domínio.
3. Componentes se comunicam por tipos explícitos, não por mapas de strings.
4. Erros devem atravessar fronteiras como valores ou tipos dedicados, não como texto
   solto.
5. Código que toca hardware, rede ou disco deve ter uma interface pequena para permitir
   teste sem o recurso real.
6. Cada etapa nova entra com teste mínimo e build limpo em modo rigoroso.

## Política de Erros

O projeto deve distinguir:

- erro recuperável: broker offline, equipamento sem resposta, fila temporariamente cheia;
- erro operacional grave: disco indisponível, permissão inválida, configuração ausente;
- erro de programação: violação de contrato interno.

Erros recuperáveis geram retry/backoff e métrica. Erros operacionais graves devem
falhar cedo com mensagem clara. Erros de programação devem ser capturados por testes,
assertivas internas ou sanitizers.
