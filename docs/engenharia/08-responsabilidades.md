# 08 -- Separacao de Responsabilidades

Metodo do dono para dividir codigo por responsabilidade, adaptado a este projeto. Onde o
metodo coincide com o que ja existe ([04](04-arquitetura.md), [07](07-estrutura-de-pastas.md),
portoes de [05](05-verificacao-e-ci.md)), ele so da nome e mecanismo ao que ja vale. Onde
diverge, a secao 6 registra como fica e por que.

A meta e uma so: **erro de arquitetura tem de reprovar numa checagem**, nao depender de
alguem lembrar. Regra sem mecanismo e desejo; a secao 3 diz, regra a regra, qual mecanismo a
garante e em que estado ele esta hoje.

## 1. Vocabulario no projeto

| Nivel do metodo | Hoje (V1.0) | Alvo |
|---|---|---|
| Processo | um: `dauercollect` | tres, `dc-acquire`, `dc-store`, `dc-uplink`, ligados pelo barramento (M5) |
| Componente | camada: `include/dauercollect/<camada>/` + `src/<camada>/`, todas no mesmo target `dauercollect` | um target CMake por camada (secao 4) |
| Arquivo | par `.hpp`/`.cpp` da mesma unidade | igual |
| Item | classe, funcao, constante | igual |
| Raiz de composicao | `apps/dauercollect.cpp` | um `main` por processo em `apps/` |

O par `.hpp`/`.cpp` conta como **um** arquivo do metodo: a responsabilidade e a mesma, e o
`.cpp` so existe porque C++ separa declaracao de definicao.

## 2. Os principios, aplicados

### 2.1 Responsabilidade e decisao escondida, nao tamanho

Cada unidade esconde uma decisao que pode mudar, e essa decisao e o unico motivo para ela
mudar (Parnas, 1972). Um arquivo de 150 linhas pode misturar tres assuntos; um de 450 pode
ter um so. O que divide arquivo e responsabilidade, nunca numero de linhas. O limite de
tamanho vale por funcao, medido por complexidade.

Parte dos headers ja declara a responsabilidade no comentario de abertura (6 de 23; ver
`include/dauercollect/queue/reading_queue.hpp`). A secao 2.9 transforma isso em campo fixo.

### 2.2 Dependencias descem, sem ciclo

Cada componente tem um **rank** e so usa rank menor. Com toda aresta descendo, ciclo e
impossivel, inclusive o que passaria por teste. E a regra de [07](07-estrutura-de-pastas.md),
secao 2, escrita como numero. A coluna "Inclui" e o que cada camada inclui diretamente,
pelo pre-processador (`g++ -E -dI`), no codigo da `main` em 220b0c1. Hoje:

| Rank | Componente | Inclui |
|---|---|---|
| 0 | `domain` | so a stdlib |
| 0 | `platform` | stdlib e sistema operacional |
| 1 | `serialization` | `domain`, `platform/number_scanning` |
| 1 | `acquisition` | `domain`, `platform`, sistema |
| 2 | `queue` | `domain`, `serialization`, `platform`, sistema |
| 2 | `uplink` | `domain`, `serialization`, `platform`, sistema |
| 3 | `app` | `platform/number_scanning` e so as portas de `acquisition`, `queue` e `uplink`; `domain` chega pelas portas |
| 4 | `apps/` | tudo; unico lugar que conhece adaptador concreto |

Mesmo rank nao se usa: `queue` e `uplink` sao vizinhos e nao se conhecem. Os componentes
alvo (`timebase`, `store`, `bus`, `health`) recebem rank quando nascem; a regra de 07 ja os
ordena sem ciclo.

O CMake nao garante nada disso: aceita ciclo entre bibliotecas estaticas. Quem garante hoje e
`ci/checks/layers.py` (secao 3).

### 2.3 A mesma regra em todo nivel

Processo -> componente -> arquivo -> item: quem esta em cima usa quem esta embaixo, nunca o
contrario.

- **Entre processos** (M5): so o barramento, e so com fatos do dono (P8, P9).
- **Entre componentes**: o rank.
- **Entre arquivos de um componente**: o condutor inclui os especialistas dele; especialista
  nunca inclui condutor. Sem checagem hoje.

### 2.4 Cada fato tem um dono

Aqui nao ha interface grafica; o dono de um fato e quem o torna duravel ou quem o publica.
E o P6 ("estado duravel tem um unico dono"). O D-01 e o que acontece quando um fato, a ultima
sequencia emitida, nao tem dono duravel. O teste de lugar continua valendo: se um utilitario
de linha de comando (inspecionar a fila, reprocessar o journal) precisaria de uma regra, ela
mora no componente, nao no `main`.

### 2.5 Portas e adaptadores

E o P10. O nucleo declara como porta o que precisa do mundo; o adaptador real mora na borda;
o duble de teste e **um por porta**, compartilhado pelos testes e fora do produto.

| Porta | Hoje | Adaptador real | Duble |
|---|---|---|---|
| `acquisition::ReadingSource` | existe | `socketcan_reading_source` | local de `app_tests.cpp` |
| `queue::ReadingQueue` | existe | `journal_reading_queue` | `in_memory_reading_queue`, **dentro da biblioteca de produto** |
| `uplink::ReadingPublisher` | existe | `mqtt_reading_publisher` | local de `app_tests.cpp` |
| relogio monotonico | nao existe; `mqtt_reading_publisher` e `simulated_reading_source` chamam `steady_clock` direto | -- | -- |
| relogio de parede | nao existe; `socketcan_reading_source` chama `system_clock::now()` para o instante da leitura | -- | -- |
| barramento | M4 | `bus/inproc`, `bus/dds` (M5) | `bus/inproc` |

Tres diferencas para o metodo:

- A porta mora hoje na mesma pasta do adaptador (`acquisition/reading_source.hpp` ao lado
  do SocketCAN). A arvore alvo de 07 separa adaptador em subpasta.
- `ScriptedSource` e `ControllablePublisher` sao locais de `app_tests.cpp`. Ao nascer o
  segundo usuario, sobem para `tests/support/`.
- `InMemoryReadingQueue` e duble compilado no produto. O header justifica (implementacao
  real da porta, e coletor sem disco em bancada), mas hoje so os testes a usam: `apps/` nao
  a liga. Pelo metodo, ela vai para um target `*_testing`. Decisao na secao 7.

O tempo so anda pelo relogio falso: nenhum teste depende de `sleep`. A secao 6 diz quando a
porta de relogio nasce.

### 2.6 Uma raiz de composicao

So `apps/` cria objetos e liga portas. Nenhum outro codigo cria a propria infraestrutura. O
`layers.py` ja garante a metade que importa: `app` nao inclui adaptador nem header de sistema.

### 2.7 Extensao em vez de edicao

Comportamento novo entra como implementacao nova de uma porta, sem mexer no especialista. A
porta nasce com o segundo uso, nunca de antemao; o duble de teste conta como segundo uso,
porque o P10 exige teste deterministico.

Chamada virtual tem custo. Nada de porta num caminho que roda por byte. O caminho mais quente
daqui e por quadro CAN; o custo real ali sai da bancada do M2 (RNF-90), nao de estimativa.

### 2.8 Tres papeis de arquivo

| Papel | Faz | Nao faz |
|---|---|---|
| Especialista | uma responsabilidade; so muda quando ela muda | comandar alguem alem de especialistas abaixo dele |
| Coordenador | conduz um subcontexto: chama, repassa resultados, decide a ordem. E uma pasta com os especialistas dela | calculo proprio, que vai para um especialista |
| Orquestrador | o mesmo, para o componente inteiro; e o ponto de entrada | o mesmo |

- Nenhum arquivo chama quem o comanda; resultado sobe como valor de retorno.
- Cada condutor comanda de 3 a 5 arquivos. **[provisorio]**: hipotese tirada da memoria de
  trabalho (Cowan, 2001), a medir (secao 5). Acima de 5, agrupa-se numa pasta coordenadora.
- Orquestrador que comanda sozinho todos os especialistas e arquivo-deus.
- A raiz de composicao (`apps/`) nao e orquestrador: ela monta e entrega o controle.

Leitura do codigo de hoje, como **sinal** para a revisao, nao como veredito:

- **Especialistas claros**: `domain/*`, `serialization/reading_json`, `uplink/mqtt_codec`.
- **`uplink/mqtt_reading_publisher` (457 linhas)**: conduz a sessao MQTT e tambem faz E/S de
  socket no mesmo arquivo. Mistura condutor e especialista. A reescrita do uplink e do M4
  (D-02, D-03); nao se adianta.
- **`queue/journal_reading_queue` (384 linhas)**: substituido pelo `store` no M3.

### 2.9 Cada arquivo declara o que e

Comentario de abertura do `.hpp`, com cinco campos. Arquivo sem par (`apps/`, testes, fuzz)
carrega o seu no `.cpp`.

```cpp
/// Responsabilidade: <uma frase com a decisao escondida>
/// Papel: especialista | coordenador | orquestrador | raiz de composicao
/// Comandado por: <arquivo ou componente>
/// Criticidade: dados, disponibilidade  [provisorio]
/// Documentado em: docs/engenharia/<doc>.md, secao <n>
```

Niveis de criticidade, ligados aos invariantes da V1.0 (`docs/ARCHITECTURE.md`):

| Nivel | Um defeito pode | Aqui |
|---|---|---|
| dados | perder ou corromper dado | leitura aceita sumir ou mudar: invariantes 1, 2, 3 e 5 |
| seguranca | atravessar fronteira de confianca | credencial MQTT, quadro CAN, journal lido do disco, TLS (M6) |
| disponibilidade | derrubar o processo | invariante 4 e P1 |
| degradado | piorar sem perder nada | log, metrica, desempenho |

A criticidade sai de medicao, nao de intuicao: enumerar os defeitos possiveis do arquivo e
ver quais sobrevivem ao compilador e aos testes. Sem ferramenta de mutantes na CI, ela e
declarada `[provisorio]`, no mesmo sentido dos numeros de 02.

### 2.10 Diagramas por componente, gerados do codigo

- **Grafo de arquivos** de cada componente: gerado pelo mesmo parser de includes do
  `layers.py`, em mermaid, com modo de checagem na CI, que reprova quando o doc diverge do
  codigo (como o `check-format`).
- **Grafo de itens** de cada especialista: exige AST; so quando houver ferramenta.
- **Fluxo de cada condutor** (sequencia): a mao, porque exige julgamento. Ponto de entrada que
  so reexporta nao tem fluxo.

O lugar natural e o `docs/MAPA.md`, que ja descreve a V1.0 arquivo a arquivo.

### 2.11 A revisao julga a responsabilidade

Cinco criterios, no PR:

1. Todo item serve a frase do cabecalho.
2. A frase nomeia um assunto so. Um "e" entre dois assuntos que mudam por motivos diferentes
   sao dois arquivos.
3. Os itens formam um grupo so. Grupos que nunca se usam sao responsabilidades separadas.
4. Mudanca fora da frase aparece no diff.
5. O papel se mantem.

Nenhum numero decide sentido. A ferramenta mostra sinais; a revisao decide.

### 2.12 Contra o excesso de engenharia

- Componente, pasta e porta nascem com o primeiro codigo que precisa deles; nada nasce vazio.
  E a regra de 07.
- Dois componentes que sempre mudam juntos viram um. O sinal e o historico: arquivos que
  aparecem juntos em quase todo commit.

## 3. A escada da garantia, regra a regra

Ordem de preferencia: (1) compilador, por construcao; (2) checagem automatica na CI sobre a
estrutura, provada por mutante (uma violacao de proposito tem de reprovar); (3) revisao por
criterio escrito.

| Regra | Mecanismo | Estado hoje |
|---|---|---|
| Warning e erro | `-Werror` (`cmake/Warnings.cmake`); clang-tidy com `WarningsAsErrors: '*'` e versao fixa | **existe** (M0) |
| Dependencia desce, sem ciclo | `ci/checks/layers.py` no job `static` | **parcial**: le `#include` por expressao regular, cobre `include/` e `src/` (nao `apps/`, `tests/`, `fuzz/`), e nao tem mutante |
| Ciclo entre targets | rank como propriedade de target, checado no configure | **nao se aplica**: um target so |
| So a API publica e visivel | headers internos em `src/`, fora do `FILE_SET` publico | **nao existe**: todo header esta em `include/` e e publico |
| Duble fora do produto | target `*_testing` que nenhum target de produto linka | **parcial**: `ScriptedSource` e `ControllablePublisher` vivem nos `.cpp` de teste; `InMemoryReadingQueue` esta na biblioteca; sem checagem |
| Uma raiz de composicao | `layers.py`: `app` nao inclui adaptador nem sistema | **existe** para o nucleo |
| Funcao proibida fora do lugar (`fork`, `exec`, `thread`, socket) | header de sistema barrado no nucleo (`layers.py`) | **parcial**: nas camadas de borda nao ha restricao por funcao |
| Codigo morto | `-Wunused-function` em item de ligacao interna | **existe**, se o que nao e API ficar em namespace anonimo (revisao) |
| Tamanho de funcao por complexidade | `readability-function-cognitive-complexity` | **desligado** em `.clang-tidy` |
| Cabecalho de cinco campos | checagem de presenca dos campos | **nao existe** |
| Diagramas gerados | gerador com modo de checagem | **nao existe** |
| Criticidade medida | testes de mutacao | **nao existe** |
| 3 a 5 arquivos por condutor | revisao + medicao | **revisao**, sem dado |

## 4. C++23 com CMake, neste projeto

- **Modulos nomeados: nao agora.** A imagem da CI usa GCC 14, clang 18 e CMake 3.28, e os
  portoes incluem clang-tidy 21.1.6 e cppcheck. O risco esta no suporte dessas ferramentas a
  modulos, e nada disso foi medido. Decidir so por spike medido na imagem (build, tidy,
  cppcheck, cobertura, Valgrind), nunca por preferencia. Ate la, visibilidade e header interno
  em `src/` mais checagem.
- **Componente = target.** Um target por camada, `target_link_libraries(... PRIVATE ...)` por
  padrao e `PUBLIC` so quando o tipo aparece na API. Com isso o rank vira propriedade do target
  (`set_target_properties(dauercollect_domain PROPERTIES DAUERCOLLECT_RANK 0)`) e a checagem
  passa a ser sobre o grafo de targets, inclusive os de teste.
- **Porta: classe abstrata com `virtual`**, como as tres de hoje. `concept` com template so se
  a bancada do M2 mostrar custo no caminho por quadro CAN.
- **Duble: target `dauercollect_<camada>_testing`**, linkado so por executavel de teste.

## 5. Ordem de adocao, dentro do roteiro

Nada aqui adianta incremento: cada item tem escopo proprio, e um PR por escopo.

| # | Passo | Quando |
|---|---|---|
| 1 | Tabela de componentes com rank (secao 2.2) | este documento |
| 2 | Warning como erro e `PRIVATE` por padrao | ja existe (M0) |
| 3 | Mutantes do `layers.py`: um ciclo, uma aresta subindo, uma no mesmo rank, um header de sistema no nucleo; e cobertura de `apps/`, `tests/` e `fuzz/` | ferramenta de CI, pode entrar ja |
| 4 | `readability-function-cognitive-complexity` ligado, com limiar medido no codigo atual e catraca (nunca sobe) | ferramenta de CI, pode entrar ja |
| 5 | Cabecalho de cinco campos e checagem de presenca | decisao do dono (secao 7) |
| 6 | Um target por camada, rank no CMake, regra `*_testing` | decisao do dono: antes do M3 ou junto com o `store` |
| 7 | Porta de relogio monotonico | M4, primeiro uso testavel (backoff e janela do uplink) |
| 8 | Diagramas gerados com checagem | depois do passo 6 |
| 9 | Testes de mutacao (Mull ou outro) | spike medido; sem data |
| 10 | Faixa de 3 a 5: registrar, por condutor, arquivos comandados, frequencia de mudanca e mutantes sobreviventes | a cada incremento, a partir do M3 |

## 6. Onde o metodo e o projeto divergiam

| Ponto | Metodo | Projeto | Como fica |
|---|---|---|---|
| Checagem por texto | "nunca por busca de texto" | `layers.py` le `#include` por regex | Fica, com mutantes, ate existir grafo de targets (passo 6). Hoje a regra e por pasta dentro de um target so, e o include e a unica aresta que existe. |
| Porta de antemao | porta nasce com o segundo uso | P10 pede relogio, barramento, disco e rede por porta | Conciliados: o duble do teste deterministico e o segundo uso. Porta so nasce quando o primeiro teste precisa dela. |
| Relogio primeiro | comecar pela porta de relogio | `timebase` e M6 (ADR-0006) | Separados: relogio **monotonico** (prazo, backoff) nasce no M4; modelo de tempo **de parede** continua no M6. |
| Pasta com menos de 3 | nao nasce | "pasta nasce com o primeiro conteudo real" (07) | Camada segue 07. Subpasta coordenadora dentro de camada so nasce com 3 arquivos ou mais. |
| Modulos | preferir, se o toolchain aguentar | nada medido | Adiado ate spike medido (secao 4). |
| Backend e interface | o backend e dono do fato | nao ha interface | O dono e quem torna o fato duravel (P6) ou o publica (P8). |
| Medidas do Vectis | custo de chamada, criticidade de `lib.rs` | outro projeto, outra linguagem | Nenhum numero importado; tudo se mede aqui. |

## 7. Decisoes pendentes do dono

| Decisao | Opcoes |
|---|---|
| Adotar este documento como regra | sim; sim com ajustes; nao |
| Cabecalho de cinco campos | todos os arquivos num PR so; ou cada arquivo ganha o seu quando for tocado |
| Quando dividir em um target por camada | antes do M3, como passo proprio; ou junto com o `store` no M3 |
| Faixa de 3 a 5 por condutor | aceitar como `[provisorio]` a medir; ou outra faixa |
| `InMemoryReadingQueue` | sai do produto para `dauercollect_queue_testing`; ou fica, e `apps/` ganha o modo sem disco que o header promete |
