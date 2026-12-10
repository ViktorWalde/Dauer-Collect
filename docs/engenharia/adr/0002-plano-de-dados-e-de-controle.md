# ADR-0002 -- Dado de longo prazo no log; DDS para controle e transferencia curta

Estado: **Proposto**.

## Contexto

O uplink pode ficar dias sem rede (F-27). Algo precisa guardar o backlog, com durabilidade
contra corte de energia, sem ocupar RAM (D-04) e com remocao barata do que foi entregue
(D-05). O DDS oferece durabilidade `TRANSIENT`/`PERSISTENT` e historico `KEEP_ALL`.

## Decisao

- O **log segmentado** do `dc-store` e o unico armazenamento do dado aceito.
- O `dc-uplink` le o log **diretamente, somente leitura**, a partir do cursor duravel.
- O DDS carrega so: lotes curtos da aquisicao ate o aceite, e eventos de progresso
  (`Accepted`, `Committed`, `Delivered`) e saude.

## Alternativas

| Alternativa | Por que nao |
|---|---|
| Historico `KEEP_ALL` do DDS como fila do uplink | Backlog em RAM do escritor; e exatamente o D-04 |
| Servico de durabilidade `PERSISTENT` do DDS | Garantias de `fsync` e recuperacao apos corte dependem da implementacao e nao sao verificaveis pelo projeto; o log proprio ja tem teste de corte |
| SQLite como log | Opcao seria; descartada por agora porque o padrao de acesso e append + remocao do inicio, que o log segmentado faz com escrita sequencial e remocao O(1), e porque o projeto ja domina o formato. Reavaliar se surgir consulta nao sequencial |

## Consequencias

- Dois leitores do mesmo arquivo (store escreve, uplink le): o formato precisa permitir
  leitura concorrente segura -- registro so e visivel ao uplink depois de `Committed`, que so
  sai depois do `fdatasync`.
- O uplink precisa de seu proprio teste de leitura de log corrompido (fuzz).
- O formato binario de segmento e versionado no cabecalho; mudanca de formato exige leitor
  do formato anterior ou migracao explicita (F-52).

## Verificacao

Fuzz do leitor de segmento; crash test com `SIGKILL` em cada ponto de escrita enumerado;
soak de 7 dias de backlog com RSS constante (RNF-14, RNF-20).
