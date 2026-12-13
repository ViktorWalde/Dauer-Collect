# 05 -- Verificacao, CI Local e GitHub Actions

Como o projeto prova que cumpre [02](02-requisitos.md) e trata cada falha de
[03](03-modelo-de-falhas.md). Esta e a **rede de seguranca do incremento M0**: ela existe
antes de qualquer mudanca de C++ (RNF-64).

Status: **implementado no M0** (PR #1). A protecao da `main` (regra 1) e configurada no GitHub,
fora do repositorio.

## 1. Regras da disciplina

1. **Nenhum C++ entra sem PR verde.** `main` protegida: PR obrigatorio, um unico check
   agregador obrigatorio (`ci-ok`), branch atualizada, historico linear, sem push forcado.
2. **Uma fonte de verdade para os jobs.** Cada job e um script em `ci/jobs/`. O GitHub Actions
   e o `ci/run-local.sh` chamam **os mesmos scripts, na mesma imagem de container**. Hoje
   `ci.yml` e `ci-local.sh` descrevem os jobs em dois lugares (E-05) e usam CMake diferente
   (E-04); isso acaba.
3. **Toolchain fixada no conteudo da imagem.** `ci/image/Dockerfile` fixa a imagem base por
   digest, a toolchain do apt por versao explicita (GCC, clang e seu runtime, CMake,
   Valgrind, cppcheck), o restante dos pacotes por snapshot datado (`snapshot.ubuntu.com`,
   so em amd64) e as ferramentas estaticas e o actionlint por versao e hash. Atualizar
   toolchain e um PR que muda um desses valores.

   Assimetria declarada: o arm64 le `ports.ubuntu.com`, que o apt nao mapeia para snapshot e
   cujo snapshot nao e publico. Em arm64 a toolchain e identica (mesmas versoes explicitas);
   as dependencias dela flutuam dentro do Ubuntu 24.04. Se uma versao fixada sumir do
   repositorio, a construcao reprova em vez de trocar de versao.

   Implementado no M0 de forma diferente do desenho inicial (publicar no GHCR e referenciar
   por digest): cada job **constroi** a imagem a partir do Dockerfile, com cache do Actions.
   Com tudo fixado dentro do Dockerfile o resultado e o mesmo, e cai o ovo-e-galinha de
   precisar publicar a imagem antes de a CI que a usa existir. O workflow `image.yml` deixou
   de ser necessario.

   Risco aceito: o `snapshot.ubuntu.com` falha de forma intermitente (500/503 e lentidao
   observados na primeira construcao). A imagem tenta de novo com espera crescente e
   timeout, e **nao** cai para o arquivo vivo -- reprovar e melhor que trocar a toolchain em
   silencio. O cache da imagem no Actions limita a exposicao: o snapshot so e consultado
   quando `ci/image` muda ou o cache expira (7 dias sem uso; o noturno o mantem quente).
4. **Teste deterministico ou nao e teste.** `TZ=UTC`, `LC_ALL=C`, sementes fixas e impressas,
   nenhum relogio de parede, nenhuma dependencia de ordem. Teste intermitente e defeito com
   prioridade de bug, nunca "rodar de novo".
5. **O caminho de falha e testado como o caminho feliz.** Todo modo de falha de 03 tem teste
   que o injeta (RNF-61); a tabela de 03 aponta o teste.
6. **Portao que nao reprova nao e portao.** Todo check tem codigo de saida que reprova:
   sanitizers com `-fno-sanitize-recover=all`, Valgrind com `--error-exitcode`, cobertura com
   piso, fuzz com corpus de regressao.

## 2. Piramide de verificacao, orientada a falha

| Camada | O que prova | Ferramenta | Onde roda |
|---|---|---|---|
| Estatica | estilo, defeitos detectaveis sem executar | clang-format, clang-tidy, cppcheck, regra de dependencia entre camadas, base de compilacao coerente, actionlint, shellcheck | todo PR |
| Unidade | logica de cada componente, sobre portas falsas | harness atual + CTest | todo PR, todas as variantes |
| Propriedade / fuzz | parsers e formatos contra entrada arbitraria; ida e volta; equivalencia com referencia | libFuzzer + corpus versionado | regressao em todo PR; campanha noturna |
| Contrato | o que o projeto leu da especificacao bate com implementacoes reais | Mosquitto (MQTT), DDS entre processos | todo PR |
| Injecao de falha | cada linha de 03 | portas com falha programada + ambiente real degradado | todo PR (rapidos); noturno (lentos) |
| Crash enumerado | durabilidade em **cada** ponto de escrita | contador de operacoes de I/O + `SIGKILL` no ponto i | todo PR |
| Carga / soak | RNF de desempenho e recursos | gerador de barramento + limites de cgroup | noturno; bancada no alvo |
| Dinamica de memoria | UB, vazamento, uso indevido da stdlib | ASan+UBSan, UBSan estrito, Valgrind, libstdc++ debug | todo PR |

### 2.1 Injecao de falha deterministica

| Falha | Mecanismo deterministico | Mecanismo realista (complementar) |
|---|---|---|
| Disco: `ENOSPC`, `EIO`, `fsync` lento | porta de sistema de arquivos com falha na operacao N | `tmpfs` com `size=` pequeno no container |
| Corte de energia | **crash enumerado**: roda a carga uma vez contando as operacoes de I/O (N); para cada i em 1..N, processo filho morre na operacao i; pai reabre e confere invariantes | `SIGKILL` em instantes variados (teste atual) |
| Rede: recusa, rota morta, latencia, perda, reset | porta de transporte falsa com roteiro | Toxiproxy entre coletor e Mosquitto |
| Relogio: nao sincronizado, salto | porta de relogio falso | -- |
| Barramento: silencio, rajada, bus-off | fonte falsa com roteiro | `vcan` + `cangen`/DauerSim, quando o runner permitir o modulo |
| Componente travado/morto | adaptador `bus/inproc` com par que para de responder | `SIGSTOP`/`SIGKILL` em processo real |
| Memoria | todo buffer com teto testado no limite | cgroup `MemoryMax` no soak |

O crash enumerado e o salto de qualidade em relacao a V1.0: hoje o `crash_safety_tests` mata
em 4 pontos escolhidos; o enumerado mata em **todos**, e um ponto novo de escrita entra no
teste sozinho.

## 3. CI local

```text
ci/
  image/Dockerfile        # a mesma imagem da CI, fixada
  image/static-tools.txt  # clang-format, clang-tidy e ninja por versao + hash
  jobs/                   # um script por job, sem logica de CI dentro
    static.sh  workflow.sh  coverage.sh  mqtt.sh  flaky.sh
  lib.sh                  # comum aos jobs: preset -> configure, build, ctest + JUnit
  jobserver.sh            # orcamento de CPU/RAM e o jobserver que o aplica
  tidy_cache.py           # cache de veredito do clang-tidy, por conteudo
  run-local.sh            # ponto de entrada unico (host e Actions)
tools/hooks/
  pre-commit              # formata/confere so o que mudou (< 5 s)
  pre-push                # ci/run-local.sh quick
tools/install-hooks.sh    # liga os hooks (opcional, por desenvolvedor)
```

Uso:

```bash
ci/run-local.sh quick          # static + gcc debug -- antes de cada push
ci/run-local.sh pr             # exatamente o conjunto do PR
ci/run-local.sh nightly        # pr + caca a teste intermitente, sem cache
ci/run-local.sh asan valgrind  # jobs avulsos
```

Mantem o que o `ci-local.sh` antigo ja acertava: arvore copiada para dentro do container (o
`build/` do host nao e tocado), broker em rede docker propria, validacao de nomes de job antes
de construir a imagem.

### 3.1 Paralelismo e orcamento de recursos

Os jobs pedidos rodam **ao mesmo tempo**, e todos dividem um orcamento unico de CPU e RAM
([`ci/jobserver.sh`](../../ci/jobserver.sh)):

| Recurso | Regra | Por que |
|---|---|---|
| CPU | `max(ceil(0,8 N), N - ocupado_por_outros)`, reavaliada a cada 2 s | regra do dono: no minimo 80 % dos CPUs logicos, mais tudo o que estiver livre |
| RAM | `(disponivel + usado_pela_CI - reserva) / 512 MiB` slots; reserva = `max(2 GiB, 10 % da RAM)` | sem swap, faltar memoria e OOM; o maior processo medido (clang-tidy) chega a 350 MB |
| Efetivo | `min(CPU, RAM)`, nunca abaixo de 1 | memoria vence CPU: build lento e melhor que OOM |

"Ocupado por outros" e a CPU ocupada no host menos a dos containers da CI, que rodam todos no
slice `dauerci.slice` justamente para isso poder ser medido. O orcamento e aplicado por um
**jobserver** (protocolo do GNU make, sobre um fifo montado em todo container): cada token e um
processo pesado. O ninja 1.13 da imagem pega tokens sozinho; o ctest os pega por
`ci_ctest` em `ci/lib.sh`; o escalonador pega um para iniciar cada job (o slot implicito do
ninja daquele job). Um `-j` explicito faria o ninja ignorar o jobserver -- por isso nenhum
build da CI recebe `-j`.

Falha como caso padrao, tambem aqui:

| Falha | Tratamento |
|---|---|
| Job descontrolado em memoria | teto `--memory` por container: o job morre sozinho, o host nao |
| Host sem memoria mesmo assim | `--oom-score-adj 500`: o kernel mata a CI antes do editor; o fim da execucao avisa quantos OOM houve (`memory.events` do slice) |
| Token perdido (processo morto com SIGKILL segurando token) | com nenhum job rodando e fifo vazio, o pool e recriado do zero |
| Execucao interrompida (Ctrl-C) | containers do run removidos pelo nome; broker e rede tambem |
| Duas execucoes ao mesmo tempo | `flock`: a segunda espera; duas somariam dois orcamentos |
| Variacao de carga do host durante a execucao | o orcamento cresce e recua a cada amostra, nunca abaixo do piso de 80 % |

Ordem de inicio: o job que mais demorou na ultima execucao comeca primeiro
(`build/ci-state/durations-cache<0|1>`, separado por cache ligado ou nao); a espera de
admissao longa (2 s) so vale atras de job que levou 20 s ou mais. Com tudo concorrente, o
tempo total e o do job mais longo.

Sobrescritas: `CI_CPUS` (slots fixos), `CI_MEM_MB`, `CI_SLOT_MB`, `CI_SAMPLE_SECONDS`.

### 3.2 Caches locais

| Cache | Chave | Onde |
|---|---|---|
| ccache (compilacao) | preprocessado + flags + conteudo do compilador | `build/ci-cache/ccache`, teto 5 GB |
| veredito do clang-tidy | comando, versao, arquivo, todo header do projeto, `.clang-tidy`, entrada do `compile_commands.json` | `build/ci-cache/tidy`, apagado apos 30 dias sem uso |

So sucesso do clang-tidy entra no cache: arquivo que reprova e analisado de novo a cada
execucao, entao o cache nunca transforma reprovacao em aprovacao. Erro do proprio cache cai
para a analise sem cache.

Os caches ficam **desligados** no GitHub Actions e no grupo `nightly` (`CI_CACHE=0`): o
veredito que vale para o merge e o de um build do zero. Na maquina de quem desenvolve ficam
ligados (`CI_CACHE=1`), porque ali o que importa e a volta rapida.

`act` (rodar o YAML do Actions localmente) **nao** e adotado: reimplementa o runner com
diferencas, e o principio 2 ja da a equivalencia sem ele.

## 4. GitHub Actions

### 4.1 Workflows

| Workflow | Gatilho | Conteudo | Tempo alvo |
|---|---|---|---|
| `ci.yml` | `pull_request`, `push` em `main`, `merge_group` | pipeline do PR (4.2) | <= 15 min |
| `nightly.yml` | agenda diaria + manual | campanha de fuzz, soak, falhas lentas, `--repeat until-fail` para cacar intermitencia | <= 2 h |
| `security.yml` | PR + semanal | CodeQL (C++), revisao de dependencias quando houver | <= 20 min |

### 4.2 Pipeline do PR (`ci.yml`)

```mermaid
flowchart LR
    I["image<br/>ci/image por arquitetura<br/>(amd64, arm64), com cache"] --> S & B
    S["static<br/>format, tidy, cppcheck,<br/>camadas, actionlint, shellcheck"] --> OK
    B["build-test<br/>gcc debug | clang debug | gcc release<br/>| aarch64 (runner arm64)"] --> D & F & C & X
    D["dinamica<br/>asan+ubsan | ubsan estrito<br/>| valgrind | hardened"]
    F["fuzz-regression<br/>corpus em cada variante<br/>de build-test"]
    C["contrato<br/>Mosquitto | (M5) DDS"]
    X["falha + crash enumerado"]
    D & F & C & X --> V["coverage<br/>piso + catraca"]
    V --> OK(["ci-ok<br/>unico check obrigatorio"])
```

`image` vem antes de tudo e tem timeout proprio (45 min). Com o cache do Actions ele dura
segundos; quando `ci/image` muda, a construcao depende de `snapshot.ubuntu.com`, que na
primeira execucao levou 16 minutos para entregar os pacotes ao runner. Dentro do `static`,
essa espera consumia o timeout de 20 minutos dele e uma lentidao do servidor aparecia como
falha do codigo.

`static` e `build-test` rodam em paralelo, ambos depois da `image`. Em serie, como no PR
#6, o `static` (169 s, 128 deles de clang-tidy) segurava a matriz inteira: ela so comecava
aos 212 s de um PR de 299 s. Rodar a matriz num PR que o `static` reprova custa runner, nao
dinheiro: o repositorio e publico, e os runners padrao do Actions nao cobram minutos.

`ci-ok` depende de todos e falha se qualquer um falhar ou for pulado. Ter **um** check
obrigatorio, e nao a lista de jobs, evita que um job renomeado deixe de ser exigido sem
ninguem perceber.

O `fuzz-regression` nao e job proprio: cada alvo de `fuzz/` vira teste do CTest (rotulo
`fuzz`), que roda o corpus versionado inteiro pelo executor de `fuzz/support/`, em toda
variante de `build-test` -- gcc, clang, arm64, ASan+UBSan, libstdc++ debug e Valgrind. O
desenho anterior previa tambem uma campanha curta de semente fixa no PR. Medido em
2026-12-11 (libFuzzer do clang 23, ASan+UBSan, `-seed=1 -runs=5000`, tres execucoes por
alvo), a semente fixa nao reproduz a campanha: o libFuzzer recarrega o corpus por tempo e
alimenta a mutacao com operandos de comparacao, que incluem enderecos, e o ASLR os muda a
cada execucao. Com `-reload=0 -use_cmp=0`, `config` e `journal_record` passaram a
reproduzir, mas `mqtt_codec` ainda deu dois resultados em oito execucoes, por uma fonte nao
isolada; desligar o ASLR (`setarch -R`) e barrado pelo seccomp do Docker e ainda dependeria
do ambiente de cada maquina. Um portao que as vezes reprova o mesmo codigo viola a regra de
determinismo, entao a exploracao fica so no `nightly.yml` (a campanha ainda nao esta la), e
todo achado dela entra no corpus minimizado, onde vira regressao deterministica. Para
explorar localmente, o preset `fuzz` compila os alvos com libFuzzer, ASan e UBSan.

### 4.3 Endurecimento dos workflows

| Regra | Motivo |
|---|---|
| Actions fixadas por **SHA completo**, versao em comentario; Dependabot para `github-actions` | tag pode ser movida; SHA nao |
| `permissions: {}` no topo, permissao minima por job | token com escopo de escrita e o principal vetor de abuso |
| `timeout-minutes` em todo job | job travado nao pode segurar a fila por 6 h |
| `concurrency` com `cancel-in-progress` (ja existe) | feedback do ultimo commit |
| Jobs dentro da imagem de `ci/image` (base por digest, apt por snapshot) | mesma toolchain do `run-local.sh` |
| Wheels/pacotes com versao **e hash** | E-05 |
| `persist-credentials: false` no checkout | o token nao fica no `.git/config` do runner |
| Nenhum segredo em job de PR; runner self-hosted **nunca** em PR de fork | repositorio publico |
| Artefatos em falha: logs, `LastTest.log`, entradas de crash do fuzz, relatorio de cobertura | diagnostico sem reproduzir |
| Saida JUnit do CTest anotada no PR | falha legivel sem abrir log |
| Analise SARIF (clang-tidy, cppcheck, CodeQL) enviada ao code scanning | achados no PR, na linha |

### 4.4 Arquitetura do alvo

O alvo e aarch64 (Cortex-A53). O PR compila e roda os testes num runner arm64 hospedado
(`ubuntu-24.04-arm`) para pegar diferencas de arquitetura (alinhamento, `char` sem sinal,
ordem de bytes em codigo de protocolo). Desempenho **nao** se mede ali: RNF-10..14 sao medidos
na bancada com o Pi Zero 2 W real (M2), opcionalmente como runner self-hosted restrito a
`nightly` em `main`.

Entre os dois fica o Renode ([ADR-0007](adr/0007-renode-emulacao-de-sistema.md), proposto):
o sistema inteiro emulado, com 512 MB, boot sem relogio e falha injetada em tempo virtual
deterministico, no `nightly`. Depende de um spike e de um rootfs aarch64 (M2).

### 4.5 Pendencias a verificar no M0

- se o runner hospedado carrega o modulo `vcan` (senao, testes de SocketCAN reais ficam no
  noturno da bancada);
- estado atual da protecao de `main` (nao verificado no diagnostico);
- custo de minutos do `nightly` no plano da conta.

## 5. Portoes e limiares

| Portao | Limiar inicial | Evolucao |
|---|---|---|
| Avisos de compilacao / clang-tidy | zero | -- |
| cppcheck | zero, com supressoes justificadas em arquivo | -- |
| Sanitizers / Valgrind / libstdc++ debug | zero | -- |
| Cobertura de linhas e ramos (llvm-cov) | o valor medido no M0 | **catraca**: nunca diminui |
| Corpus de fuzz | 100 % das entradas passam | todo crash minimizado vira entrada do corpus |
| Regra de camadas | `domain`/`app` sem include de adaptador | -- |
| Base de compilacao | no `compile_commands.json`, cada fonte uma vez (o clang-tidy analisa uma vez por entrada) e um so `-std=` (o padrao do compilador muda entre host e CI) | -- |
| Tempo do PR | <= 15 min | job que passar disso vai para o noturno |

## 6. Rastreabilidade

Cada teste carrega no nome ou no rotulo CTest o identificador que verifica (`RF-11`, `F-22`).
Um script do job `static` confere que todo RF, RNF e F marcado como "tratado" tem ao menos um
teste com o seu identificador. Requisito sem teste reprova o portao.
