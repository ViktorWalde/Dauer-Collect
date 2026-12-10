# ADR-0006 -- Modelo de tempo das observacoes

Estado: **Proposto**. Motivado por D-08.

## Contexto

O alvo nao tem RTC. Ate o NTP sincronizar, o relogio de parede esta errado; depois, salta.
A V1.0 grava `system_clock::now()` como se fosse confiavel. Alem disso, prazos internos
(keep-alive, backoff) precisam ser imunes a saltos.

## Decisao

Cada observacao carrega:

| Campo | Fonte | Para que |
|---|---|---|
| `mono_ns` | instante de recepcao do kernel (`SO_TIMESTAMPING`) ou `CLOCK_MONOTONIC` | ordem e intervalo confiaveis dentro de um boot |
| `boot_id` | `/proc/sys/kernel/random/boot_id` | tornar `mono_ns` comparavel entre boots |
| `wall_ns` | `CLOCK_REALTIME` no mesmo instante | instante de parede, quando confiavel |
| `clock_quality` | estado de sincronizacao do kernel (`adjtimex`) + deteccao de salto | dizer ao consumidor se `wall_ns` vale |

Todo prazo interno usa `CLOCK_MONOTONIC`. O instante de parede nunca decide nada dentro do
coletor; ele e dado, nao controle.

## Consequencias

- O consumidor pode reconstruir o instante correto de observacoes gravadas antes da
  sincronizacao, a partir de `(boot_id, mono_ns)` e do primeiro ponto sincronizado do mesmo
  boot.
- Contrato v2 do MQTT carrega os quatro campos; o v1 continua so com `timestamp`.
- Corrige tambem a classe do D-06: o dominio passa a representar instante com tipo de alcance
  explicito, e nao com `system_clock` de nanossegundos.

## Verificacao

Testes com relogio falso: boot nao sincronizado, sincronizacao com salto para frente e para
tras, relogio parado. Nenhum teste usa o relogio real.
