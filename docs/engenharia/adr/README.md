# Registros de Decisao de Arquitetura (ADR)

Um arquivo por decisao estrutural: contexto, decisao, alternativas descartadas, consequencias
e como a decisao e verificada. ADR aceito nao e editado para mudar de ideia: uma decisao nova
o **substitui**, e o antigo ganha "Substituido por ADR-nnnn".

Estados: `Proposto` (aguardando o dono), `Aceito`, `Substituido`, `Rejeitado`.

| ADR | Decisao | Estado |
|---|---|---|
| [0001](0001-dds-barramento-interno.md) | DDS como barramento interno de eventos, restrito ao host | Aceito (direcao); implementacao condicionada ao spike |
| [0002](0002-plano-de-dados-e-de-controle.md) | Dado de longo prazo no log segmentado; DDS so para controle e transferencia curta | Proposto |
| [0003](0003-ponto-de-aceite-commit-em-grupo.md) | Ponto de aceite no commit em grupo, com janela de perda declarada | Proposto |
| [0004](0004-sequencia-duravel.md) | Sequencia atribuida no aceite, marca d'agua duravel | Proposto |
| [0005](0005-teto-do-log.md) | Politica do teto do log | Proposto -- **decisao do dono pendente** |
| [0006](0006-modelo-de-tempo.md) | Monotonico + parede + qualidade do relogio em cada observacao | Proposto |
| [0007](0007-renode-emulacao-de-sistema.md) | Renode como emulacao do sistema inteiro em aarch64, no noturno | Proposto -- spike pendente |
