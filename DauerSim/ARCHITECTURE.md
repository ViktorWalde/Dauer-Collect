# Arquitetura do DauerSim

Arquitetura propria do DauerSim, independente da do DauerCollect. Aqui ficam a fronteira
entre os dois, o nucleo headless, a regra de determinismo, os limites duros e o layout de
codigo que sera criado quando houver codigo. Visao e papel no [README.md](README.md); fases
no roadmap privado (`docsprivate/ROADMAP.md`).

## Relacao com o DauerCollect

Produtos irmaos; nenhum e camada interna do outro.

```mermaid
flowchart TD
    Schemas["Protocolos e schemas comuns e estaveis (PGN, SPN, J1939, unidades)"]
    Schemas --> Collect["DauerCollect (gateway): recebe, persiste, publica, sobrevive a falhas"]
    Schemas --> Sim["DauerSim (simulador): produz telemetria, simula, injeta falhas"]
```

A integracao ocorre so pela fronteira externa, em processos separados:

```mermaid
flowchart LR
    Sim[DauerSim] --> Vcan["SocketCAN / vcan0 (CAN/J1939)"]
    Vcan --> Collect[DauerCollect]
    Collect --> Q[(Fila persistente)]
    Q --> MQTT[MQTT]
    MQTT --> Backend["Backend / consumidor / teste"]
```

## Limites duros

Nunca criar as dependencias:

- `DauerCollect` inclui `DauerSim`;
- `DauerSim` chama `CollectorService` ou qualquer classe interna do coletor;
- `DauerCollect` depende de OpenGL;
- `DauerCollect` compila o nucleo de simulacao.

O DauerCollect permanece independente e utilizavel sem o DauerSim; o DauerSim permanece
independente do coletor. A integracao e so por SocketCAN/CAN/J1939, captura/replay e testes
externos.

## Nucleo headless e renderizacao

O nucleo de simulacao roda 100% sem janela e sem GPU. A visualizacao (fase tardia) e uma
camada externa que **consulta** o estado; nunca o define.

```text
OpenGL Viewer  --consulta estado-->  Simulation Core     (permitido)
Simulation Core --depende de-->      OpenGL              (proibido)
```

Headless serve a CI, testes automatizados, geracao de datasets, reproducao de bugs, QEMU e
execucao acima do tempo real.

## Determinismo

Propriedade central da arquitetura:

```text
mesma versao + mesmo cenario + mesma config + mesmo seed + mesmo timestep
= mesmo resultado observavel
```

Requisitos de projeto para garantir isso:

- timestep fixo (a fisica avanca em passos constantes; referencia canonica:
  "Fix Your Timestep!", Gaffer On Games);
- seed explicito para toda aleatoriedade (ruido de sensor, jitter);
- relogio proprio de simulacao; nenhum uso silencioso do relogio de parede para a fisica;
- ordem estavel de atualizacao dos componentes;
- cenarios versionados e gravacao da config usada;
- checksum/comparacao do estado para testes de regressao.

As taxas sao desacopladas: a renderizacao pode variar sem alterar o resultado.

```text
Simulation timestep: 100 Hz   |  CAN telemetry: 10 Hz  |  Rendering: variavel
```

A taxa de renderizacao nunca controla a taxa da fisica.

## Layout de codigo (criado quando existir)

Areas conceitualmente separadas. Documentadas aqui como alvo; **nao criar diretorios vazios**
agora — cada pasta nasce com o primeiro codigo real dela.

```text
DauerSim/
  README.md          # visao e papel (publico)
  ARCHITECTURE.md    # este documento (publico)
  docsprivate/       # privado, fora do git
    ROADMAP.md       #   fases, escopo, cenarios
    APRENDIZADO.md   #   onde estudar
  # --- futuro, quando houver codigo: ---
  simulation/        # relogio, loop, mundo, cenarios
  models/            # equipamento e componentes simulados
  math/              # vetores, matrizes, quaternions, integradores
  sensors/           # GPS, IMU, motor e sensores virtuais
  faults/            # injecao e agendamento de falhas
  protocols/         # encoder e transmissao CAN/J1939
  recording/         # gravacao, replay e resultados
  rendering/         # visualizacao opcional (fase tardia)
  cli/               # execucao headless e controle por linha de comando
```

## Codigo compartilhavel com o DauerCollect

Compartilhar apenas o pequeno, estavel e semanticamente comum: tipos de PGN/SPN,
encoder/decoder J1939, schemas versionados, unidades, identificadores de equipamento,
estruturas de telemetria realmente comuns.

Nao compartilhar: SQLite, MQTT do Collect, servicos internos do Collect, estado da simulacao,
integradores, modelos fisicos, OpenGL, loop principal, threads, config de cada produto.
Extrair biblioteca comum so quando estabilidade e necessidade estiverem comprovadas; nunca so
porque duas classes tem codigo parecido.

## Principio de engenharia: feito na unha

O nucleo matematico/fisico e o encoder J1939 sao escritos a mao, para aprendizado. A
disciplina que mantem isso saudavel:

- referencia = padrao (SAE J1939, ISO 11898), doc oficial (SocketCAN do kernel), software
  solido consolidado (estudo de comportamento/arquitetura) e literatura; nunca copia de repo
  de individuo aleatorio (criterio e fontes em `docsprivate/APRENDIZADO.md`);
- cada peca (um integrador, uma transformacao, um encoder de PGN) entra pequena, com teste
  deterministico, antes de crescer;
- correcao verificavel: comparar contra solucao analitica ou contra ferramenta de referencia
  quando existir, nao contra "achismo".
