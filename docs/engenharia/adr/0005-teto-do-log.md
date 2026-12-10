# ADR-0005 -- Politica do teto do log

Estado: **Proposto -- decisao do dono pendente.** Este ADR apresenta as opcoes e uma
recomendacao; nao decide sozinho, porque toda opcao descarta dado de algum jeito.

## Contexto

Sem teto, uma queda longa de rede enche o disco e derruba o coletor (D-04, D-12). Qualquer
teto obriga a escolher o que perder. A V1.0 adiou a decisao por falta de medicao (quanto o
log cresce por hora, quanto disco sobra no alvo); o incremento M2 produz esses numeros.

## Opcoes

| Opcao | Perde | Ganha | Risco |
|---|---|---|---|
| A. Descartar o segmento **mais antigo** | dado antigo | coleta nunca para; dado recente (mais util para operacao) preservado | historico com buraco no inicio da queda |
| B. **Recusar** dado novo | dado novo | o que foi aceito fica intacto | coletor "cego" durante a pior fase da queda |
| C. Teto por **idade** | dado mais velho que X | regra simples de explicar | depende do consumidor, que ainda nao existe |
| D. **Decimacao** do antigo (manter 1 de cada N por SPN) | resolucao temporal do antigo | historico inteiro em baixa resolucao | complexidade; altera o dado ja aceito |

## Recomendacao

**A**, com: registro `GAP` no log para a faixa descartada, lacuna declarada no contrato MQTT,
contador e log por transicao, e alarme antes do teto (por exemplo a 80 %). D pode ser uma
evolucao de A quando houver consumidor para opinar.

## Pendente do dono

1. Escolher a politica.
2. Definir o teto padrao (bytes ou fracao do disco livre) depois da medicao do M2.
