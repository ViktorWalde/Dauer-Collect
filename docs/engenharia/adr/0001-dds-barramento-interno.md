# ADR-0001 -- DDS como barramento interno de eventos

Estado: **Aceito** como direcao (decisao do dono, 2026-12-10). Escolha da implementacao e
entrada em producao condicionadas ao spike do incremento M5.

## Contexto

A V1.0 e um unico laco sincrono: aquisicao, disco e rede no mesmo fio. O diagnostico mostra
que isso faz a rede derrubar a aquisicao (D-03) e limita a vazao ao RTT (D-02). A arquitetura
alvo separa tres componentes, cada um dono de um recurso instavel, e precisa de um meio de
ligacao entre eles com contrato tipado, backpressure, deteccao de morte e de travamento.

## Decisao

Os componentes se comunicam por eventos sobre **DDS** (OMG Data Distribution Service),
configurado para existir **somente dentro do host**. O DDS entra como adaptador de uma porta
de barramento; dominio e aplicacao nao o conhecem.

Implementacao recomendada para o spike: **Eclipse Cyclone DDS** com a ligacao C++
(`cyclonedds-cxx`, ISO/IEC C++ PSM). Motivos: nucleo em C pequeno, uso consolidado (ROS 2),
QoS completa, integracao opcional com memoria compartilhada (iceoryx). Alternativa avaliada no
mesmo spike: eProsima Fast DDS (Apache-2.0, mais recursos, mais pesado).

## Alternativas

| Alternativa | Por que nao (agora) |
|---|---|
| Threads + filas em memoria, um processo | Resolve D-02/D-03, mas sem isolamento de falha (P9) e sem deteccao de vida entre componentes; continua disponivel como adaptador `inproc` para testes e modo monoprocesso |
| Unix domain sockets com protocolo proprio | Reimplementa reliability, historico, liveliness e deadline que o DDS ja especifica |
| MQTT local (broker no host) | Mais um processo critico (o broker) como ponto unico de falha; sem QoS de deadline/liveliness |
| ZeroMQ / nanomsg | Transporte sem contrato tipado nem QoS declarativa; backpressure e deteccao de vida ficam por conta do projeto |

## Consequencias

- **Fim do "zero dependencias externas"**, que era uma propriedade valorizada da V1.0. Passa a
  haver dependencia de runtime (biblioteca DDS) e de build (compilador IDL na mesma versao).
  Fixar versao e hash; build reproduzivel na CI; cross-compile para aarch64.
- **Licenca**: o projeto ainda nao tem licenca. Cyclone DDS e EPL-2.0 ou EDL-1.0 (BSD-3); Fast
  DDS e Apache-2.0. A escolha da licenca do projeto precisa considerar a dependencia.
- **Superficie de ataque**: DDS anuncia participantes por padrao. Configuracao restrita a
  loopback, sem multicast, dominio dedicado e teste na CI que prova o isolamento (F-44).
- **Memoria no alvo**: 512 MB no Pi Zero 2 W. O spike mede RSS e CPU por processo; se nao
  couber no orcamento (04, secao 8), este ADR volta a discussao com os numeros.
- **Testabilidade preservada**: todo teste de componente roda sobre o adaptador `inproc`,
  deterministico. O DDS so aparece em testes de integracao.

## Verificacao

- spike M5: tres processos de prova trocando os topicos da secao 4.2 no alvo, com RSS, CPU e
  latencia medidos sob carga de RNF-10;
- teste de isolamento: descoberta a partir de outro namespace de rede falha;
- teste de vida: matar um processo gera evento de liveliness nos outros em <= lease.
