# ADR-0004 -- Sequencia atribuida no aceite, marca d'agua duravel

Estado: **Proposto**. Motivado por D-01 (confirmado em execucao).

## Contexto

Na V1.0 a sequencia e atribuida na aquisicao e restaurada no boot a partir das leituras
pendentes. Com a fila vazia nao ha o que restaurar, e a sequencia recomeca em 1: o consumidor,
que deduplica por sequencia, descarta dado novo.

## Decisao

- A sequencia e atribuida pelo `dc-store`, no aceite, por equipamento.
- A marca d'agua e estado duravel proprio, gravada no cursor junto com o commit, e **nunca**
  derivada do conteudo do log (que a remocao de segmentos apaga).
- Na abertura: `marca = max(cursor.marca, maior sequencia no segmento do rabo)`.

## Alternativas

| Alternativa | Por que nao |
|---|---|
| Manter a ultima linha publicada no journal apos compactar | Remenda a V1.0, mas a regra continua dependendo do conteudo do log; serve como correcao pontual no M1, nao como desenho |
| Sequencia derivada do relogio | Relogio do alvo nao e confiavel (D-08) |
| Sequencia por `(boot_id, contador)` | Muda o contrato com o consumidor; pode vir no contrato v2, mas nao substitui a monotonicidade |

## Consequencias

- A aquisicao deixa de numerar; ela identifica lotes (`batch_id`) para deduplicacao no aceite.
- Correcao pontual para a V1.0 no M1 (antes desta arquitetura): persistir a marca d'agua no
  journal e restaura-la mesmo com fila vazia, com teste de regressao do cenario exato do D-01.

## Verificacao

Teste: drenar, reiniciar, coletar -> sequencia continua. Crash test em todos os pontos da
gravacao do cursor. Propriedade no fuzz do log: nenhuma sequencia repete entre aberturas.
