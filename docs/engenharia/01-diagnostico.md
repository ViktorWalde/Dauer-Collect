# 01 -- Diagnostico do Estado Atual

Fotografia do projeto em 2026-12-10, sobre o commit `8dc172e` (V1.0/MVP). Base para os
requisitos ([02](02-requisitos.md)), o modelo de falhas ([03](03-modelo-de-falhas.md)) e a
arquitetura alvo ([04](04-arquitetura.md)).

## Metodo

| Fonte | O que foi feito |
|---|---|
| Documentacao | leitura integral de README, OVERVIEW, ARCHITECTURE, MAPA, HARDWARE_RESEARCH e DauerSim |
| Codigo | leitura de `src/`, `include/`, `apps/`, `tests/support/`, CMake, presets, CI e scripts |
| Execucao | presets `debug` e `debug-asan` (7/7 verdes); portoes `check-format` + `tidy` (verdes, clang-tidy 23) |
| Execucao contra broker real | duas execucoes seguidas do binario sobre o mesmo journal, Mosquitto 2 em container |
| Fuzzing exploratorio | sete alvos com propriedades; trabalho **congelado** em `git stash` (ver "Trabalho congelado") |
| Ambiente | toolchain do host, extensoes do VS Code, configuracao do git e do clangd |

Classificacao de severidade, do ponto de vista do campo:

- **Critico** -- perde dado aceito, ou perde dado sem contar, em operacao normal ou provavel;
- **Alto** -- perde dado ou derruba o coletor em falha plausivel;
- **Medio** -- degrada operacao, diagnostico ou seguranca;
- **Baixo** -- higiene.

Cada achado tem um identificador `D-nn` (codigo) ou `E-nn` (ambiente/processo), referenciado
pelos requisitos e pelo modelo de falhas.

## O que esta bom e deve ser preservado

Nao e pouco, e a arquitetura alvo parte daqui:

- **portas e adaptadores** reais: o nucleo nao conhece Linux, disco nem rede; o teste do
  cenario "broker fora do ar" roda sem socket;
- **disciplina de durabilidade** no journal: append-only, CRC por linha, corte do rabo,
  compactacao com `fsync` + `rename` + `fsync` do diretorio, `fsync` do diretorio na abertura;
- **`ack` so apos PUBACK** e PUBACK conferido pelo identificador;
- **build rigoroso**: `-Werror` amplo, clang-tidy com `WarningsAsErrors`, sanitizers com
  `-fno-sanitize-recover=all`, versoes de ferramenta fixadas na CI, `ci-local.sh` em container;
- **documentacao que explica o porque**, com invariantes nomeados -- o que tornou este
  diagnostico possivel.

## Achados de codigo e arquitetura

### D-01 [Critico] A sequencia reinicia em 1 depois de a fila esvaziar -- confirmado

`restore_sequences` (`apps/dauercollect.cpp`) so observa as leituras **pendentes** recuperadas
do journal. Quando tudo foi publicado e confirmado, o replay termina com a fila vazia, a
compactacao grava um arquivo vazio, e o numerador recomeca do zero.

Evidencia (execucao real, broker Mosquitto, mesmo journal, duas execucoes de 15 ciclos):

```text
sequencias recebidas: 1 2 3 4 5 6 7 8 9 10 11 12 1 2 3 4 5 6 7 8 9 10 11 12
```

Impacto: o contrato diz que o consumidor resolve duplicata por `sequence`. Um consumidor
correto descarta **toda** a segunda execucao como repeticao. E o invariante 5 ("sequencia
nunca retrocede, nem apos reinicio") violado no caminho mais comum de operacao -- reinicio
com a fila em dia --, e nao num caso raro. O documento afirma o invariante; nenhum teste o
exercita com fila vazia.

Causa raiz: a marca d'agua da sequencia nao e estado duravel; ela e derivada de dado que a
propria compactacao apaga.

### D-02 [Critico] A vazao de publicacao e menor que a taxa de entrada, mesmo com rede boa

Analise, a medir no alvo. So os cinco PGN suportados, de um unico ECU, produzem:

| PGN | Periodo | SPN | Leituras/s |
|---|---|---|---|
| EEC1 | 50 ms | 2 | 40 |
| ET1 | 1 s | 2 | 2 |
| EFL/P1 | 500 ms | 2 | 4 |
| LFE | 100 ms | 1 | 10 |
| DD | 1 s | 1 | 1 |
| **total** | | | **57** |

A publicacao e *stop-and-wait*: um PUBLISH por vez, esperando o PUBACK antes do proximo, com
um `fsync` no `push` e outro no `ack`. A vazao maxima e `1 / (RTT + 2 * fsync)`. Para
acompanhar 57 leituras/s, o RTT teria de ficar abaixo de **~17 ms** com `fsync` gratuito --
inviavel em Wi-Fi rural ou rede celular (50 a 500 ms). Consequencia: o backlog cresce **com a
rede funcionando**, e a fila sem teto (D-04) transforma isso em disco cheio.

### D-03 [Critico] Aquisicao e publicacao no mesmo fio: rede lenta derruba quadros CAN sem contar

O laco principal faz `collect` e depois `flush` na mesma thread. Enquanto `publish` espera
rede -- ate `operation_timeout` (5 s) por leitura, ou `connect_timeout` (5 s) por tentativa de
conexao --, ninguem le o socket CAN.

- O buffer de recepcao do socket e o padrao do kernel (`net.core.rmem_default` = 212 992
  bytes nesta maquina), que comporta da ordem de centenas de quadros. Um barramento J1939 a
  250 kbit/s com carga tipica entrega centenas a milhares de quadros por segundo: o buffer
  transborda em fracao de segundo.
- Com o broker **inalcancavel** (rota morta, Wi-Fi associado sem internet), cada ciclo tenta
  conectar de novo e espera 5 s, **sem backoff**. O coletor passa a coletar no maximo
  `--max-readings` por janela de 5 s.
- `SO_RXQ_OVFL` nao e usado, entao o descarte do kernel e **invisivel**: nao ha contador, log
  nem metrica.

Isso nao viola o invariante 1 (o quadro perdido nunca foi "aceito"), e por isso mesmo e
grave: e perda silenciosa, antes da fronteira de durabilidade, no cenario que o projeto
existe para atravessar. A demonstracao `vcan-demo.sh offline` nao mostra o problema porque
derruba o broker com `docker stop` (conexao recusada, instantanea), e nao com rota morta.

### D-04 [Critico] Fila sem teto e backlog inteiro em RAM: um dia offline derruba o alvo

A limitacao de teto ja e conhecida (ARCHITECTURE.md). O diagnostico acrescenta o agravante de
memoria: o replay carrega **todo** o pendente em `std::deque<Reading>`. No alvo (Raspberry Pi
Zero 2 W, 512 MB):

| Grandeza | Estimativa para 24 h offline a 57 leituras/s |
|---|---|
| leituras | ~4,9 milhoes |
| journal (~145 B por leitura) | ~710 MB |
| RAM no replay (~130 B por `Reading`, identidade com 16+ caracteres vai para o heap) | ~640 MB |

O coletor morre por falta de memoria **na abertura**, o systemd reinicia, a abertura morre de
novo: laco de reinicio que nunca volta a coletar, com o dado integro no disco. O mesmo vale
para `write` falhando com disco cheio (D-12).

### D-05 [Alto] A compactacao custa O(backlog) a cada 1024 confirmacoes

`compact()` reescreve **todo** o pendente a cada `compaction_threshold` (1024) `ack`. Drenar
um backlog de N leituras custa O(N^2 / 1024) bytes escritos. Com o backlog do D-04, cada
compactacao reescreve centenas de megabytes -- justamente no momento em que a rede voltou e o
coletor deveria escoar rapido -- e acelera o desgaste do microSD.

### D-06 [Alto] Comportamento indefinido ao ler instante fora de 1677..2262 -- encontrado por fuzz

`Timestamp` e `system_clock::time_point`, que na libstdc++ conta nanossegundos em 64 bits
(1677-09-21 a 2262-04-11). `parse_iso8601_utc` aceita qualquer ano de 4 digitos e converte
milissegundos em nanossegundos sem conferir: estouro de inteiro com sinal. O UBSan confirma:

```text
chrono.h:231: runtime error: signed integer overflow: -62167219200000 * 1000000
```

Na pratica, `0000-01-01T00:00:00.000Z` era lido como `1753-08-29T22:43:41.128Z`. E alcancavel a
partir do disco (registro com CRC valido e ano fora do intervalo).

**Corrigido no M1:** o parser recusa o que o relogio nao representa. O teste
"timestamp nunca volta como outro instante (D-06)", em `tests/domain_tests.cpp`, reprovava
antes da correcao.

### D-07 [Alto] O codificador MQTT trunca campos de tamanho em silencio -- encontrado por fuzz

- `append_string` faz `static_cast<uint16_t>(size)`: um topico de 65 536 bytes e declarado com
  tamanho 0, e o broker le o topico como o resto do pacote.
- `encode_remaining_length` acima de 268 435 455 produz um varint de quatro bytes com o bit de
  continuacao ligado no ultimo -- ilegivel.

`Equipment` nao limita o tamanho da identidade, entao `--fleet` gigante chega ao codificador.
**Codificador corrigido no M1:** ele recusa com `std::length_error`, e `publish` traduz a
recusa em falha de entrega, com a leitura retida na fila. O teste "codec recusa tamanho que
o protocolo nao declara (D-07)", em `tests/uplink_tests.cpp`, reprovava antes da correcao.

**Continua aberto:** o limite na fronteira do dominio (RF-13). Ate la, uma identidade longa
demais faz toda publicacao falhar com erro explicito e a fila crescer, em vez de mandar
pacote corrompido ao broker.

### D-08 [Alto] Instante de aquisicao vem de um relogio que o alvo nao tem

O Raspberry Pi Zero 2 W nao tem RTC. Ate o NTP sincronizar (o que exige a rede que pode nao
existir em campo), `system_clock::now()` devolve o instante salvo no ultimo desligamento ou a
data de build da imagem. O coletor grava e publica essas leituras como se o instante fosse
confiavel; um salto posterior de relogio (sincronizacao) tambem nao e registrado. Nao ha
nenhum indicador de qualidade de relogio no dado.

### D-09 [Alto] Nada impede dois processos de escreverem o mesmo journal

Nao ha `flock`/`F_OFD_SETLK` no arquivo. Uma segunda instancia (servico + execucao manual, ou
duas unidades com o mesmo `--journal`) intercala linhas e os `ack` passam a confirmar a
leitura errada -- perda silenciosa por desenho.

### D-10 [Medio] Credenciais na linha de comando e uplink sem TLS

`--password` fica visivel em `/proc/<pid>/cmdline`, em `ps` e no arquivo da unidade systemd.
O uplink e TCP em claro. Para a V1.0 e uma escolha declarada; para campo, nao.

### D-11 [Medio] Processo travado nao e detectado

A unidade usa `Type=exec`, sem `WatchdogSec` nem `sd_notify`. Um processo vivo mas parado
(bloqueio inesperado, laco sem progresso) nao e reiniciado. Nao ha metricas: profundidade da
fila, idade do item mais antigo, quadros descartados e estado do uplink so existem como linha
de log por transicao.

### D-12 [Medio] Falha de disco encerra o processo

`push` lanca em `write`/`fsync` com erro (`ENOSPC`, `EIO`, sistema de arquivos remontado
somente leitura); a excecao sobe ate `main` e o processo termina. Nao existe modo degradado
("disco indisponivel: coletar em memoria limitada, contar o descartado, avisar"). Combinado
com `Restart=always`, vira laco de reinicio.

### D-13 [Medio] Uma leitura impublicavel bloqueia a fila para sempre

`flush` para na primeira falha, de proposito (ordem). Se a falha for **permanente** para
aquela leitura (pacote recusado pelo codificador, topico rejeitado pelo broker), a fila nunca
mais anda: nao ha distincao entre falha transitoria (rede) e permanente (mensagem venenosa),
nem quarentena.

### D-14 [Medio] Configuracao aceita valores que so falham depois

`--journal ""`, `--broker-port 0`, identidade enorme ou com caractere invalido passam pelo
`parse_config` e so falham em `run`. O erro chega, mas tarde e com outra mensagem.

### D-15 [Baixo] Encerramento pode demorar o ciclo inteiro

`sleep_for` e retomado depois de `EINTR`; um `SIGTERM` durante a pausa ou durante um
`publish` bloqueado espera ate `cycle_interval` + 5 s + 5 s. Cabe no `TimeoutStopSec=30s`,
mas o desenho nao garante um teto.

### D-16 [Baixo] Uma identidade por processo

Varios ECU ou varios equipamentos exigem varios processos, cada um com journal e conexao MQTT
proprios. Ja registrado como fora do escopo da V1.0.

## Achados de ambiente, ferramentas e processo

### E-01 [Alto] O clangd do VS Code nao encontra a biblioteca padrao nesta maquina

O `.clangd` **versionado** fixa `--gcc-install-dir=/usr/lib/gcc/x86_64-linux-gnu/15`. Nesta
maquina (CachyOS) o GCC e o 16, em `/usr/lib/gcc/x86_64-pc-linux-gnu/16`. O caminho nao
existe: o editor perde a stdlib e passa a acusar erro em todo arquivo. Caminho de maquina em
arquivo versionado quebra qualquer outro ambiente. A correcao portavel e `--query-driver`
(ver [06](06-ambiente.md)).

### E-02 [Medio] Dois motores de IntelliSense ativos

`ms-vscode.cpptools` e `llvm-vs-code-extensions.vscode-clangd` estao instalados juntos.
Sem desligar o IntelliSense do cpptools no workspace, os dois indexam, divergem nos avisos e
disputam o mesmo arquivo.

### E-03 [Medio] Git converte fim de linha e o repositorio nao tem `.gitattributes`

`core.autocrlf=input` (global). Ao congelar o trabalho de fuzz, o git avisou que converteria
CRLF em LF nas sementes que testam justamente CRLF. Sem `.gitattributes`, fixture binaria ou
com CRLF proposital e alterada no commit, e o teste passa a testar outra coisa.

### E-04 [Medio] Divergencia de toolchain entre host, ci-local e CI

| Onde | GCC | Clang | CMake |
|---|---|---|---|
| host (CachyOS) | 16.2 | 23.1 | 4.5 |
| CI (ubuntu-24.04) | 14 | 18 | a do runner (3.31+) |
| `ci-local.sh` (ubuntu:24.04) | 14 | 18 | **3.28 do apt** |

`ci-local.sh` existe para eliminar divergencia, mas usa CMake diferente da CI. Os portoes
estaticos estao bem fixados; compiladores e CMake nao.

### E-05 [Alto] A CI e rigorosa no build, mas nao no caminho de falha nem na cadeia de suprimento

O que falta, em ordem de valor:

- nada exercita **falha**: disco cheio, `EIO`, rede lenta/perdida, relogio errado, sobrecarga
  de barramento. O unico teste de falha e `SIGKILL` do processo;
- nada mede **pressao**: vazao, memoria e latencia sob carga real de barramento;
- sem Valgrind, sem cobertura com piso, sem regressao de fuzz, sem analise de seguranca
  (CodeQL);
- sem teste na arquitetura do alvo (aarch64);
- actions referenciadas por tag (`@v4`), nao por SHA; sem `timeout-minutes` por job; wheels do
  PyPI sem hash; sem Dependabot para actions;
- protecao da `main` (checks obrigatorios) nao verificada neste diagnostico;
- `ci-local.sh` e `ci.yml` descrevem os jobs em dois lugares diferentes -- a divergencia e
  questao de tempo.

### E-06 [Medio] Harness de teste proprio sem filtro, paralelismo nem relatorio de maquina

O harness cabe em uma tela e roda todos os casos, o que e bom. Mas nao filtra caso, nao emite
JUnit/XML para a CI anotar falha, e cada suite e um binario monolitico. Nao e urgente; pesa
quando houver testes de falha e de carga, que sao longos.

### E-07 [Baixo] DDS ainda nao esta no ambiente

Nenhuma implementacao DDS instalada (Cyclone, Fast DDS, OpenDDS). Existe um `idlc` em
`~/.local/bin` de origem nao identificada -- conferir antes de usar, porque o compilador de
IDL precisa ser o da implementacao escolhida, na mesma versao.

### E-08 [Medio] Editor e portao discordam sobre o clang-tidy (achado durante o M0)

Medido com `clangd --check` em 5 arquivos, com a mesma base de compilacao:

| clangd | configuracao de usuario | diagnosticos por arquivo |
|---|---|---|
| 23 (sistema) | ativa | 6 a 13 |
| 23 (sistema) | ausente | 0 a 8 |
| 21.1.6 (fixado) | ausente | 0 em todos -- igual ao portao `tidy` |

Duas causas independentes: (1) `~/.config/clangd/config.yaml` liga `concurrency-*` e
`cppcoreguidelines-*` sem as remocoes do projeto, e a configuracao de usuario prevalece
sobre o `.clangd`; (2) o clangd 23 traz checks que o clang-tidy 21.1.6 da CI nao conhece.
O editor acusava o que a CI aprova -- e o tipo de divergencia que ensina a ignorar o editor.

Correcao: `tools/setup-editor.sh` instala o clangd 21.1.6 por hash em
`build/editor-tools`, e o VS Code aponta para ele (`clangd.path`). A causa (1) e de
configuracao pessoal, fora do repositorio: decisao do dono.

### E-09 [Medio] Configuracao de usuario do VS Code reescreve arquivos e roda testes (achado no M0)

As configuracoes globais do VS Code valem em todo workspace, e o `.vscode/settings.json` deste
so sobrescrevia parte delas. Medido em 2026-12-11:

| Origem (configuracao de usuario) | Efeito neste repositorio |
|---|---|
| `formatOnSave` com markdownlint, JSON, YAML, ruff e Dockerfile, mais `autoSave` ao perder foco | salvar reescrevia tabelas de 21 documentos, os presets de uma linha, o alinhamento manual de `ci/checks/layers.py` -- diff que ninguem pediu |
| TestMate ligado com padrao `build*/**/*tests*`; CTest desligado no painel de testes | a descoberta executa cada binario com `--help`; o harness ignora argumentos e roda a suite inteira, inclusive o teste de queda, em cada `build/` |
| SonarLint sem base de compilacao | 456 regras C++ alem do `.clang-tidy` e aviso a cada arquivo aberto |
| markdownlint e hadolint com regras padrao | ~1600 avisos nos docs (linha de 80 colunas, estilo de tabela) e 3 no Dockerfile, que nenhum portao confere |

Fora da configuracao de usuario: o `lcov.info` vem do container com caminhos em `/tmp/work`,
e o Coverage Gutters nunca casava arquivo algum; o `launch.json` depurava o binario que
estivesse no disco, mesmo desatualizado.

Correcao: o `.vscode/settings.json` de referencia ([06](06-ambiente.md), secao 3.2) sobrescreve
cada uma dessas, e todo `launch` passa a compilar antes. Os avisos de markdown que eram
defeito de fato (URL solta, bloco de codigo sem linguagem, linha longa) foram corrigidos nos
documentos.

## Trabalho congelado

Em `git stash` (`stash@{0}`, "congelado 2026-12-10"), a ser reavaliado depois desta etapa e da
CI: sete alvos de fuzz com propriedades e corpus semente, presets de verificacao (UBSan
estrito, hardening, Valgrind, cobertura, libFuzzer) e as correcoes de D-06 e D-07. Nada disso
deve entrar antes de a CI descrita em [05](05-verificacao-e-ci.md) existir; entrara por PR,
passando por ela.

No M1 entraram primeiro as correcoes de D-06 e D-07, cada uma com o teste que reprovava sem
ela. Os alvos de fuzz, o corpus e os presets que faltam (UBSan estrito, libFuzzer) seguem no
stash ate o PR seguinte; hardening, Valgrind e cobertura ja vieram no M0.

## Leitura do conjunto

Os criticos tem uma causa comum: **a V1.0 foi desenhada e testada pelo caminho feliz com
falhas pontuais, e nao por falha continua e pressao como estado normal.** O journal e
cuidadoso com a queda de energia isolada, mas a fila nao tem teto, o backlog mora em RAM, a
compactacao e quadratica, a vazao depende do RTT, a aquisicao para quando a rede para e a
sequencia depende do que a compactacao apaga. Cada peca esta correta sozinha; o sistema nao
sobrevive a uma semana ruim de campo. A arquitetura alvo ([04](04-arquitetura.md)) parte
dessa leitura.
