# ADR-0007 -- Renode para emulacao do sistema inteiro

Estado: **Proposto**. Pedido do dono em 2026-12-10; implementacao condicionada ao spike abaixo.

## Contexto

Hoje a CI cobre aarch64 de duas formas, ambas no nivel de processo:

- runner arm64 hospedado (`ubuntu-24.04-arm`): mesma arquitetura, mas maquina com GBs de RAM,
  disco rapido e relogio confiavel;
- QEMU em modo usuario (`qemu-aarch64` via binfmt) na maquina de quem desenvolve.

Nenhuma das duas reproduz o que o modelo de falhas ([03](../03-modelo-de-falhas.md)) trata
como caso padrao: 512 MB de RAM, boot sem relogio de parede (D-08), rede que some, CAN
saturado, disco lento. O Renode emula a maquina inteira (CPU, memoria, perifericos e tempo
virtual) e e deterministico: a mesma execucao com a mesma semente da o mesmo resultado, o
que torna falha de cenario reproduzivel em vez de "instavel".

Fatos verificados em 2026-12-10:

| Item | Fato |
|---|---|
| Versao atual | v1.17.1 (2026-11-23), com pacotes Linux x86_64 e arm64 portateis |
| Imagem docker oficial | `antmicro/renode`, ultima tag versionada 1.16.1, so amd64 |
| Raspberry Pi Zero 2 W (BCM2710A1) | **sem modelo** na v1.17.1 |
| Cortex-A53 generico | `platforms/cpus/cortex-a53-gicv3*.repl`, `platforms/boards/cortex_a53_virtio.repl` |
| Placas A53 com Linux | ZynqMP (zcu102/104/106), NXP i.MX 8M Plus |

## Decisao

O Renode entra como **terceira camada** de verificacao em aarch64. Ele nao substitui o runner
arm64 nem a bancada com o Pi real:

| Camada | Pega | Nao pega |
|---|---|---|
| Runner arm64 (PR) | diferenca de arquitetura: alinhamento, `char` sem sinal, ordem de bytes | recurso escasso, tempo, perifericos |
| Renode (noturno) | sistema com 512 MB, boot sem relogio, falha injetada em tempo virtual deterministico | desempenho real, driver do BCM2710 |
| Bancada com Pi Zero 2 W (M2) | desempenho, microSD real, Wi-Fi real (RNF-10..14, RNF-90) | reproducao deterministica |

Uso previsto:

- placa `cortex_a53_virtio` com 512 MB, Linux aarch64 minimo (Buildroot) e o coletor;
- cenarios em Robot Framework (`renode-test`): boot com relogio errado, broker que cai e
  volta, disco cheio, rajada de CAN;
- job `renode` so no `nightly`: boot de Linux emulado leva minutos, nao cabe no PR;
- Renode fixado por versao e sha256 do pacote portatil, dentro de uma imagem propria da CI.

## Alternativas descartadas

| Alternativa | Motivo |
|---|---|
| QEMU de sistema (`qemu-system-aarch64`) | emula a maquina, mas sem tempo virtual deterministico nem injecao de falha por script |
| So a bancada com o Pi real | nao e reproduzivel nem roda a cada noite sem hardware dedicado |
| Imagem `antmicro/renode:1.16.1` | atrasada em relacao a v1.17.1 e sem arm64 |

## Spike (antes de Aceito)

1. Bootar Linux aarch64 na `cortex_a53_virtio` com 512 MB, dentro da imagem da CI.
2. Rodar os testes do coletor la dentro e medir o tempo de parede de um ciclo.
3. Verificar se o Renode tem modelo de controlador CAN conectavel a um hub, com driver
   SocketCAN no Linux emulado; se nao tiver, CAN entra por `vcan` dentro do convidado.
4. Medir a memoria do processo Renode no host: entra no orcamento de RAM de
   `ci/run-local.sh`.

## Consequencias

- Precisa de um pipeline de kernel + rootfs aarch64 (Buildroot) fixado e reproduzivel: e o
  maior custo, e por isso o job fica para o M2, junto com a bancada.
- Diferenca declarada: o SoC emulado nao e o BCM2710. Tudo que depende do SoC (Wi-Fi, SD,
  GPIO) continua sendo verificado so na bancada.
