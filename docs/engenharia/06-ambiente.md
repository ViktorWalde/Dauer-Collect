# 06 -- Ambiente de Desenvolvimento

Configuracao do ambiente para desenvolver o DauerCollect com o mesmo rigor da CI. Corrige os
achados E-01 a E-04 e E-07 a E-09 do [diagnostico](01-diagnostico.md).

Por decisao do dono, `.vscode/`, `.claude/`, `CLAUDE.md` e `AGENTS.md` continuam **fora do
git** (ja estao no `.gitignore`). Este documento e a referencia versionada do que esses
arquivos locais devem conter; os arquivos em si vivem so na maquina.

## 1. Dois ambientes, um contrato

| Ambiente | Para que | Toolchain |
|---|---|---|
| **Host** (CachyOS) | ciclo rapido: editar, compilar, depurar | GCC 16, clang 23, CMake 4.5 -- mais novos que a CI |
| **Imagem da CI** (`ci/image/`) | conferir antes do push; reproduzir falha da CI | a mesma da CI: base por digest, apt por snapshot, ferramentas por hash |

O host ser mais novo e uma vantagem: compilador novo acusa coisa que o velho nao acusa. A
regra e que **o veredito e o da imagem** (`ci/run-local.sh pr`), e o host serve para iterar.

## 2. Correcoes no repositorio (versionadas, M0)

| Achado | Correcao |
|---|---|
| E-01 `.clangd` com caminho de maquina | remover `--gcc-install-dir` do `.clangd`; o clangd passa a perguntar ao proprio compilador do `compile_commands.json` quais sao seus includes, via `--query-driver` (secao 3) |
| E-03 fim de linha | criar `.gitattributes`: `* text=auto eol=lf`; `fuzz/corpus/** binary`; fixtures de teste `binary` |
| E-04 CMake diferente | CMake fixado na imagem da CI e no `cmakeMinimumRequired` dos presets coerente com ela |

## 3. VS Code (local, fora do git)

### 3.1 Extensoes

Ja instaladas e uteis aqui: `vscode-clangd`, `cmake-tools`, `lldb-dap` / `vscode-lldb`,
`vscode-github-actions`, `shellcheck`, `hadolint`, `coverage-gutters`, `errorlens`,
`editorconfig`, `markdownlint`, `sarif-viewer`, `hexeditor` (para journal/segmentos e corpus).

Recomendacao: um **Perfil** do VS Code "DauerCollect C++" so com essas. As demais instaladas
(Go, Rust, ROS, Qt, Angular, ESLint, Prettier, Pylance...) nao servem a este repositorio e
somam indexadores, avisos e memoria.

Conflito a resolver (E-02): manter o `cpptools` so se for usar o depurador `cppdbg`, e
**desligar o IntelliSense dele**. Um so motor de analise: o clangd, que e o que espelha o
`.clang-tidy` do portao.

### 3.2 `.vscode/settings.json` (conteudo de referencia)

As configuracoes de **usuario** do VS Code valem em todo workspace. As que conflitam com o
projeto precisam ser sobrescritas aqui, uma a uma (E-09): formatar ao salvar so o C++, testes
pelo CTest e nao pelo TestMate, SonarLint fora do C++, markdownlint e hadolint no estilo do
projeto.

```jsonc
{
  // Um unico motor de analise C++: o clangd, que espelha o .clang-tidy do portao.
  "C_Cpp.intelliSenseEngine": "disabled",
  // clangd fixado na versao do clang-tidy da CI: rode tools/setup-editor.sh uma vez (E-08).
  "clangd.path": "${workspaceFolder}/build/editor-tools/bin/clangd",
  "clangd.arguments": [
    "--compile-commands-dir=${workspaceFolder}/build/debug",
    // Corrige E-01 sem caminho fixo: o clangd pergunta ao g++/clang++ reais onde esta a stdlib.
    "--query-driver=/usr/bin/g++*,/usr/bin/c++,/usr/bin/clang++*",
    "--background-index",
    "--clang-tidy",
    "--header-insertion=never",
    "--completion-style=detailed",
    "--pch-storage=memory"
  ],
  "clangd.detectExtensionConflicts": true,

  // CMake Tools so por presets: a fonte da verdade continua sendo CMakePresets.json.
  "cmake.useCMakePresets": "always",
  "cmake.configureOnOpen": true,
  "cmake.copyCompileCommands": "",

  // Testes pelo CTest (labels, presets). O TestMate executa cada binario de build*/ com
  // --help para descobrir o framework; o harness ignora argumentos e rodaria a suite inteira.
  "cmake.ctest.testExplorerIntegrationEnabled": true,
  "testMate.cpp.test.executables": "",
  // Sem argumentos extras de ctest: o preset de teste ja traz outputOnFailure.
  "cmake.ctestArgs": [],

  // Formatar ao salvar so o C++, com o clang-format do clangd fixado. Os formatadores de
  // markdown, JSON, YAML, Python e Dockerfile reescreveriam arquivos escritos a mao.
  "editor.formatOnSave": false,
  "[cpp]": {
    "editor.defaultFormatter": "llvm-vs-code-extensions.vscode-clangd",
    "editor.formatOnSave": true
  },
  "editor.rulers": [100],
  "files.eol": "\n",
  "files.insertFinalNewline": true,
  "files.trimTrailingWhitespace": true,
  "[markdown]": { "files.trimTrailingWhitespace": false },

  // Build e artefatos fora da busca e do watcher.
  "files.watcherExclude": { "**/build/**": true },
  "search.exclude": { "**/build/**": true, "fuzz/corpus/**": true },

  // Linters do editor com as regras do projeto.
  "shellcheck.customArgs": ["--external-sources"],
  "sonarlint.analysisExcludesStandalone": "**/*.{c,cc,cpp,cxx,h,hh,hpp,hxx}",
  "markdownlint.config": {
    "MD013": { "line_length": 100, "tables": false, "code_blocks": false },
    "MD060": false
  },
  // DL3008: a trava e o snapshot do apt. DL4006: o pipe termina em `sha256sum -c`.
  "hadolint.cliOptions": ["--no-color", "--ignore", "DL3008", "--ignore", "DL4006"],

  // Cobertura de `ci/run-local.sh coverage`. O lcov.info traz caminhos do container
  // (/tmp/work, ver ci/lib.sh); o segundo item e a raiz deste clone, em caminho absoluto
  // (a extensao nao expande ${workspaceFolder} aqui).
  "coverage-gutters.coverageBaseDir": "build/ci-out/coverage",
  "coverage-gutters.coverageFileNames": ["lcov.info"],
  "coverage-gutters.remotePathResolve": ["/tmp/work/", "<raiz do clone>/"]
}
```

Uma vez por clone, alem de `tools/setup-editor.sh`: **CMake: Select Configure Preset** ->
`debug` (no painel do CMake, Project Status -> Configure; a barra de status nao mostra mais o
preset). Sem preset escolhido, o CMake Tools nao configura nem lista os testes do CTest. A
escolha fica no estado global do VS Code, por caminho da pasta, fora do repositorio.

### 3.3 `.vscode/tasks.json` (resumo)

Tarefas finas sobre o que ja existe -- nenhuma logica nova dentro do editor:

| Tarefa | Comando |
|---|---|
| Build + testes (padrao, `Ctrl+Shift+B`) | `cmake --workflow --preset debug` |
| So build (`preLaunchTask` do depurador) | `cmake --preset debug && cmake --build --preset debug` |
| Sanitizers | `cmake --workflow --preset debug-asan` |
| Portoes estaticos | `cmake --build --preset debug-gates` |
| CI local rapida | `ci/run-local.sh quick` |
| CI local do PR | `ci/run-local.sh pr` |
| Bancada vcan | `scripts/vcan-demo.sh run` |

Com `problemMatcher` `$gcc` para que erro de compilacao e de clang-tidy vire marcacao no
editor.

### 3.4 `.vscode/launch.json` (resumo)

Depurador `lldb-dap` (ou CodeLLDB), sempre sobre o build `debug`. Toda configuracao tem
`"preLaunchTask": "build (debug)"`: sem isso, o depurador abre o binario que estiver no disco,
mesmo desatualizado em relacao ao fonte.

| Configuracao | Alvo | Observacao |
|---|---|---|
| Coletor simulado | `dauercollect_app --max-cycles 50 --no-sync --debug` | journal em diretorio temporario |
| Coletor SocketCAN | `dauercollect_app --source socketcan --can-interface vcan0` | exige `vcan-demo.sh setup` |
| Suite de teste | `dauercollect_${input}_tests` | `input` escolhe a suite |
| Teste de queda | `dauercollect_crash_safety_tests` | o processo faz `fork`: configurar o depurador para seguir o filho quando for o filho que interessa |
| Alvo de fuzz (M1) | `dauercollect_<alvo>_fuzz <arquivo>` | reproduz uma entrada do corpus |

Na fase multiprocesso (M5), um `compound` sobe `dc-acquire`, `dc-store` e `dc-uplink` juntos.

## 4. Ferramentas no host

| Ferramenta | Estado | Acao |
|---|---|---|
| GCC 16, clang 23, CMake 4.5, Ninja | ok | -- |
| clang-tidy / clang-format | 23 no host, 21 fixado na CI | o veredito e o da imagem; local serve para iterar |
| valgrind, cppcheck, IWYU, llvm-cov, gcovr, AFL++, libFuzzer | instalados | usados pelos jobs de `ci/jobs/` |
| docker | ok | imagem da CI, Mosquitto, Toxiproxy |
| can-utils, mosquitto-clients | conferir `cangen`/`candump` | bancada |
| **DDS** (E-07) | ausente | **nao instalar pelo pacote do distro**: a versao precisa ser a mesma da imagem da CI e do alvo. Construir da fonte fixada por script em `tools/deps/` (M5), com o `idlc` da mesma versao. O `idlc` atual em `~/.local/bin` tem origem desconhecida e nao deve ser usado |
| toolchain aarch64 | ausente | `aarch64-linux-gnu-gcc` + `qemu-user` para reproduzir localmente o job arm64 |

## 5. Ferramentas de IA (local, fora do git)

Mesma regra do VS Code: arquivos locais, desenho registrado aqui. Criados **depois** do M0,
porque devem apontar para a CI e os documentos que ainda nao existem.

| Arquivo | Conteudo |
|---|---|
| `CLAUDE.md` | regras do projeto: invariantes, principios P1..P10, nenhum C++ sem CI verde, convencoes, onde ficam requisitos e ADRs |
| `.claude/agents/` | revisor de falhas (confere cada mudanca contra 03), auditor de durabilidade (log, cursor, crash enumerado), auditor de protocolo (MQTT, J1939, DDS QoS), engenheiro de testes (injecao de falha, fuzz, rastreabilidade) |
| `.claude/skills/` | `verificar` (roda `ci/run-local.sh`), `adr` (novo ADR no formato), `falha` (acrescenta modo de falha com teste), `fuzz` (novo alvo + corpus) |
