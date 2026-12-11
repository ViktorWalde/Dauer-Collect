# 02 -- Requisitos

Requisitos do DauerCollect a partir da V1.0, escritos a partir do diagnostico
([01](01-diagnostico.md)). Cada requisito tem identificador estavel, rastreia o achado que o
motivou e diz **como sera verificado** -- requisito sem verificacao e desejo.

## Premissa que organiza tudo

**Falha e o estado normal de operacao, nao a excecao.** Em campo, a rede cai varias vezes por
dia, o relogio comeca errado, o disco enche e cansa, a energia some no meio da escrita e o
barramento ora emudece, ora satura. Todo requisito abaixo e escrito para esse ambiente; o
caminho feliz e o caso particular.

Consequencias de redacao:

- "deve funcionar" nao basta; cada requisito diz o que acontece **quando** algo falha;
- toda perda de dado e permitida **somente** onde o requisito a declara, e sempre contada;
- todo limite de recurso tem numero, mesmo provisorio, e o numero provisorio esta marcado.

## Ambiente de referencia

| Item | Valor de referencia | Origem |
|---|---|---|
| Alvo | Raspberry Pi Zero 2 W: 4x Cortex-A53 1 GHz, 512 MB, microSD, Wi-Fi 2.4 GHz, sem RTC | HARDWARE_RESEARCH.md |
| Barramento | J1939 a 250 kbit/s (pico 500 kbit/s, J1939-14) | SAE J1939 |
| Rede | Wi-Fi rural ou celular: RTT 50--500 ms, perda 0--10 %, quedas de minutos a dias | premissa de campo |
| Energia | corte sem aviso a qualquer instante | premissa de campo |
| Armazenamento | microSD de 8--32 GB, `fsync` de 2 a 50 ms, desgaste por escrita | premissa de campo |

Valores marcados **[provisorio]** dependem de medicao no alvo (ver RNF-90).

## Glossario minimo

- **Observacao**: um SPN decodificado de um quadro, com instante e qualidade do relogio.
- **Aceite**: o momento em que a observacao passa a ser duravel (gravada e sincronizada no
  log). Antes do aceite, perda e permitida mas contada; depois, nao.
- **Entrega**: confirmacao do broker (PUBACK) para uma observacao aceita.
- **Lacuna declarada**: faixa de sequencia que o coletor informa explicitamente como perdida.

---

## Requisitos funcionais

### Aquisicao

| ID | Requisito | Verificacao | Origem |
|---|---|---|---|
| RF-01 | Ler quadros J1939 de uma interface SocketCAN e decodificar os PGN/SPN da tabela configurada. | unidade + fuzz de decodificacao; bancada vcan | V1.0 |
| RF-02 | Descartar quadro nao estendido, RTR e de erro; marcadores 0xFF/0xFE nao viram medida. | unidade + fuzz | V1.0 |
| RF-03 | Registrar, por interface, quadros recebidos, decodificados, ignorados (PGN desconhecido) e **descartados pelo kernel** (`SO_RXQ_OVFL`). | integracao vcan com saturacao | D-03 |
| RF-04 | Registrar o estado do barramento (error-active, error-passive, bus-off) a partir dos quadros de erro do SocketCAN, e o silencio do barramento (nenhum quadro por intervalo configuravel). | integracao vcan com injecao | modelo de falhas |
| RF-05 | Cada observacao carrega: instante monotonico de recepcao, instante de parede, identificador do boot e **qualidade do relogio** (sincronizado, nao sincronizado, salto detectado). | unidade com relogio falso | D-08 |

### Aceite e armazenamento

| ID | Requisito | Verificacao | Origem |
|---|---|---|---|
| RF-10 | Toda observacao e aceita ou contada como descartada, nunca as duas e nunca nenhuma das duas. | propriedade: recebidas = aceitas + descartadas | D-03 |
| RF-11 | A sequencia e atribuida no aceite, por equipamento, estritamente crescente **atraves de reinicio, queda, compactacao e fila vazia**. | teste de reinicio com fila vazia; crash test | **D-01** |
| RF-12 | O log aceita escrita de um unico processo; uma segunda instancia sobre o mesmo log recusa iniciar com mensagem clara. | integracao: duas instancias | D-09 |
| RF-13 | Identidade (frota, equipamento) tem alfabeto **e tamanho** limitados na fronteira, de modo que o topico MQTT sempre caiba no protocolo. | unidade + fuzz | D-07 |
| RF-14 | Teto de armazenamento configuravel (bytes) com politica explicita ao atingi-lo (ADR-0005), gerando lacuna declarada, contador e evento. | teste de disco cheio | D-04 |
| RF-15 | A abertura recupera o log apos qualquer corte de energia, cortando so o rabo invalido, e registra quantos bytes e registros foram cortados. | fuzz do replay + crash test | V1.0 |

### Entrega

| ID | Requisito | Verificacao | Origem |
|---|---|---|---|
| RF-20 | Publicar observacoes aceitas por MQTT 3.1.1 QoS 1, ao-menos-uma-vez, em ordem de sequencia por equipamento. | contrato contra Mosquitto | V1.0 |
| RF-21 | Manter ate N publicacoes em voo (janela configuravel) e agrupar varias observacoes por mensagem, sob contrato versionado. | contrato + carga | **D-02** |
| RF-22 | Reconectar com backoff exponencial com jitter, teto configuravel, e prazo em toda operacao de rede. | teste com rede injetada (recusa, rota morta, latencia) | D-03 |
| RF-23 | Distinguir falha transitoria (rede, broker) de falha permanente (mensagem recusada); mensagem com falha permanente vai para quarentena contada, sem bloquear a fila. | unidade + contrato | D-13 |
| RF-24 | Confirmar ao armazenamento so o **prefixo contiguo** entregue; entrega fora de ordem dentro da janela nao confirma alem do primeiro buraco. | propriedade | invariante 3 |
| RF-25 | Uplink com TLS e credenciais lidas de arquivo/credencial do systemd, nunca da linha de comando. | integracao com broker TLS | D-10 |

### Operacao, saude e controle

| ID | Requisito | Verificacao | Origem |
|---|---|---|---|
| RF-30 | Cada componente expoe modo de operacao (Normal, Degradado-Rede, Degradado-Disco, Degradado-Relogio, Sobrecarga, Encerrando) e o publica a cada transicao. | unidade da maquina de estados + integracao | modelo de falhas |
| RF-31 | Metricas: profundidade e idade da fila, bytes do log, disco livre, quadros por estado, descartes por causa, vazao e latencia de entrega, reconexoes, estado do relogio. | integracao | D-11 |
| RF-32 | Supervisao: cada processo notifica o watchdog do systemd so quando seu laco faz progresso; componente sem progresso e reiniciado. | teste de travamento injetado | D-11 |
| RF-33 | Encerramento ordenado com teto de tempo garantido, independente do estado da rede. | teste com rede bloqueada + SIGTERM | D-15 |
| RF-34 | Configuracao validada inteira na partida, com todos os erros relatados de uma vez; nada invalido chega a execucao. | unidade + fuzz da configuracao | D-14 |
| RF-35 | Log estruturado para o journald, por transicao de estado, nunca por ciclo. | inspecao + teste | V1.0 |

---

## Requisitos nao funcionais

Escritos como **cenarios de qualidade**: fonte do estimulo, estimulo, ambiente, resposta
esperada e medida. A medida e o que a CI ou a bancada verifica.

### Confiabilidade e durabilidade

| ID | Cenario | Medida |
|---|---|---|
| RNF-01 | Energia cortada em instante arbitrario, em qualquer modo. | 0 observacoes aceitas perdidas; 0 sequencias repetidas apos o reinicio. |
| RNF-02 | Energia cortada antes do aceite. | perda limitada a no maximo **250 ms** de observacoes [provisorio] (janela do commit em grupo, ADR-0003). |
| RNF-03 | Processo morto (`SIGKILL`) em cada ponto de escrita enumerado do log, inclusive durante compactacao/remocao de segmento. | 0 perdas de aceitas; log abre na primeira tentativa. |
| RNF-04 | Conteudo arbitrario no arquivo do log (corrupcao, edicao). | abertura nunca falha por conteudo; nunca comportamento indefinido (fuzz + UBSan). |
| RNF-05 | Disco cheio, `EIO` ou remontagem somente leitura. | o processo **nao termina**; entra em Degradado-Disco; aquisicao continua com buffer limitado e descarte contado; volta sozinho quando o disco volta. |

### Desempenho e pressao

| ID | Cenario | Medida |
|---|---|---|
| RNF-10 | Barramento a 100 % de carga a 250 kbit/s (~1 850 quadros/s), por 24 h, no alvo. | 0 quadros descartados pelo kernel atribuiveis ao coletor; CPU media < 50 % de um nucleo [provisorio]. |
| RNF-11 | Pico de 500 kbit/s por 60 s. | descartes contados e reportados; nenhuma falha de processo; recuperacao sem intervencao. |
| RNF-12 | Uplink lento, perdendo pacotes ou fora do ar por qualquer tempo. | taxa de aquisicao e de aceite **inalteradas** (isolamento total entre entrega e aquisicao). |
| RNF-13 | Uplink disponivel com RTT de 300 ms. | vazao de entrega >= **3x** a taxa media de aceite [provisorio], para que o backlog drene. |
| RNF-14 | Backlog de 7 dias no disco quando a rede volta. | drenagem com custo de escrita O(1) por observacao entregue (sem compactacao quadratica, D-05); aquisicao inalterada durante a drenagem. |

### Recursos

| ID | Cenario | Medida |
|---|---|---|
| RNF-20 | Qualquer tamanho de backlog. | RSS total de todos os processos <= **96 MB** [provisorio], **independente** do backlog (nada de backlog em RAM, D-04). |
| RNF-21 | Reinicio com log de qualquer tamanho. | coletando de novo em <= **5 s** [provisorio], independente do tamanho do log. |
| RNF-22 | Operacao continua. | escrita no microSD <= **2 GB/dia** [provisorio] a 57 observacoes/s; registro binario compacto e escrita em grupo. |
| RNF-23 | Toda fila, buffer, janela e tabela. | limitada por configuracao; nenhuma estrutura cresce sem teto. |

### Tempo

| ID | Cenario | Medida |
|---|---|---|
| RNF-30 | Boot sem rede (relogio de parede errado). | 100 % das observacoes marcadas com qualidade de relogio; instante monotonico + boot id sempre presentes, permitindo corrigir depois. |
| RNF-31 | Salto do relogio de parede (NTP, ajuste manual). | salto detectado e registrado; nenhuma decisao interna (prazos, backoff, keep-alive) usa relogio de parede. |

### Observabilidade e operacao

| ID | Cenario | Medida |
|---|---|---|
| RNF-40 | Componente travado (sem progresso). | detectado em <= **10 s**; reiniciado pelo systemd; evento registrado. |
| RNF-41 | Qualquer descarte, lacuna ou quarentena. | aparece em contador **e** em log por transicao **e** no fluxo de dados (lacuna declarada) -- nunca so num deles. |
| RNF-42 | Operador em campo, so com `journalctl` e `systemctl`. | estado de cada componente e causa da ultima falha legiveis sem ferramenta extra. |

### Seguranca

| ID | Cenario | Medida |
|---|---|---|
| RNF-50 | Atacante na mesma rede Wi-Fi. | barramento interno (DDS) **inacessivel** de fora do host; uplink com TLS; nenhuma credencial em argv, ambiente de outro processo ou log. |
| RNF-51 | Entrada maliciosa no barramento CAN, no broker ou no disco. | nenhuma leitura fora de limites, nenhum UB, nenhuma alocacao sem teto (fuzz + sanitizers na CI). |
| RNF-52 | Execucao como servico. | menor privilegio do systemd mantido (DynamicUser, ProtectSystem, filtro de syscalls), por processo. |

### Manutenibilidade, testabilidade e portabilidade

| ID | Cenario | Medida |
|---|---|---|
| RNF-60 | Qualquer teste do repositorio. | deterministico: sem relogio de parede, sem sorte, sem dependencia de ordem; a mesma entrada da o mesmo resultado. |
| RNF-61 | Todo modo de falha do [03](03-modelo-de-falhas.md). | tem ao menos um teste automatizado que o injeta; a tabela do modelo de falhas aponta o teste. |
| RNF-62 | Dominio e aplicacao. | nao incluem header de DDS, Linux, socket, arquivo ou MQTT (verificado por regra de dependencia na CI). |
| RNF-63 | Build. | x86_64 e aarch64; testes rodando em aarch64 (QEMU na CI, alvo real na bancada). |
| RNF-64 | Mudanca de codigo C++. | so entra por PR com todos os checks obrigatorios verdes ([05](05-verificacao-e-ci.md)). |

### Medicao pendente

| ID | Requisito |
|---|---|
| RNF-90 | Antes de fechar os valores [provisorio]: medir no alvo `fsync` do microSD, vazao de escrita, RTT tipico do campo, taxa real de observacoes de uma maquina e consumo de memoria do DDS escolhido. Cada numero medido substitui o provisorio aqui, com data e metodo. |

## Fora de escopo, por decisao

- consumidor/backend (Go) -- outro produto;
- varias maquinas fisicas por coletor -- a arquitetura nao impede, mas nao e requisito agora;
- configuracao remota pelo broker -- abre superficie de ataque e precisa de desenho proprio;
- persistencia via servico de durabilidade do DDS -- ver ADR-0002 para o porque.
