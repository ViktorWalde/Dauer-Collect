# 03 -- Modelo de Falhas

Inventario dos modos de falha que a arquitetura ([04](04-arquitetura.md)) precisa tratar como
**operacao normal**. Formato FMEA simplificado: para cada falha, como e detectada, o que o
sistema faz, qual requisito cobre e **qual teste prova** (RNF-61: modo de falha sem teste nao
esta tratado, esta so descrito).

Probabilidade em campo: **A** (diaria ou continua), **M** (semanal/mensal), **B** (rara, mas
catastrofica se mal tratada).

Coluna "Teste": `U` unidade, `P` propriedade/fuzz, `I` integracao (vcan, broker, disco real),
`F` injecao de falha, `C` carga/soak, `K` crash (`SIGKILL`/corte). O nome do teste concreto
entra quando ele existir.

## Barramento CAN

| # | Falha | Prob. | Deteccao | Resposta | Req. | Teste |
|---|---|---|---|---|---|---|
| F-01 | Barramento mudo (maquina desligada, cabo solto) | A | nenhum quadro por intervalo | estado `Silencioso` publicado; keep-alive do uplink continua; nada e descartado | RF-04 | I |
| F-02 | Rajada acima da capacidade de leitura | M | `SO_RXQ_OVFL` | descartes contados por causa; modo `Sobrecarga` com histerese | RF-03, RNF-11 | C |
| F-03 | Bus-off / error-passive | M | quadros de erro do SocketCAN | estado publicado; reabertura com backoff se a interface cair | RF-04 | F |
| F-04 | Interface some (adaptador USB desconectado) | M | `ENODEV`/`ENETDOWN` na leitura | aquisicao em `Degradado`, reabertura com backoff; **o processo nao termina** | RF-04 | F |
| F-05 | Quadro malformado, PGN desconhecido, comprimento > 8 | A | decodificacao | ignorado e contado | RF-02 | P |
| F-06 | ECU repetindo valor congelado | M | fora do escopo do coletor | valor bruto publicado como esta; deteccao e do consumidor | -- | -- |

## Tempo

| # | Falha | Prob. | Deteccao | Resposta | Req. | Teste |
|---|---|---|---|---|---|---|
| F-10 | Boot sem RTC e sem NTP (relogio de parede errado) | A | `adjtimex`/estado de sincronizacao | observacoes marcadas `nao-sincronizado`; monotonico + boot id sempre presentes | RF-05, RNF-30 | U (relogio falso) |
| F-11 | Salto do relogio de parede | A | diferenca parede x monotonico | evento `salto` com magnitude; prazos internos so em monotonico | RNF-31 | U |
| F-12 | Relogio andando para tras | M | idem | idem; sequencia nunca depende do relogio | RF-11 | U |

## Armazenamento

| # | Falha | Prob. | Deteccao | Resposta | Req. | Teste |
|---|---|---|---|---|---|---|
| F-20 | Corte de energia durante escrita de registro | A | CRC/registro incompleto na abertura | corta o rabo, conta bytes e registros | RF-15, RNF-01 | K |
| F-21 | Corte durante criacao/remocao de segmento ou gravacao do cursor | M | estrutura de segmentos inconsistente na abertura | recuperacao deterministica para o ultimo estado consistente | RNF-03 | K |
| F-22 | Disco cheio | M | `ENOSPC` | `Degradado-Disco`; politica do teto (ADR-0005); **processo continua** | RF-14, RNF-05 | F (sistema de arquivos pequeno) |
| F-23 | `EIO` / setor ruim / remontagem somente leitura | M | erro de `write`/`fsync` | `Degradado-Disco`; tentativa periodica; aquisicao com buffer limitado | RNF-05 | F |
| F-24 | `fsync` lento (cartao cansado) | A | latencia de commit medida | commit em grupo absorve; metrica de latencia; alarme acima de limite | RNF-02 | C |
| F-25 | Registro integro mas adulterado (CRC recalculado) | B | validacao semantica | registro recusado sem UB; corte contado | RNF-04 | P |
| F-26 | Duas instancias no mesmo log | B | lock do arquivo | segunda instancia recusa iniciar | RF-12 | I |
| F-27 | Backlog de dias | M | profundidade/idade | nada em RAM alem da janela; drenagem O(1) por item | RNF-14, RNF-20 | C |

## Rede e broker

| # | Falha | Prob. | Deteccao | Resposta | Req. | Teste |
|---|---|---|---|---|---|---|
| F-30 | Broker recusa conexao | A | `ECONNREFUSED` | backoff com jitter; `Degradado-Rede` | RF-22 | I |
| F-31 | Rota morta (Wi-Fi sem internet) | A | prazo de conexao expira | idem; **aquisicao nao e afetada** | RNF-12 | F (rede injetada) |
| F-32 | Latencia alta / perda de pacotes | A | RTT e retransmissao medidos | janela em voo absorve; metricas | RF-21, RNF-13 | F |
| F-33 | Conexao cai com publicacoes em voo | A | erro de socket | reenvio do que nao recebeu PUBACK (duplicata aceitavel) | RF-20, RF-24 | F |
| F-34 | PUBACK de outro identificador / fora de ordem | M | conferencia do identificador | confirma so o prefixo contiguo | RF-24 | P |
| F-35 | Broker recusa a mensagem (permanente) | B | CONNACK/fechamento repetido para a mesma mensagem | quarentena contada; fila continua | RF-23 | I |
| F-36 | Conexao oscilando (sobe e cai em segundos) | A | contagem de reconexoes | backoff nao reinicia ao primeiro sucesso; histerese no modo | RF-22 | F |
| F-37 | DNS falhando | A | `getaddrinfo` com prazo | como F-31 | RF-22 | F |
| F-38 | Certificado TLS invalido / expirado | M | handshake | `Degradado-Rede` com causa explicita; nunca cai para texto claro | RF-25 | I |

## Processo e barramento interno (DDS)

| # | Falha | Prob. | Deteccao | Resposta | Req. | Teste |
|---|---|---|---|---|---|---|
| F-40 | Componente morre (crash) | M | liveliness do DDS + systemd | systemd reinicia; vizinhos entram em modo de espera com buffer limitado | RF-32 | K |
| F-41 | Componente vivo mas travado | B | watchdog sem progresso | systemd mata e reinicia em <= 10 s | RNF-40 | F (trava injetada) |
| F-42 | Armazenamento lento: aquisicao produz mais do que ele aceita | M | recursos do DDS cheios (`RESOURCE_LIMITS`) | aquisicao descarta **com contagem** no proprio buffer, nunca bloqueia a leitura do CAN | RF-10 | C |
| F-43 | Uplink lento: nao consome | A | -- (desacoplado pelo log) | nenhum efeito sobre aquisicao/aceite | RNF-12 | C |
| F-44 | DDS exposto na rede (descoberta por multicast no Wi-Fi) | M | configuracao | descoberta restrita ao host (loopback/memoria compartilhada); teste de configuracao na CI | RNF-50 | I |
| F-45 | Incompatibilidade de versao de tipo IDL entre processos | M | tipo do DDS (XTypes) / versao no topico | processo recusa o par e reporta; nunca interpreta errado | ADR-0001 | I |
| F-46 | Falta de memoria | B | cgroup `MemoryMax` | todo buffer limitado; OOM e defeito, nao modo | RNF-20, RNF-23 | C |
| F-47 | `SIGTERM` com rede bloqueada | A | -- | encerramento com teto de tempo | RF-33 | F |

## Configuracao e operacao

| # | Falha | Prob. | Deteccao | Resposta | Req. | Teste |
|---|---|---|---|---|---|---|
| F-50 | Configuracao invalida | M | validacao completa na partida | recusa iniciar, todos os erros de uma vez | RF-34 | P |
| F-51 | Configuracao valida mas incoerente (teto do log menor que um segmento) | B | validacao cruzada | idem | RF-34 | U |
| F-52 | Atualizacao de versao com log antigo no disco | M | versao no cabecalho do segmento | le o formato anterior ou recusa com mensagem; nunca reinterpreta | RNF-04 | I |

## Leitura do modelo

Tres regras saem desta tabela e viram principios da arquitetura:

1. **Nenhuma falha de I/O termina um processo.** Termina-se por defeito (violacao de
   invariante), nunca por ambiente. Ambiente ruim vira modo degradado.
2. **Quem le hardware nunca espera ninguem.** A aquisicao so depende do CAN e do proprio
   buffer; tudo depois dela pode atrasar sem derruba-la.
3. **Toda perda tem lugar declarado e contador.** Antes do aceite: buffer da aquisicao e
   socket do kernel. Depois do aceite: so a politica do teto (ADR-0005), com lacuna declarada.
