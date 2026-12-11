# Engenharia -- continuacao do DauerCollect apos a V1.0

Etapa de engenharia que precede qualquer codigo novo. Parte de um diagnostico do que existe e
chega a requisitos, modelo de falhas, arquitetura alvo, verificacao/CI, ambiente e estrutura
do repositorio.

Premissa que atravessa todos os documentos: **falha continua e pressao sao o estado normal de
operacao.** O caminho feliz e um caso particular.

## Ordem de leitura

| # | Documento | Pergunta que responde |
|---|---|---|
| 01 | [Diagnostico](01-diagnostico.md) | O que existe, o que esta bom e o que falha -- com evidencia |
| 02 | [Requisitos](02-requisitos.md) | O que o sistema precisa fazer (RF) e com que qualidade mensuravel (RNF) |
| 03 | [Modelo de falhas](03-modelo-de-falhas.md) | Cada modo de falha: deteccao, resposta, requisito e teste |
| 04 | [Arquitetura alvo](04-arquitetura.md) | Como o sistema se organiza para cumprir 02 sob 03; DDS como barramento interno |
| -- | [ADRs](adr/README.md) | As decisoes estruturais, com alternativas e consequencias |
| 05 | [Verificacao e CI](05-verificacao-e-ci.md) | Como se prova cada requisito; CI local e GitHub Actions |
| 06 | [Ambiente](06-ambiente.md) | VS Code, toolchain, ferramentas -- local e reproduzivel |
| 07 | [Estrutura de pastas](07-estrutura-de-pastas.md) | Onde cada coisa mora, e a regra de dependencia entre pastas |
| 08 | [Responsabilidades](08-responsabilidades.md) | Como o codigo se divide por responsabilidade, e qual mecanismo garante cada regra |

## Estado

**Proposta para revisao do dono.** Nenhum codigo foi escrito a partir destes documentos.

Ordem de execucao depois da aprovacao ([04](04-arquitetura.md), secao 10): **M0** (CI local +
GitHub Actions + ambiente, sem C++) -> M1 (trabalho congelado e criticos da V1.0) -> M2
(medir) -> M3 (log segmentado) -> M4 (barramento em processo) -> M5 (DDS, multiprocesso) ->
M6 (tempo, TLS, metricas).

## Decisoes pendentes do dono

| Decisao | Onde |
|---|---|
| Aprovar requisitos e valores [provisorio] como ponto de partida | [02](02-requisitos.md) |
| Politica do teto do log | [ADR-0005](adr/0005-teto-do-log.md) |
| Confirmar Cyclone DDS como candidato principal do spike | [ADR-0001](adr/0001-dds-barramento-interno.md) |
| Licenca do projeto (afeta a dependencia DDS) | [ADR-0001](adr/0001-dds-barramento-interno.md) |
| Corrigir D-01 ja na V1.0 (M1), antes da arquitetura nova | [01](01-diagnostico.md), [ADR-0004](adr/0004-sequencia-duravel.md) |
| Adotar o metodo de responsabilidades e o ritmo de adocao | [08](08-responsabilidades.md), secao 7 |
