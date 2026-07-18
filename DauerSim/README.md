# DauerSim

Simulador deterministico headless em C++, **produto irmao** do DauerCollect (ver
[../README.md](../README.md)). E uma extensao separada, com casa propria nesta pasta e
documentacao **desacoplada** do coletor. Nao e camada interna de ninguem.

Status: decisao e visao registradas, **sem implementacao ainda**. Nada de OpenGL, fisica
avancada ou motor grafico nesta fase. Primeiro contratos e encaixe no ecossistema.

## Mapa da documentacao (desacoplada do DauerCollect)

Publico:

- [ARCHITECTURE.md](ARCHITECTURE.md) — arquitetura propria: fronteira com o coletor,
  nucleo headless, determinismo, limites duros e o layout de codigo futuro.

Privado (local, fora do git, em `docsprivate/`):

- `docsprivate/ROADMAP.md` — fases 0 a 7, escopo (dentro/fora), primeiro equipamento
  simulado, cenarios iniciais e os portoes de evolucao.
- `docsprivate/APRENDIZADO.md` — onde estudar matematica/fisica/protocolos: canais
  (PT/EN/DE), livros e software solido de referencia.

## Papel: consolidar o DauerCollect ate a V1.0 (MVP)

Nesta fase, o DauerSim existe para levar o DauerCollect a uma V1.0 testavel e defensavel
(um MVP) **sem hardware fisico**. E o banco de provas (SIL, software-in-the-loop) que
exercita o coletor pela fronteira externa real (SocketCAN/vcan). Prioridade e sempre o
DauerCollect; a fisica e a visualizacao do proprio DauerSim vem depois dessa V1.0. A
definicao de "V1.0/MVP" esta no roadmap privado (`docsprivate/ROADMAP.md`).

## Decisao: feito na unha (na mao)

Existem solucoes prontas de simulacao, mas a escolha deliberada e **construir o simulador na
unha, ao menos uma vez**, para aprender a matematica e a fisica de verdade. Regras dessa
decisao:

- Referencia = software solido e consolidado (estudar comportamento e arquitetura) e
  literatura/canais de qualidade — nunca copiar de repositorio de individuo aleatorio no
  GitHub. Fontes e criterio em `docsprivate/APRENDIZADO.md` (privado).
- Padroes (SAE J1939, ISO 11898) e docs oficiais (SocketCAN do kernel) sao a base do que for
  protocolo.
- Comecar pequeno e verificavel: cada peca de matematica/fisica precisa ser testavel e
  deterministica antes de crescer.

## O que e / por que existe

O DauerCollect consome dados que, em producao, viriam de maquinas agricolas, ECUs, sensores e
interfaces CAN. Durante o desenvolvimento nem sempre ha maquina real, rede CAN fisica,
adaptador CAN ou condicoes de falha. Sem uma fonte controlada, os testes ficam presos a
valores fixos e mocks que nao representam a fronteira real. O DauerSim preenche essa lacuna:
gera telemetria coerente, codifica como CAN/J1939 e transmite por vcan, com falhas
controladas e reproduziveis, para validar o coletor ponta a ponta.

## Justificativa pragmatica (resumo)

Construir um simulador-companheiro e pratica reconhecida (simulation-driven / digital twin
para CI) quando falta hardware, desde que se comece pela separacao arquitetural (o coletor ja
tem, via portas) e o simulador fique enxuto ate a V1.0. O criterio arquitetural esta no
[ARCHITECTURE.md](ARCHITECTURE.md); o roadmap detalhado fica em `docsprivate/ROADMAP.md`
(privado).

## Escopo resumido

Dentro (inicial): fonte determinista de telemetria, encoder de um subconjunto J1939, envio
por vcan, injecao de falhas, cenarios versionados, execucao headless para validar o coletor.

Fora (inicial): game engine, engine grafica/fisica generica, editor de cenas, concorrente de
Unity/Unreal/Gazebo/CARLA, J1939 completo, realismo visual como prioridade, reorganizar o
DauerCollect. Detalhe no roadmap privado (`docsprivate/ROADMAP.md`).
