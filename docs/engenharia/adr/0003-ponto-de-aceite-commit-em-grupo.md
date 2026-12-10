# ADR-0003 -- Ponto de aceite no commit em grupo

Estado: **Proposto**.

## Contexto

A V1.0 faz `fsync` por observacao no `push` e outro no `ack`. Com `fsync` de 2 a 50 ms no
microSD, isso limita a vazao a dezenas de observacoes por segundo, abaixo da taxa de um unico
ECU (D-02), e desgasta o cartao.

## Decisao

Uma observacao esta **aceita** quando o commit em grupo que a contem completou `fdatasync`.
O grupo fecha em 250 ms ou 64 KiB, o que vier primeiro [provisorio, RNF-90].

Antes do aceite, a observacao pode ser perdida por corte de energia; essa janela e
**declarada** (RNF-02) e limitada pelo tamanho do grupo mais o buffer da aquisicao.

## Alternativas

| Alternativa | Por que nao |
|---|---|
| `fsync` por observacao (V1.0) | Vazao abaixo da taxa de entrada no alvo |
| Sem `fsync` (confiar no page cache) | Janela de perda vira "ate 30 s ou mais", sem limite controlado |
| `O_DSYNC` por escrita | Mesmo custo do `fsync` por observacao |

## Consequencias

- O invariante 1 da V1.0 ("leitura aceita nao some") continua valendo, com o aceite
  redefinido. O que muda e honesto e explicito: existe uma janela de ate 250 ms antes do
  aceite, que antes era zero **e custava a perda continua do D-03**.
- `Accepted` so e publicado depois do `fdatasync`; a aquisicao retem o lote ate la.

## Verificacao

Crash test com corte em cada fase do commit; medicao da latencia de commit sob carga;
propriedade "recebidas = aceitas + descartadas" (RF-10).
