# Estudo Dirigido do DauerCollect

Percurso linear pelo projeto inteiro, funcao por funcao, com a **linha de raciocinio** de
cada decisao e o ponto da documentacao oficial onde ela se apoia.

Este documento e diferente dos outros tres. [OVERVIEW.md](OVERVIEW.md) apresenta o projeto,
[ARCHITECTURE.md](ARCHITECTURE.md) descreve camadas e contratos, [MAPA.md](MAPA.md) e o
indice de consulta rapida. Aqui a pergunta e sempre a mesma: **por que este codigo e assim,
e o que aconteceria se fosse do jeito obvio?** A resposta quase sempre esta em um modo de
falha concreto, e e ele que vale aprender -- o codigo e so a consequencia.

## Como usar este documento

Le-se de cima para baixo, com o repositorio aberto ao lado. Cada secao nomeia os arquivos
que discute; abra-os antes de ler a explicacao, tente responder "por que assim?" sozinho, e
so entao continue. Onde ha um contrato externo em jogo (MQTT, J1939, POSIX, C++), o link
para a fonte normativa esta no texto e repetido no [apendice](#apendice-fontes-normativas).

Ao longo do texto, tres marcadores:

- **Raciocinio** -- a cadeia de decisao que levou aquele codigo a existir.
- **O caminho obvio** -- a alternativa que quase todo mundo escreve primeiro, e o que ela
  quebra.
- **Verifique voce mesmo** -- um experimento curto que torna o argumento tangivel.

Pre-requisitos: C++ moderno o suficiente para ler `std::optional`, `std::span` e
`std::chrono`; nocao de descritores de arquivo e sockets POSIX. Nao e preciso conhecer CAN,
J1939 nem MQTT -- as tres partes sao construidas do zero aqui.

---

## Parte 0 -- O problema, antes do codigo

Uma colheitadeira roda oito horas por dia num talhao onde o sinal de celular oscila entre
ruim e inexistente. Ela produz telemetria continuamente pelo barramento CAN. Alguem, em
algum lugar com internet, quer esses dados.

Enumere o que da errado, porque e a lista que explica cada linha do projeto:

1. a rede cai no meio da coleta, e volta horas depois;
2. o broker esta no ar mas nao responde -- sobrecarregado, nao caido;
3. o operador desliga a maquina no meio de uma gravacao em disco;
4. o cartao SD devolve um setor pela metade depois da queda de energia;
5. o processo e morto pelo sistema, sem chance de fechar arquivo;
6. o mesmo dado chega duas vezes ao consumidor.

**Raciocinio.** Perda e duplicata nao sao simetricas. Duplicata tem conserto barato: numere
cada leitura e o consumidor descarta a repetida. Perda nao tem conserto nenhum -- o dado
nao existe mais em lugar algum. Toda vez que o projeto precisa escolher entre arriscar
perda e arriscar duplicata, ele escolhe duplicata. Isso e a **entrega ao-menos-uma-vez**, e
e a decisao da qual todas as outras derivam:

- se nao se pode perder, o dado tem de estar em disco **antes** de qualquer tentativa de
  rede (itens 1, 2, 5);
- se pode haver duplicata, cada leitura precisa de um numero que nunca se repete e nunca
  anda para tras (item 6);
- se o disco pode devolver lixo, cada registro precisa carregar como se conferir (item 4);
- se o processo pode morrer a qualquer instante, o formato em disco precisa distinguir
  "escrita completa" de "escrita interrompida" (itens 3, 5).

Guarde essa lista. Cada uma das quatro consequencias vira um mecanismo concreto nas partes
seguintes.

---

## Parte 1 -- Dominio: tornar estados invalidos irrepresentaveis

Arquivos: `include/dauercollect/domain/`, `src/domain/`.

O dominio nao inclui um unico header de Linux, socket, arquivo ou JSON. Nao e purismo: e o
que permite testar toda a regra sem infraestrutura, e o que impede que uma mudanca de
broker mexa em `Reading`.

### 1.1 `Spn` -- por que um `uint32_t` nao bastava

```cpp
class Spn final {
public:
  explicit constexpr Spn(Value value) noexcept : value_{value} {}
  [[nodiscard]] constexpr auto value() const noexcept -> Value { return value_; }
```

Um SPN (*Suspect Parameter Number*) e o numero que a J1939 da a cada parametro: 190 e
rotacao do motor, 110 e temperatura do arrefecimento.

**O caminho obvio.** `using Spn = std::uint32_t;`. Custo zero, uma linha.

**O que ele quebra.** Ao lado do SPN anda o `raw_value`, tambem inteiro, e a `sequence`,
tambem inteiro. Com um alias, `Reading{equipment, 12000, 190, ...}` compila com o SPN e o
valor trocados, e o erro so aparece quando alguem estranhar um grafico. Com um tipo
proprio, `explicit`, a troca e erro de compilacao.

**Raciocinio.** `constexpr` e `explicit` juntos dao o que se quer sem o que nao se quer: o
tipo forte existe para o compilador e desaparece na geracao de codigo -- `Spn` ocupa os
mesmos quatro bytes e as chamadas somem no `-O0`. Tipo forte so e viavel como disciplina
quando e gratuito em execucao; caso contrario alguem "otimiza" ele para fora.

O `static_assert(Spn{190U}.value() == 190U)` em `src/domain/spn.cpp` existe para o arquivo
`.cpp` nao ficar vazio e, de quebra, provar em tempo de compilacao que o tipo e utilizavel
em contexto constante.

### 1.2 `Equipment` -- validar na fronteira, uma vez

```cpp
Equipment::Equipment(std::string fleet, std::string id) { ... }
```

A identidade vira duas coisas: segmento de topico MQTT (`dauer/{fleet}/{equipment}`) e
valor dentro de um registro JSON no disco.

**Raciocinio.** Tres caracteres causam tres problemas diferentes, em tres camadas
diferentes:

| Caractere | Onde quebra | Como |
|---|---|---|
| `/` | topico MQTT | inventa um nivel de hierarquia; `a/b` como frota vira dois segmentos |
| `+` e `#` | topico MQTT | sao curingas de assinatura ([spec 4.7.1](http://docs.oasis-open.org/mqtt/mqtt/v3.1.1/os/mqtt-v3.1.1-os.html)); publicar com eles e comportamento indefinido no broker |
| `"`, `\`, controle | JSON do journal | exigiriam escape em toda camada que tocasse o nome |

Ha duas formas de resolver: escapar em cada camada, ou proibir na entrada. Escapar significa
lembrar de escapar -- em cada gravacao, para sempre, inclusive no codigo que ainda nao foi
escrito. Proibir na entrada e uma verificacao, num lugar, executada uma vez por objeto.

**Por que lista branca e nao lista negra.** Proibir `/`, `+` e `#` resolveria os tres casos
da tabela e deixaria passar espaco, aspas, byte nulo e UTF-8 arbitrario. Com lista branca
(`[A-Za-z0-9._-]`), um caractere novo so entra por decisao explicita de quem editar
`is_allowed`.

**Por que lanca em vez de devolver `optional`.** Identidade invalida no dominio e erro de
programacao ou de configuracao, detectado uma vez na inicializacao -- nao e dado esperado.
Repare no contraste deliberado com `parse_journal_record` (Parte 3), que devolve
`std::nullopt` para a *mesma* falha: la, a origem e um arquivo que pode estar corrompido, e
corrupcao em disco e dado esperado. **A mesma condicao muda de categoria conforme a
origem** -- e essa distincao, e nao a condicao em si, que decide entre excecao e valor.

**Verifique voce mesmo:**

```bash
./build/debug/dauercollect_app --fleet 'a/b' --max-cycles 1
# <3>falha fatal: equipment fleet must be a non-empty [A-Za-z0-9._-] identifier
```

O `operator<` existe por um motivo unico: permitir `Equipment` como chave de
`std::map` no `SequenceGenerator`, sem obrigar cada chamador a inventar sua propria chave de
string -- que seria mais uma representacao para manter em sincronia.

### 1.3 `Reading` -- imutavel, e por que a igualdade compara tudo

Cinco campos, nenhum setter: equipamento, SPN, valor bruto, instante, sequencia.

**Duas regras de dominio que parecem detalhes e nao sao:**

**O valor permanece bruto.** SPN 190 com `raw_value` 12000 sao 1500 rpm, porque a J1939
define 0,125 rpm/bit para esse parametro. O coletor **nao** faz essa conta. Escalar aqui
seria irreversivel: se a escala usada estiver errada -- e tabelas de SPN tem erratas -- o
dado original nao existe mais para corrigir. Guardar o bruto mantem a correcao possivel
para sempre, ao custo de o consumidor precisar da tabela.

**O timestamp e da aquisicao, nunca da publicacao.** Depois de uma hora de fila offline, o
instante em que a maquina mediu e o instante em que a rede voltou nao tem nada a ver um com
o outro. Carimbar na publicacao produziria uma serie temporal em que mil leituras de uma
hora aparecem todas no mesmo segundo.

**Por que `operator==` compara os cinco campos.** A fila usa essa igualdade para casar o
`ack` com a leitura publicada:

```cpp
if (pending_.empty() || !(pending_.front() == reading)) { return; }
```

**Raciocinio.** Comparar so `(equipamento, sequencia)` seria suficiente *se* a sequencia
fosse unica -- que e justamente a invariante que a comparacao deveria ajudar a proteger. Se
um bug fizer duas leituras diferentes receberem a mesma sequencia, a comparacao completa faz
o `ack` **falhar** (a leitura fica pendente e e reapresentada); a comparacao parcial faria o
`ack` descartar a leitura errada em silencio. Entre falhar ruidosamente e acertar por
acaso, o projeto escolhe falhar.

### 1.4 `Timestamp` -- a ida e volta que a fila exige

`src/domain/timestamp.cpp`. Duas funcoes, e um contrato de formato exato.

```cpp
auto format_iso8601_utc(Timestamp timestamp) -> std::string {
  const auto truncated = std::chrono::floor<std::chrono::milliseconds>(timestamp);
  return std::format("{:%FT%TZ}", truncated);
}
```

**Por que `floor` e nao `round` nem cast.** Truncar para baixo garante que o instante
formatado jamais seja **posterior** ao instante da aquisicao. Um timestamp no futuro e pior
do que um impreciso: quebra ordenacao e janelas no consumidor. E a escolha importa
especialmente antes da epoch, onde a divisao inteira de um cast arredondaria na direcao
errada -- para o futuro.

**Por que o tipo carrega a precisao.** Formatar um `sys_time<milliseconds>` com `%T` produz
exatamente tres digitos de fracao, com zero a esquerda, sem montar string na mao. E
`sys_time` e sempre UTC por definicao ([cppreference: sys_time](https://en.cppreference.com/w/cpp/chrono/system_clock)),
entao o fuso da maquina nao participa -- um coletor em campo pode estar com fuso errado ou
sem fuso configurado.

```cpp
auto parse_iso8601_utc(std::string_view text) -> std::optional<Timestamp> {
  if (text.size() != iso8601_length || !text.ends_with('Z')) { return std::nullopt; }
  ...
  input >> std::chrono::parse("%FT%TZ", parsed);
  if (input.fail()) { return std::nullopt; }
```

**Raciocinio da checagem de tamanho antes do parse.** [`std::chrono::parse`](https://en.cppreference.com/w/cpp/chrono/parse)
aceita um prefixo valido e ignora o resto. Sozinho, ele leria `2026-07-07T12:34:56.789+03:00`
como se fosse UTC, e leria `2026-07-07T12:34:56.789Zlixo` sem reclamar. Descartar por
tamanho e sufixo **antes** transforma "registro corrompido" em `nullopt`, em vez de em
"leitura silenciosamente errada" -- que e a categoria de erro que este projeto trata como
inaceitavel.

O formato e o de [RFC 3339](https://www.rfc-editor.org/rfc/rfc3339) (o perfil de ISO 8601
usado na internet), restrito a exatamente um caso: `YYYY-MM-DDThh:mm:ss.mmmZ`. Restringir
existe porque o unico produtor desse texto e este projeto -- aceitar variacoes so aumentaria
a superficie de erro sem servir a ninguem.

**Verifique voce mesmo:** procure em `tests/domain_tests.cpp` os casos de ida e volta. Note
que todos usam instantes fixos, nunca `now()` -- ver Parte 9.

### 1.5 `SequenceGenerator` -- tres operacoes, e o `observe` que salva o reinicio

```cpp
auto SequenceGenerator::next(const Equipment& equipment) -> Reading::Sequence {
  return ++last_by_equipment_[equipment];
}
```

**Raciocinio da linha unica.** `operator[]` insere zero quando o equipamento aparece pela
primeira vez, entao o **pre**-incremento entrega 1 no primeiro uso. Nao ha caso especial de
"primeira vez", e o zero fica reservado para "nenhuma sequencia ainda" -- o que deixa
`last_issued()` distinguir "nunca emitiu" sem valor sentinela ambiguo.

```cpp
auto SequenceGenerator::observe(const Equipment& equipment, Reading::Sequence sequence) -> void {
  auto& last = last_by_equipment_[equipment];
  last = std::max(last, sequence);
}
```

**Por que maximo e nao atribuicao.** O replay da fila e, em principio, reordenavel. Uma
sequencia antiga chegando depois de uma recente nao pode fazer o contador andar para tras --
seria a unica forma de emitir um numero repetido.

**Por que contadores separados por equipamento.** Um contador global faria uma maquina
silenciosa criar buracos na numeracao de outra. O consumidor, que usa a sequencia para
detectar perda, veria falhas que nao existem.

**Este e o mecanismo mais facil de perder de vista no projeto inteiro.** Ele so funciona se
alguem, na inicializacao, alimentar `observe()` com o que a fila recuperou do disco. Esse
alguem e `restore_sequences` em `apps/dauercollect.cpp` (Parte 8). Sem essa chamada, um
processo reiniciado emite sequencia 1 de novo para leituras **novas**, e o consumidor as
descarta como duplicatas de algo que ja tinha recebido -- perda de dado causada exatamente
pelo mecanismo que existe para evitar perda.

**Verifique voce mesmo:**

```bash
# primeira rodada, sem broker: acumula em disco
./build/debug/dauercollect_app --journal /tmp/seq.journal --max-cycles 6 --broker-port 9999
grep -o '"sequence":[0-9]*' /tmp/seq.journal | tail -1
# segunda rodada, mesmo journal: a numeracao continua, nao recomeca
./build/debug/dauercollect_app --journal /tmp/seq.journal --max-cycles 6 --broker-port 9999
grep -o '"sequence":[0-9]*' /tmp/seq.journal | tail -1
```

---

## Parte 2 -- Plataforma: as primitivas, e por que cada uma foi escrita a mao

Arquivos: `include/dauercollect/platform/`, `src/platform/`.

### 2.1 `crc32` -- integridade, nao seguranca

```cpp
consteval auto build_table() -> std::array<std::uint32_t, table_size> { ... }
constexpr auto crc_table = build_table();
```

**Raciocinio do `consteval`.** A alternativa e colar 256 constantes hexadecimais no arquivo,
como se ve em metade dos projetos que usam CRC. Ninguem revisa 256 constantes; se uma
estiver errada, o CRC funciona (e deterministico) mas deixa de ser CRC-32. Gerando a tabela,
o **polinomio** fica visivel e conferivel: `0xEDB88320`, a forma refletida de
`0x04C11DB7`. E `consteval` garante que nao ha custo em execucao -- a tabela existe no
binario, nao e calculada no boot.

O algoritmo e o CRC-32 de [IEEE 802.3](https://reveng.sourceforge.io/crc-catalogue/all.htm)
(entrada e saida refletidas, init e xorout `0xFFFFFFFF`), o mesmo de `gzip` e `zlib`. Usar o
padrao permite conferir a implementacao contra qualquer outra ferramenta.

**Para que serve aqui, e para que nao serve.** Serve para separar "linha que o processo
escreveu" de "linha que o disco devolveu diferente". Nao e hash criptografico e nao resiste
a adulteracao deliberada -- quem edita o arquivo pode recalcular o CRC. O caso real em campo
e cartao SD ou eMMC devolvendo setor parcialmente gravado apos queda de energia, e para isso
um CRC de 32 bits e adequado e barato.

**O comentario `NOLINTNEXTLINE` merece atencao.** Ha dois no arquivo, ambos para
`cppcoreguidelines-pro-bounds-constant-array-index`, e ambos justificados no proprio
comentario: na tabela, o indice e limitado pelo laco dentro de uma funcao `consteval` (acesso
fora seria erro de compilacao); no laco de `crc32`, o indice e `std::uint8_t` e a tabela tem
256 entradas, entao **o tipo ja garante o limite** e `at()` cobraria uma verificacao por
byte processado para reprovar uma condicao impossivel. Um `NOLINT` sem essa explicacao seria
apenas o aviso desligado.

### 2.2 `number_scanning` -- as tres recusas que `from_chars` nao faz

```cpp
auto scan_unsigned(std::string_view text, int base) noexcept -> std::optional<ScannedNumber>;
```

`std::from_chars` ja e a ferramenta certa (nao aloca, nao depende de locale, nao lanca). O
que este arquivo acrescenta sao tres recusas:

| Recusa | Por que |
|---|---|
| sem `+` nem `-` | sinal em campo declarado como sem sinal e dado adulterado, nao numero |
| sem zero a esquerda | `007` e `7` seriam o mesmo numero com duas grafias; no journal, isso faria a comparacao byte a byte perder o significado |
| sem estouro silencioso | valor acima de 64 bits e recusado (`errc::result_out_of_range`), nunca truncado |

**Raciocinio do zero a esquerda.** Parece pedantismo ate se lembrar de que o journal e
comparado byte a byte pelo CRC. Se o mesmo registro pudesse ser escrito de duas formas, um
registro reserializado deixaria de casar com o original, e a fila teria dois "mesmos" dados
com CRCs diferentes.

```cpp
template <typename Integer>
[[nodiscard]] auto parse_exact(std::string_view text, Integer& target) noexcept -> bool;
```

**O limite por tipo nao e detalhe.** Uma porta lida como `uint64_t` e depois truncada para
16 bits transformaria `--broker-port 70000` na porta **4464**, sem aviso -- o coletor tentaria
conectar num lugar que ninguem pediu. `parse_exact` compara contra
`numeric_limits<Integer>::max()` **antes** de converter.

**Verifique voce mesmo:**

```bash
./build/debug/dauercollect_app --broker-port 70000    # porta invalida: '70000'
```

`parse_fixed_hex` e separado de propósito, porque as regras sao **opostas**: num campo de
largura fixa, `0000abcd` e a grafia correta, enquanto num numero decimal `007` e sinal de
adulteracao. Um unico leitor com as duas regras teria de escolher uma e errar a outra em
silencio.

Repare tambem por que a tabela de digitos hexadecimais e escrita a mao em vez de usar
`std::isxdigit`: as funcoes de `<cctype>` dependem da locale ativa e recebem `int`, o que as
torna uma fonte classica de comportamento indefinido quando alimentadas com `char` de valor
negativo.

### 2.3 `logging` -- por que stderr com um prefixo estranho

```cpp
std::clog << ('<' + std::to_string(static_cast<int>(level)) + '>' + std::string{message} + '\n');
```

**Duas decisoes numa linha.**

**stderr, nao arquivo.** Sob systemd, stderr ja vai para o journal, com rotacao, carimbo de
tempo e limite de tamanho resolvidos. Um arquivo proprio recriaria tudo isso pior -- e num
equipamento com cartao SD, log sem rotacao e o proximo problema depois do journal sem teto.

**O prefixo `<N>`.** E a convencao que o `journald` usa para extrair a prioridade de uma
linha de texto, documentada em [sd-daemon(3)](https://www.freedesktop.org/software/systemd/man/sd-daemon.html).
Com ela, `journalctl -u dauercollect -p warning` funciona sem nenhuma biblioteca de log.
Fora do systemd, o prefixo e apenas dois caracteres a mais.

Os numeros (3=err, 4=warning, 6=info, 7=debug) sao os niveis de syslog.

**Uma insercao unica no stream, e nao um encadeamento de `<<`.** Com varias threads, o
encadeamento intercala pedacos de linhas diferentes e o log fica ilegivel justamente quando
ha mais coisa acontecendo. O projeto e monothread hoje; a linha custa o mesmo e nao vira
divida.

**Verifique voce mesmo:**

```bash
./build/debug/dauercollect_app --max-cycles 2 2>&1 | cat -A | head -2   # veja o <6>
```

### 2.4 `signal_handling` -- a excecao legitima a "sem variavel global"

```cpp
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
volatile std::sig_atomic_t shutdown_flag = 0;

extern "C" void handle_shutdown_signal(int) { shutdown_flag = 1; }
```

**Raciocinio.** [signal-safety(7)](https://man7.org/linux/man-pages/man7/signal-safety.7.html)
lista o que pode ser chamado de dentro de um tratador de sinal, e a lista e curta: nada que
aloque, nada que use stream, nada que pegue lock. Um tratador que escrevesse no log poderia
interromper um `malloc` no meio de uma operacao e travar o processo -- e travaria
justamente durante o desligamento, quando ninguem esta olhando.

Por isso o tratador **so marca uma flag**, e quem desliga de fato e o laco principal, que
consulta `shutdown_requested()` entre ciclos e termina com a fila num estado consistente.

**Por que este tipo exatamente.** `volatile std::sig_atomic_t` e o unico tipo que a
linguagem **garante** ser seguro escrever de dentro de um tratador e ler fora dele.
`std::atomic<bool>` funcionaria na pratica em Linux, mas so este tem a garantia formal.

**Por que estatico de namespace, e nao estatico local atras de um acessor** -- que e o padrao
que o proprio projeto usa em `logging.cpp`. O estatico local exigiria uma chamada de funcao
dentro do tratador, e nem a inicializacao de estatico local (que usa lock) nem a chamada sao
operacoes seguras nesse contexto. E a excecao legitima a regra, e o `NOLINT` diz isso.

```cpp
action.sa_flags = 0;   // sem SA_RESTART, de proposito
```

**Sem `SA_RESTART`.** Com ele, uma chamada bloqueada (`poll`, `read`) seria reiniciada
automaticamente apos o sinal, e o laco so perceberia o pedido de parada no fim do proximo
timeout -- ate cinco segundos depois. Sem ele, a chamada retorna `EINTR` e o laco reage
agora. E por isso que voce ve `if (errno == EINTR) continue;` espalhado pelo codigo de I/O:
e o preco desta escolha, pago explicitamente em cada ponto.

`SIGPIPE` e ignorado: o uplink ja usa `MSG_NOSIGNAL`, mas um `write` em socket fechado por
qualquer outro caminho mataria o processo em vez de virar erro tratavel.

### 2.5 `posix_error` -- um `#if` que existe por causa de um aviso

```cpp
[[nodiscard]] constexpr auto is_would_block(int error) noexcept -> bool {
#if EAGAIN == EWOULDBLOCK
  return error == EAGAIN;
#else
  return error == EAGAIN || error == EWOULDBLOCK;
#endif
}
```

POSIX permite que `EAGAIN` e `EWOULDBLOCK` sejam o mesmo valor, e em Linux sao. Escrever a
comparacao dupla e correto em todo lugar, mas em Linux vira uma comparacao redundante que
`-Wlogical-op` reprova -- e o projeto compila com aviso como erro.

**Vale ler isto como um exemplo do custo do rigor.** `-Werror` com um conjunto amplo de
avisos ocasionalmente exige codigo assim: mais longo que o ingenuo, para satisfazer uma
ferramenta. O projeto aceita esse custo e o documenta no lugar onde ele aparece, em vez de
desligar o aviso globalmente -- que resolveria este caso e apagaria todos os outros.

---

## Parte 3 -- Serializacao: dois formatos, e um leitor propositalmente rigido

Arquivo: `src/serialization/reading_json.cpp`.

### 3.1 Por que dois formatos e nao um

```cpp
auto to_mqtt_payload(const domain::Reading& reading) -> std::string;    // sem identidade
auto to_journal_record(const domain::Reading& reading) -> std::string;  // com identidade
```

O payload MQTT **nao** carrega `fleet` nem `equipment`; o registro do journal carrega.

**Raciocinio.** No MQTT, a identidade ja e o topico (`dauer/{fleet}/{equipment}`).
Repeti-la no corpo criaria duas fontes de verdade que podem divergir -- e divergiriam no dia
em que alguem republicasse um payload em outro topico. Em disco nao existe topico; sem os
campos, o processo reiniciado nao saberia para onde publicar o que ficou pendente.

**A mesma leitura, dois formatos, porque o contexto carrega informacao diferente.** E um
principio geral: nao serialize "o objeto", serialize o que o destino nao sabe.

### 3.2 Serializacao sem escape -- e por que isso e seguro aqui

```cpp
return std::format(R"({{"fleet":"{}",...}})", reading.equipment().fleet(), ...);
```

Nao ha escape de string em lugar nenhum. Em quase todo projeto isso seria um bug de
injecao esperando acontecer.

**Raciocinio.** E seguro porque o invariante foi estabelecido na fronteira: `Equipment` so
aceita `[A-Za-z0-9._-]`, validado uma vez na construcao (Parte 1.2), e o timestamp vem de
`format_iso8601_utc`, cujo alfabeto e conhecido. A seguranca do JSON vem do **tipo**, nao de
uma funcao de escape repetida em cada gravacao.

Isto so se sustenta enquanto a validacao de `Equipment` existir. E o tipo de acoplamento que
precisa estar documentado nos dois lados -- e esta: o comentario em `to_journal_record`
aponta para o invariante, e o de `Equipment` explica por que ele existe.

### 3.3 `RecordScanner` -- um leitor que recusa o que o projeto nunca escreve

```cpp
class RecordScanner final {
  auto skip_whitespace() noexcept -> void;
  [[nodiscard]] auto consume(char expected) noexcept -> bool;
  [[nodiscard]] auto read_string() -> std::optional<std::string>;
  [[nodiscard]] auto read_unsigned() noexcept -> std::optional<std::uint64_t>;
  [[nodiscard]] auto at_end() noexcept -> bool;
```

**O caminho obvio.** Usar uma biblioteca de JSON. Resolveria em cinco linhas.

**Raciocinio contra.** Um parser de proposito geral aceita **tudo** que e JSON valido:
escapes, aninhamento, numeros fracionarios, chaves repetidas, chaves desconhecidas. Este
formato tem um unico produtor -- este projeto -- e qualquer variacao significa uma de duas
coisas: corrupcao em disco ou adulteracao. Aceitar a variacao e transformar as duas em dado
valido.

Veja o que o leitor recusa, e o que cada recusa protege:

| Recusa | Onde | O que protege |
|---|---|---|
| `\` ou byte de controle na string | `read_string` | linha que nao foi escrita por este projeto -- o dominio proibe esses caracteres |
| numero com `.`, `e`, `E` | `read_unsigned` | fracao em campo declarado inteiro |
| chave repetida | `store` | a ultima ocorrencia "vencer" mascararia adulteracao |
| chave desconhecida | `read_field` | versao diferente do formato, ou campo injetado |
| chave faltando | verificacao final | registro incompleto virando leitura com zeros |
| sobra apos `}` | `at_end` | prefixo valido seguido de lixo |

**Por que a verificacao final e escrita campo a campo** em vez de um `has_all_fields()`:

```cpp
if (!fields.fleet.has_value() || !fields.equipment.has_value() || ...) { return std::nullopt; }
```

Um auxiliar separado esconderia a garantia do compilador e das ferramentas de analise, que
deixariam de enxergar a ligacao entre a checagem e os `.value()` logo abaixo. E um caso em
que a repeticao explicita paga por si.

### 3.4 O `catch` no fim, e o contrato "leitura ruim nao lanca"

```cpp
try {
    return domain::Reading{ domain::Equipment{...}, ... };
} catch (const std::invalid_argument&) {
    return std::nullopt;
}
```

`Equipment` lanca para identidade invalida (Parte 1.2). Aqui, a origem e um arquivo em disco,
e byte trocado em disco e **dado esperado**. Traduzir para `nullopt` mantem o contrato
"leitura ruim nao lanca" e evita que um bit virado derrube o coletor no boot -- que seria a
falha mais frustrante possivel: o mecanismo de recuperacao impedindo a recuperacao.

**Volte a Parte 1.2 e compare.** A mesma condicao, `Equipment` invalido, e excecao numa
borda e `nullopt` na outra. A diferenca nao esta na condicao, esta em **de onde o dado
veio**.

---

## Parte 4 -- Aquisicao: J1939 do identificador aos bytes

Arquivos: `src/acquisition/j1939.cpp`, `socketcan_reading_source.cpp`,
`simulated_reading_source.cpp`.

Referencia normativa: as normas **SAE J1939-21** (camada de dados) e **J1939-71** (parametros
de veiculo) sao pagas e nao tem versao publica; o que esta implementado aqui e a parte de
enderecamento e extracao que qualquer texto sobre J1939 descreve. Para o lado do Linux, a
fonte e a [documentacao do SocketCAN no kernel](https://www.kernel.org/doc/html/latest/networking/can.html).

### 4.1 A decisao de nao usar o stack `can-j1939` do kernel

O Linux tem um stack J1939 pronto (`CONFIG_CAN_J1939`), que resolveria transporte
multi-quadro (BAM/TP) e enderecamento.

**Raciocinio da recusa.** Duas partes:

1. **Nao e preciso.** Os PGN que este coletor acompanha sao todos de difusao e cabem em 8
   bytes. Transporte multi-quadro nao entra em jogo.
2. **Esconderia o que vale entender.** O stack entregaria PGN e dados prontos. A conversao
   do identificador de 29 bits em PGN e a extracao dos SPN -- a unica parte especificamente
   J1939 do projeto -- desapareceriam atras de uma API.

E uma decisao de projeto de estudo, e esta declarada como tal no README. Num produto com
prazo, usar o stack seria a escolha certa. **Reconhecer qual criterio esta em jogo e parte
do que se aprende aqui.**

### 4.2 `decode_header` -- a excecao que engana quem le rapido

```text
 28..26   25    24    23..16      15..8      7..0
priority  EDP   DP   PDU Format  PDU Spec  Source Address
```

```cpp
if (pdu_format < pdu2_threshold) {       // 240
    header.parameter_group_number = page_bits | (pdu_format << 8U);
    header.destination_address = pdu_specific;
} else {
    header.parameter_group_number = page_bits | (pdu_format << 8U) | pdu_specific;
}
```

**A regra.** Quando o campo PDU Format e **menor que 240**, o quadro e enderecado (PDU1) e o
byte seguinte (`PS`) e o **endereco de destino**, nao parte do PGN. De 240 em diante e
difusao (PDU2) e o mesmo byte entra no PGN.

**O que acontece se voce ignorar.** Incluir o destino no PGN faria cada par de nos parecer um
grupo de parametros diferente: o mesmo PGN 61444 vindo para destinos diferentes viraria
61444+0, 61444+1, 61444+3... e nenhuma tabela casaria. O sintoma em campo seria "o coletor
nao reconhece nada", com o barramento perfeitamente funcional.

**Os bits de pagina.** EDP (bit 25) e DP (bit 24) entram no PGN deslocados para os bits 17 e
16. Sao o que permite a J1939 ter mais grupos do que o campo de formato sozinho comportaria.

**Verifique voce mesmo:** em `tests/acquisition_tests.cpp`, procure o caso que cobre PDU1 --
ele existe justamente para travar essa regra.

### 4.3 `read_field` -- little-endian e os marcadores de indisponibilidade

```cpp
const std::uint8_t most_significant = data[field.byte_offset + field.byte_length - 1];
if (most_significant == not_available_marker || most_significant == sensor_error_marker) {
    return std::nullopt;
}
```

**Os dois marcadores.** A J1939 reserva o topo da faixa de cada parametro: byte mais
significativo `0xFF` significa "parametro nao disponivel" e `0xFE` significa "erro do
sensor".

**Por que descartar em vez de publicar.** Publicar esses codigos como medida enviaria
**255 graus de temperatura** para o broker toda vez que um sensor faltasse. E um dado que
parece valido, passa por qualquer validacao de faixa razoavel, e polui a serie historica.
Um sensor ausente deve produzir **ausencia**, nao um numero.

```cpp
for (std::size_t index = field.byte_length; index > 0; --index) {
    value = (value << 8U) | data[field.byte_offset + index - 1];
}
```

**Little-endian, como manda a J1939**: o byte de menor endereco e o menos significativo.

**Por que este erro e perigoso.** Trocar a ordem passa despercebido em valores pequenos --
rotacao baixa continua parecendo plausivel -- e so aparece como leitura absurda quando a
maquina acelera. E o tipo de bug que sobrevive a todos os testes de bancada e falha em
producao.

**Verifique voce mesmo:** o quadro EEC1 da demonstracao e `FF7D96E02E00FFFF`. O SPN 190 esta
no offset 3, com 2 bytes: `E0 2E`. Little-endian: `0x2EE0` = 12000. A 0,125 rpm/bit, sao
1500 rpm. Confira contra a saida do `mqtt-e2e-check.sh`.

O laco descendente com `index > 0` e `index - 1` existe porque `std::size_t` e sem sinal:
um laco `for (i = n-1; i >= 0; --i)` nunca termina.

### 4.4 `decode_frame` -- lista vazia nao e erro

```cpp
if (!definition.has_value()) { return {}; }
```

Um barramento real tem dezenas de grupos que este coletor nao acompanha. Tratar cada um como
falha encheria o log de ruido sem nenhuma acao possivel do outro lado -- e ruido constante
treina quem opera a ignorar o log.

O adaptador conta esses quadros em `ignored_frames_`, que e diagnostico util: **numero alto
com zero leituras significa barramento vivo e tabela de PGN incompleta**, um problema
completamente diferente de cabo solto. Sem essa contagem, os dois sintomas seriam
indistinguiveis.

### 4.5 `SocketCanReadingSource` -- o socket e o orcamento por ciclo

```cpp
descriptor_{::socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW)}
```

**Nao bloqueante desde a criacao.** A porta promete "a proxima leitura, *se houver*". Uma
leitura bloqueante impediria o mesmo laco de escoar a fila enquanto o barramento estivesse
quieto -- o coletor pararia de publicar o backlog porque a maquina esta desligada, que e o
oposto do que se quer.

`SOCK_CLOEXEC` fecha o descritor num `exec`, evitando vazar o socket para processos filhos.

```cpp
if ((raw.can_id & CAN_EFF_FLAG) == 0U || (raw.can_id & CAN_ERR_FLAG) != 0U ||
    (raw.can_id & CAN_RTR_FLAG) != 0U) { return std::nullopt; }
```

J1939 usa **exclusivamente** identificador de 29 bits (*extended frame format*). Um quadro
padrao no mesmo barramento pertence a outro protocolo; quadros de erro e RTR nao carregam
dado de parametro.

```cpp
std::size_t frames_read = 0;
while (frames_read < options_.frames_per_batch) {
    ...
    if (result < 0) { if (errno == EINTR) { continue; } ... }
    ++frames_read;
```

**Raciocinio sutil.** O teto conta quadros **efetivamente lidos**, e nao voltas do laco.
Contar voltas faria uma sequencia de `EINTR` consumir o orcamento do ciclo e devolver o
controle sem ter lido nada, deixando o barramento acumular no buffer do kernel. Note que o
`++frames_read` esta depois do tratamento de erro, nao no cabecalho do laco.

### 4.6 `SimulatedReadingSource` -- determinismo como requisito

```cpp
const auto timestamp = options_.start + (options_.step * static_cast<std::int64_t>(tick_));
```

**O instante nunca vem de `now()`.** Vem de `start + step * tick`. Um teste que dependesse do
relogio da maquina falharia de vez em quando, e **um teste que falha de vez em quando ensina
a ignorar falha** -- que e pior do que nao ter teste.

```cpp
const bool has_any_signal = std::ranges::any_of(options_.frames, [](const CanFrame& frame) {
    return !decode_frame(frame).empty();
});
if (!has_any_signal) { exhausted_ = true; return; }
```

**Por que decidir isso no construtor.** Com `repeat` ligado, uma lista em que nenhum quadro
rende sinal faria `next_reading` girar para sempre procurando o proximo sinal. Decidir uma
vez, na construcao, torna `next_reading` **incapaz** de travar -- a garantia vem da estrutura,
nao de um cuidado que alguem precisa lembrar.

**`tick_` separado de `frame_index_`.** Com `repeat`, usar o indice para calcular o instante
faria a segunda volta repetir os timestamps da primeira, e o coletor publicaria leituras
novas com hora antiga. `tick_` conta quadros entregues desde o inicio e nunca reinicia.

**`paced` usa `steady_clock`, nunca `system_clock`.** Um ajuste de relogio (NTP, fuso) nao
pode adiantar nem congelar a aquisicao. Ja o carimbo da leitura continua vindo de `start` e
`step`: **o tempo do dado e o tempo da execucao sao coisas diferentes**, e o codigo usa
relogios diferentes para cada um.

---

## Parte 5 -- A fila duravel: a peca central

Arquivo: `src/queue/journal_reading_queue.cpp`. E o arquivo mais denso do projeto, e o que
mais recompensa leitura atenta. Se voce so estudar uma parte, estude esta.

### 5.1 O formato, e por que ele e assim

```text
P 3fa8c1d2 {"fleet":"fazenda-norte",...,"sequence":42}
A
```

Quatro propriedades do formato, cada uma cobrindo um modo de falha da Parte 0:

**Append-only.** Gravar sempre no fim transforma "atualizar a fila" em uma unica escrita
sequencial. Uma estrutura atualizada no lugar precisaria de escrita atomica de varios setores
para nao ficar inconsistente numa queda; **um append so pode terminar completo ou truncado, e
truncado e detectavel** pela falta do fim de linha.

**CRC por registro.** Escrita completa nao e a mesma coisa que escrita integra. Sem CRC, uma
linha corrompida que por acaso continuasse sendo JSON valido viraria uma leitura
silenciosamente errada -- e o CRC e conferido **antes** do parse, exatamente por isso.

**`ack` como marca separada.** Remover a leitura publicada exigiria reescrever o arquivo a
cada confirmacao. Uma marca de uma linha diz "a primeira pendente saiu", e o custo de
reescrever fica adiado para a compactacao.

**A marca `A` nao diz qual leitura confirmou.** Nao precisa: o contrato da porta so permite
confirmar a leitura devolvida por `peek()`, que e sempre a primeira. Guardar a leitura de novo
dobraria o arquivo para repetir o que a posicao ja diz. **O formato em disco herda a garantia
da API** -- e um exemplo de como um contrato bem escolhido simplifica tudo o que vem depois.

### 5.2 `write_all` -- o erro classico que produz arquivo truncado

```cpp
while (written < data.size()) {
    const auto result = ::write(descriptor, remaining.data(), remaining.size());
    if (result < 0) { if (errno == EINTR) { continue; } throw ...; }
    written += static_cast<std::size_t>(result);
}
```

**Raciocinio.** [`write(2)`](https://pubs.opengroup.org/onlinepubs/9699919799/functions/write.html)
tem permissao de gravar **menos** bytes do que foi pedido, sem que isso seja erro. Tratar o
retorno como "gravou tudo" e o jeito classico de produzir arquivo truncado que so aparece
meses depois, sob carga -- e num journal, truncado significa dado perdido.

O `EINTR` aqui e consequencia direta de nao usar `SA_RESTART` (Parte 2.4).

### 5.3 `sync_directory` -- durabilidade do *nome*, nao do conteudo

```cpp
const int descriptor = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
const int result = ::fsync(descriptor);
```

Esta e a parte menos intuitiva de durabilidade em sistemas de arquivos, e a que quase todo
projeto erra.

**Raciocinio.** [`fsync(2)`](https://pubs.opengroup.org/onlinepubs/9699919799/functions/fsync.html)
sobre um arquivo garante que o **conteudo** dele chegou ao disco. Nao garante que a **entrada
de diretorio** que da nome a ele chegou. Um arquivo recem-criado (ou recem-renomeado) pode ter
todo o conteudo em disco e **nao existir** apos a queda, porque o diretorio ainda estava em
cache.

Isso importa em dois pontos do arquivo:

1. **Na compactacao**, depois do `rename` -- sem isso, a fila poderia apontar para um nome que
   ainda nao existe em disco.
2. **Na abertura**, quando o `O_CREAT` acabou de criar o journal -- sem isso, uma queda logo
   apos o primeiro `push` levaria junto o proprio nome do arquivo. Era um furo real, corrigido
   depois da V1.0 inicial; ver o commit "Sincroniza o diretorio do journal na abertura".

Leitura complementar recomendada: [LWN, "Ensuring data reaches disk"](https://lwn.net/Articles/457667/),
que trata exatamente desta armadilha.

### 5.4 `push` -- a ordem que define a promessa

```cpp
auto JournalReadingQueue::push(domain::Reading reading) -> void {
  append_line(push_marker, serialization::to_journal_record(reading));
  pending_.push_back(std::move(reading));
}
```

**Duas linhas, e a ordem entre elas e a promessa inteira do projeto.**

Grava em disco (com `fsync`, se `sync_on_write`) e **so entao** aceita em memoria. Na ordem
inversa, uma falha de disco deixaria a leitura viva apenas no processo, e a fila mentiria
sobre ser duravel ate a proxima queda -- quando o dado simplesmente nao estaria la.

E por isso que `append_line` **lanca** em caso de falha, em vez de devolver `bool`: nao ha
como "continuar sem gravar". Se o disco falhou, a leitura nao foi aceita, e o chamador precisa
saber disso de forma que nao possa ser ignorada por engano.

**E aqui que mora a limitacao conhecida da V1.0**: se o disco encher, esse `throw` derruba o
processo. Ver [ARCHITECTURE.md](ARCHITECTURE.md#limitacao-conhecida-a-fila-nao-tem-teto).

### 5.5 `ack` -- por que ignorar em vez de corrigir

```cpp
if (pending_.empty() || !(pending_.front() == reading)) { return; }
```

Um `ack` que nao casa com a frente significa que o chamador publicou algo que a fila nao
entregou -- um bug em algum lugar.

**As duas saidas possiveis:** apagar a frente assim mesmo, ou nao fazer nada. Apagar
perderia uma leitura aceita, **o unico erro que este projeto trata como inaceitavel**. Nao
fazer nada mantem a leitura pendente, e o proximo ciclo a reapresenta -- na pior hipotese, uma
duplicata.

De novo o mesmo criterio da Parte 0, aplicado num caso que parece puramente defensivo:
**quando em duvida, duplique; nunca perca.**

### 5.6 `replay` -- recuperar e, principalmente, cortar

```cpp
std::size_t valid_offset = 0;
...
line_start = newline + 1;
valid_offset += line.size() + 1;
```

`valid_offset` acompanha o fim da **ultima linha aceita**. Tudo depois dele e sobra de uma
escrita interrompida.

```cpp
if (file_size_bytes > valid_offset) {
    discarded_on_open_ = file_size_bytes - valid_offset;
    if (::ftruncate(descriptor_, static_cast<::off_t>(valid_offset)) != 0) { throw ...; }
```

**Por que cortar, e nao apenas parar de ler.** Sem o `ftruncate`, o proximo append ficaria
**depois** de uma linha quebrada. A abertura seguinte pararia no mesmo ponto e descartaria
tudo o que foi gravado depois da queda -- e a cada reinicio o problema se repetiria, com mais
dados perdidos. O corte torna a recuperacao **idempotente**: a segunda abertura nao encontra
residuo nenhum.

**Verifique voce mesmo:** em `tests/queue_tests.cpp`, o caso que trunca o arquivo abre a fila
**duas vezes** e exige `discarded_on_open() == 0` na segunda. E exatamente esta propriedade.

```cpp
if (line.size() == 1 && line[0] == ack_marker) {
    if (pending_.empty()) { stop_replay = true; break; }
```

Confirmacao sem leitura correspondente so aparece se o arquivo foi editado ou corrompido.
Continuar aplicaria a marca a uma leitura errada mais adiante -- descartando dado bom.

```cpp
if (acks_replayed > 0) { compact(); }
```

**Por que compactar na abertura, mas so quando ha o que compactar.** As marcas de `ack` ja
aplicadas sao peso morto; sem essa limpeza, reinicios sucessivos herdariam o historico inteiro
para sempre. Mas um journal so de pendentes ja esta na forma minima, e reescreve-lo custaria
uma copia completa a cada boot sem ganhar nada.

### 5.7 `compact` -- a sequencia que nao pode ser reordenada

```cpp
1. abre temporario (.compact)
2. escreve todos os pendentes
3. fsync(temporario)          <-- antes do rename
4. rename(temporario, path)   <-- atomico
5. fsync(diretorio)           <-- torna o rename duravel
6. fecha e reabre descriptor_ <-- o antigo aponta para o arquivo substituido
```

**Cada passo tem um porque, e trocar dois de lugar quebra a garantia:**

**3 antes de 4.** O conteudo novo precisa estar em disco **antes** do rename. Na ordem
inversa, uma queda entre as duas operacoes deixaria o nome definitivo apontando para um
arquivo vazio -- e a fila perderia tudo que estava pendente.

**4 e atomico.** `rename` sobre o mesmo sistema de arquivos e atomico: ou o arquivo novo
aparece inteiro, ou o antigo continua valendo. Nunca ha um estado intermediario visivel.

**5 e obrigatorio.** Pela mesma razao da Parte 5.3: o rename so e duravel apos o diretorio ser
sincronizado.

**6 e facil de esquecer.** Apos o rename, `descriptor_` ainda aponta para o arquivo antigo,
agora sem nome. Continuar escrevendo nele gravaria em um arquivo que ninguem mais vai ler --
o processo pareceria funcionar perfeitamente e o dado sumiria no proximo boot. Note tambem
que o reabrir usa `O_APPEND`.

O `catch (...)` que remove o temporario e fecha o descritor existe para nao deixar lixo se
algo falhar no meio -- e relanca, porque compactacao falha e problema real.

---

## Parte 6 -- Uplink: MQTT escrito byte a byte

Arquivos: `src/uplink/mqtt_codec.cpp`, `mqtt_reading_publisher.cpp`.

Referencia normativa: [MQTT 3.1.1 (OASIS)](http://docs.oasis-open.org/mqtt/mqtt/v3.1.1/os/mqtt-v3.1.1-os.html).
As secoes citadas abaixo sao dela. Vale abrir ao lado -- e uma especificacao curta e legivel,
e a maior parte dela nao se aplica a um cliente que so publica.

### 6.1 Por que nao usar uma biblioteca

**Raciocinio.** Um coletor **so publica**: nao assina topico, nao recebe mensagem, nao usa
will, nao usa sessao persistente. Isso reduz o protocolo necessario a sete pacotes: CONNECT,
CONNACK, PUBLISH, PUBACK, PINGREQ, PINGRESP, DISCONNECT. E pequeno o bastante para ser
implementado e testado byte a byte, e elimina uma dependencia externa do build.

**O risco assumido, e como ele e coberto.** O risco de escrever protocolo a mao e interpretar
a especificacao errado e ter testes que **concordam com o proprio erro** -- um teste de codec
so prova que os bytes seguem a especificacao *como este projeto a leu*. Por isso existe um job
de CI que publica contra um Mosquitto de verdade. **Reconhecer que o teste de unidade nao
cobre esse risco, e criar a verificacao que cobre, e a parte que vale aprender.**

### 6.2 `encode_remaining_length` -- o varint que separa cliente que funciona de cliente que parece funcionar

```cpp
for (std::size_t index = 0; index < max_remaining_length_bytes; ++index) {
    auto byte = static_cast<std::uint8_t>(length % 128U);
    length /= 128U;
    if (length > 0) { byte = static_cast<std::uint8_t>(byte | continuation_bit); }
    encoded.push_back(byte);
    if (length == 0) { break; }
}
```

Secao 2.2.3 da especificacao: 7 bits de dado por byte, bit 8 como continuacao, ate quatro
bytes (268 435 455).

**Por que este e o bug classico.** Mensagens curtas cabem em um byte e escondem o erro. Um
cliente testado so com elas funciona perfeitamente ate a primeira que passa de 127 bytes --
ja em campo.

**E este projeto passa raspando.** O que conta nao e o tamanho do payload, e o *remaining
length* do pacote inteiro: 2 bytes de tamanho do topico + o topico + 2 bytes de identificador
+ o payload. Com os valores padrao, isso da **119 bytes** -- oito abaixo da fronteira. Faca a
conta voce mesmo:

```text
topico   "dauer/fazenda-norte/colheitadeira-01"          36
tamanho do topico                                       + 2
identificador do pacote                                 + 2
payload  {"spn":513,...,"sequence":1}                   +79
                                                       ----
remaining length                                        119     (fronteira: 127)
```

Oito bytes de folga significam que o caminho de dois bytes **e alcancado em operacao normal**,
nao em teoria: um nome de frota ou de equipamento um pouco mais descritivo ja cruza, e a
propria `sequence` cruza sozinha ao chegar a dez digitos, o que acontece depois de meses de
coleta continua. No limite de `uint64`, o pacote vai a 158 bytes.

Ou seja: um cliente que so testasse com os valores da demonstracao passaria, e falharia
sozinho meses depois, sem que ninguem tivesse tocado no codigo.

**O laco sempre gera pelo menos um byte, inclusive para comprimento zero.** PINGREQ e
DISCONNECT tem corpo vazio e precisam do `0x00` explicito; sem ele, o broker leria o inicio do
proximo pacote como se fosse o comprimento deste, e a partir dali o fluxo inteiro fica
deslocado.

**Verifique voce mesmo:** `tests/uplink_tests.cpp` cobre as nove fronteiras (0, 1, 127, 128,
16383, 16384, ...). Vale conferir cada uma contra a tabela da secao 2.2.3.

Na decodificacao, mais de quatro bytes com bit de continuacao e **pacote malformado**, nao
numero grande -- e a especificacao trata assim.

### 6.3 `encode_connect` -- a senha que so vai com o usuario

```cpp
if (!options.username.empty()) { flags |= 0x80U; }
if (!options.username.empty() && !options.password.empty()) { flags |= 0x40U; }
```

Secao 3.1.2.9: enviar senha sem usuario e pacote malformado. **O sintoma e cruel**: o broker
responde derrubando a conexao, sem explicar. Quem estivesse diagnosticando procuraria rede,
firewall, credencial errada -- tudo menos a ordem dos campos.

**`clean_session` ligado por padrao.** A durabilidade deste projeto mora na fila em disco, nao
na sessao do broker. Depender do broker guardar estado por nos criaria uma **segunda fonte de
verdade** para o dado que a primeira ja garante -- e as duas poderiam divergir.

### 6.4 `encode_publish` -- QoS 1, e por que RETAIN fica desligado

```cpp
return assemble(fixed_header(PacketType::Publish, 0x02U), body);   // 0x02 == QoS 1
```

**Por que QoS 1 e o unico nivel coerente.** QoS 0 nao confirma nada, e sem confirmacao o
`ack` da fila nao teria em que se basear -- a fila descartaria dado sem saber se ele chegou.
QoS 2 acrescentaria duas viagens de rede para eliminar duplicata que a sequencia ja resolve no
consumidor. **A escolha de QoS nao e independente do resto do desenho**: ela e consequencia de
ter uma fila com `ack` e uma sequencia de deduplicacao.

**RETAIN desligado.** Faria o broker guardar a ultima leitura e entrega-la a todo assinante
novo. Em telemetria, isso significa **entregar um dado velho como se fosse atual** -- um
painel abrindo depois de a maquina desligar mostraria a ultima rotacao como se fosse agora.

### 6.5 `poll_until` e `wait_ready` -- prazo da operacao, nao da chamada

```cpp
[[nodiscard]] auto poll_until(int descriptor, short events, Clock::time_point deadline)
    -> std::optional<short>;
```

**Por que [`poll`](https://man7.org/linux/man-pages/man2/poll.2.html) e nao `SO_RCVTIMEO`.**
O prazo aqui e da **operacao inteira** (enviar o PUBLISH, esperar o PUBACK), nao de cada
chamada de socket. Com timeout por chamada, um broker que mandasse um byte por vez renovaria o
prazo indefinidamente e a operacao nunca terminaria -- o coletor ficaria vivo e parado, que e
pior do que uma falha visivel.

**Por que devolve `revents` cru, inclusive `POLLERR`,** em vez de julgar sozinho se deu certo:
quem espera dado trata `POLLERR` como fim de linha, mas quem espera o resultado de um
`connect` precisa exatamente desse aviso para ir buscar o motivo em `SO_ERROR`. Duas
necessidades diferentes, uma primitiva honesta.

### 6.6 `open_connection` -- quatro armadilhas de rede numa funcao

```cpp
for (const ::addrinfo* candidate = results; candidate != nullptr; candidate = candidate->ai_next)
```

**1. Percorre todos os enderecos.** Um host com IPv6 e IPv4 pode ter o registro IPv6 sem rota.
Parar no primeiro deixaria o coletor offline numa rede perfeitamente funcional.

```cpp
::socket(candidate->ai_family, candidate->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, ...)
```

**2. `connect` nao bloqueante.** Um `connect` bloqueante em host sem rota so desiste depois do
timeout do TCP, da ordem de **dois minutos**. O coletor pararia de coletar durante esse tempo,
e o prazo configurado nao valeria nada.

```cpp
if (errno == EINPROGRESS) {
    int socket_error = ETIMEDOUT;
    if (poll_until(descriptor, POLLOUT, deadline).has_value()) {
        ::getsockopt(descriptor, SOL_SOCKET, SO_ERROR, &socket_error, &error_size);
    }
```

**3. O resultado esta em `SO_ERROR`, nao no `revents`.** Um socket que "sinalizou" pode ter
falhado com conexao recusada. Consultar apenas o `poll` reportaria sucesso para uma conexao que
nao existe.

```cpp
    errno = socket_error;   // antes do proximo candidato
```

**4. Restaurar `errno`.** Sem esta linha, `errno` continuaria com o `EINPROGRESS` da chamada
anterior, e a mensagem de erro diria "operacao em andamento" para uma conexao que foi
**recusada** -- mandando quem diagnostica procurar rede lenta em vez de broker parado. Uma
linha, e a diferenca entre um log util e um log enganoso.

### 6.7 `publish` -- a funcao que nunca lanca

```cpp
auto MqttReadingPublisher::publish(const domain::Reading& reading) -> bool {
  try {
    ...
  } catch (const std::exception& error) {
    fail(std::format("erro inesperado ao publicar: {}", error.what()));
    return false;
  }
}
```

**Raciocinio.** A porta promete devolver `false` quando a entrega falha, e o coletor conta com
isso para transformar broker fora do ar em fila que cresce. Excecao vazando daqui derrubaria o
processo **exatamente no cenario que o projeto existe para sobreviver** -- rede ruim em campo.

O `catch (...)` amplo e normalmente suspeito. Aqui e a regra da classe, esta documentada no
header, e a alternativa e pior: qualquer excecao inesperada de qualquer camada abaixo mataria
o coletor.

```cpp
if (!acknowledged.has_value() || *acknowledged != identifier) {
    fail("PUBACK fora de ordem ou malformado");
    return false;
}
```

**Aceitar qualquer PUBACK confirmaria uma leitura pela entrega de outra**, e a fila
descartaria algo que o broker nunca recebeu. Perda silenciosa, no unico ponto onde perda e
inaceitavel. Repare que o identificador **pula o zero**, reservado pela especificacao para
"sem identificador".

`fail()` sempre fecha o socket. Isso e o que torna a conexao auto-recuperavel: qualquer erro
marca a conexao como morta, e a proxima tentativa reconecta, em vez de insistir num descritor
invalido.

### 6.8 `keep_alive` -- a obrigacao do cliente que quase passou despercebida

```cpp
if (!is_connected() || options_.keep_alive_seconds == 0) { return true; }
const auto interval = std::chrono::seconds{options_.keep_alive_seconds} / 2;
if (Clock::now() - last_activity_ < interval) { return true; }
```

**A regra.** Secao 3.1.2.10: o CONNECT anuncia um prazo, e o **cliente** e obrigado a mandar
um PINGREQ dentro dele. Passado uma vez e meia o prazo sem trafego, o servidor **deve**
desconectar.

**Como o bug existia.** `encode_pingreq` estava implementado e testado desde o inicio, mas
nada em producao o chamava. Testes de codec passavam -- eles verificam os bytes, nao o
comportamento temporal. O projeto anunciava um contrato que nao cumpria.

**Quando doia.** Um coletor cuja unica fonte de trafego e a publicacao fica ocioso quando o
barramento emudece -- maquina desligada, chave fora. A maquina religando encontrava a conexao
ja morta: uma reconexao desperdicada e um aviso de "uplink indisponivel" que nao descrevia
falha nenhuma.

**Por que na metade do prazo.** O ping precisa **chegar** antes de o broker desistir, e a
folga cobre a viagem de rede e um ciclo atrasado do laco. Mirar no limite seria apostar na
latencia.

**Por que a resposta e conferida** com `is_pingresp`, e nao apenas aguardada: um broker que
devolvesse outro pacote deixaria um byte orfao no fluxo, e o proximo PUBACK seria lido
deslocado -- o erro contaminaria todas as publicacoes seguintes.

**Por que nunca abre conexao.** Sem nada a publicar, sustentar um canal que nenhuma leitura
espera so gastaria rede -- e num link de celular tarifado, gastaria dinheiro. Quem conecta e
`publish`.

**Verifique voce mesmo:** este e o unico bug do projeto cuja demonstracao exige tempo real.
Compile um programa que conecte com `keep_alive_seconds = 10`, publique, espere 18 segundos e
publique de novo -- com e sem chamar `keep_alive()`. Sem, a segunda publicacao falha com
"PUBACK nao chegou no prazo".

---

## Parte 7 -- Aplicacao: a regra de negocio em quarenta linhas

Arquivo: `src/app/collector.cpp`.

```cpp
auto Collector::run_cycle(std::size_t max_readings) -> CycleReport {
  const std::size_t collected = collect(max_readings);
  CycleReport report = flush(max_readings);
  report.collected = collected;
  return report;
}
```

**`collect` antes de `flush`, sempre.** Leitura nova entra na fila antes de qualquer tentativa
de publicacao. Na ordem inversa, uma leitura recem-adquirida ficaria em memoria esperando a
rede -- exatamente o estado que a fila existe para impedir.

```cpp
while (report.published < max_readings) {
    const auto pending = queue_->peek();
    if (!pending.has_value()) { break; }
    if (!publisher_->publish(*pending)) { report.uplink_failed = true; break; }
    queue_->ack(*pending);
    ++report.published;
}
```

**Parar na primeira falha e a decisao menos obvia do projeto.**

**O caminho obvio:** seguir tentando as proximas leituras. Talvez a falha fosse especifica
daquela mensagem.

**O que ele quebra.** Duas coisas. Primeiro, entregaria **fora de ordem** -- a leitura que
falhou continua pendente e sera reapresentada depois das que passaram. Segundo, e pior: com o
broker fora do ar, **toda** publicacao falha, e o ciclo gastaria um timeout de rede (5 s) por
leitura da fila inteira, a cada ciclo. Uma fila de mil leituras consumiria mais de uma hora
por ciclo, e o coletor pararia de coletar.

Parar na primeira falha preserva a ordem por equipamento e transforma queda de rede em fila
que cresce -- o comportamento documentado.

**O teto por ciclo.** Sem ele, uma fonte sempre pronta (rajada de CAN, ou replay) prenderia o
ciclo indefinidamente e o coletor nunca chegaria a publicar. O mesmo teto limita o escoamento,
para que um backlog grande nao monopolize o ciclo depois que a rede volta.

**O `Collector` nao conhece CAN, arquivo nem MQTT** -- apenas as tres portas. E o que permite
testar a regra de negocio inteira, incluindo o caso que mais importa (broker fora do ar), com
implementacoes em memoria, sem subir broker nem interface de rede. Abra `tests/app_tests.cpp`
e confirme: nao ha socket nem arquivo em lugar nenhum -- a unica ocorrencia da palavra
`socketcan` no arquivo e uma string, num caso que exercita o parsing da linha de comando.

---

## Parte 8 -- Composicao: onde tudo se conecta

Arquivo: `apps/dauercollect.cpp`. E o **unico** arquivo que conhece todos os tipos concretos.

```cpp
struct SelectedSource final {
  std::unique_ptr<ReadingSource> source;
  SequenceGenerator* sequences{nullptr};
};
```

**Por que o numerador viaja junto.** Ele precisa ser realimentado com o que a fila duravel
recuperou, e a porta `ReadingSource` -- corretamente -- nao expoe esse detalhe. Em vez de
poluir a porta com um metodo que so a composicao usa, a composicao carrega o ponteiro. **A
porta permanece minima; o acoplamento fica onde ja havia acoplamento.**

```cpp
auto restore_sequences(const JournalReadingQueue& queue, SequenceGenerator& sequences) -> void {
  for (const auto& reading : queue.recovered()) {
    sequences.observe(reading.equipment(), reading.sequence());
  }
}
```

**Tres linhas, e o invariante 5 depende inteiramente delas.** Volte a Parte 1.5 se nao estiver
claro por que.

A ordem de inicializacao em `run` nao e arbitraria -- cada passo depende do anterior. Em
particular: `Equipment` e construido **antes** de qualquer recurso ser aberto, para que
identidade invalida falhe antes de criar arquivo ou socket. E `MqttReadingPublisher` **nao
conecta** no construtor: um coletor que exigisse broker no ar para subir seria inutil
justamente no cenario para o qual foi feito.

```cpp
if (report.uplink_failed && !uplink_was_down) { log_warning(...); uplink_was_down = true; }
else if (!report.uplink_failed && uplink_was_down) { log_info(...); uplink_was_down = false; }
```

**Log por transicao, nao por ciclo.** Um aviso a cada 200 ms com o broker fora do ar encheria
o journal em minutos e esconderia **o momento em que a rede voltou** -- que e a unica
informacao que alguem procura depois. Duas variaveis de estado e duas linhas resolvem.

```cpp
if (report.collected == 0 && report.published == 0) {
    if (!publisher.keep_alive()) { ... }
    std::this_thread::sleep_for(config.cycle_interval);
}
```

**Dormir so quando o ciclo nao teve trabalho.** Com backlog para escoar, pausar atrasaria a
recuperacao justamente depois de a rede voltar.

```cpp
const auto raw_arguments = std::span{argv, static_cast<std::size_t>(argc)}.subspan(1);
```

**A aritmetica de ponteiro sobre `argv` aparece uma vez, na fronteira do programa.** De
`parse_config` para dentro so existem `std::string_view`. E um padrao geral que vale levar:
converta representacoes inseguras **uma vez, na borda**, nunca espalhado.

---

## Parte 9 -- Os testes: como cada um prova o que promete

### 9.1 O harness proprio

`tests/support/test_harness.hpp` cabe em uma tela. Tres decisoes:

- **nenhuma falha interrompe a execucao** -- todos os casos rodam e o relatorio lista tudo de
  uma vez, em vez de revelar um problema por compilacao;
- **o processo termina por `return` do `main`, nunca por `std::exit`** -- para que destrutores
  rodem e o preset com sanitizers analise um encerramento normal;
- **toda falha carrega arquivo e linha** via `std::source_location`, entao a mensagem descreve
  a **regra violada** e nao precisa repetir onde ela mora.

Repare nas mensagens de `expect`: elas dizem "o que deveria valer", nao "o que falhou". Isso e
deliberado -- uma suite de testes bem escrita e documentacao executavel das regras.

### 9.2 Determinismo como requisito, nao preferencia

Todas as fixtures usam instantes fixos (`reference_timestamp()` = 2026-07-07T12:34:56.789Z),
nunca `now()`. `TemporaryDirectory` usa nome aleatorio em vez de fixo, porque casos que
compartilhassem caminho passariam sozinhos e falhariam quando rodados juntos -- "o tipo de
falha que se costuma culpar no teste instavel em vez de no teste errado".

Em `sample_reading`, a sequencia entra tambem no valor bruto, para que duas leituras nunca
sejam iguais por acidente: um teste de fila que casasse a leitura errada passaria em silencio
se todas as fixtures fossem identicas.

### 9.3 O contrato comum de fila

Em `tests/queue_tests.cpp`, o mesmo conjunto de verificacoes roda sobre `InMemoryReadingQueue`
e `JournalReadingQueue`. **Escrito uma vez, rodado duas.** E o que impede as duas de
divergirem em silencio, o que arruinaria seu uso como substitutas uma da outra nos testes das
camadas de cima.

### 9.4 `crash_safety_tests` -- o teste que da sentido ao projeto

```cpp
constexpr std::array<std::size_t, 4> kill_after{3, 17, 41, 96};
```

O processo filho grava no journal e avisa o pai **depois** de cada `push` retornar. O pai
espera N confirmacoes, manda `SIGKILL`, reabre o arquivo e confere.

**Por que a ordem do aviso importa.** O aviso sai depois de `push` retornar -- entao toda
sequencia que o pai leu foi **aceita pela fila**, e portanto nao pode ter sumido, aconteca o
que acontecer em seguida. E isso que torna a verificacao honesta.

**Por que quatro pontos diferentes.** Variar o instante da morte move o ponto de corte para
posicoes diferentes do arquivo. Um unico ponto fixo testaria uma unica posicao de escrita e
poderia passar por sorte.

**Por que `SIGKILL` e nao `SIGTERM`.** O processo nao recebe chance de fechar arquivo, esvaziar
buffer ou rodar destrutor. E o mais proximo de queda de energia que se consegue sem desligar a
maquina.

**A ressalva, que o proprio teste documenta:** o cache do sistema operacional sobrevive a morte
do processo. Este teste prova durabilidade contra **queda do processo**; e o `fsync` que
estende a garantia para queda de energia, e isso nenhum teste em software consegue simular.
**Saber o que o teste nao prova e tao importante quanto o que ele prova.**

```cpp
runner.expect(recovered.size() >= last_confirmed, ...);
```

Repare no `>=`. A promessa nao e "o arquivo esta identico": e "nada confirmado sumiu". Uma
leitura **a mais** (a escrita que estava em voo e chegou a completar) e aceitavel; uma a menos
e a falha que o projeto existe para impedir.

---

## Parte 10 -- Build e portoes: por que eles reprovam de verdade

`CMakeLists.txt`, `.clang-tidy`, `.github/workflows/ci.yml`.

Muito projeto tem CI que "roda analise estatica" e nunca reprova nada. Quatro detalhes aqui
fazem a diferenca -- e cada um foi, em algum momento, um portao que parecia funcionar:

**`-fno-sanitize-recover=all`.** Por padrao o UBSan apenas imprime o diagnostico e deixa o
processo seguir: o binario termina com codigo 0 e o CTest reporta **PASS** mesmo tendo
detectado comportamento indefinido. Com esta flag, a primeira deteccao aborta.

**`HeaderFilterRegex: '(^|/)(include|src|apps|tests)/'`.** A regex e casada contra o caminho do
header como o compilador o resolve, que e **absoluto**. Uma regex ancorada em `^include/`
nunca casaria, e o efeito seria silencioso: todo aviso dentro de `include/` some sem ninguem
perceber. O `(^|/)` aceita as duas formas.

**`WarningsAsErrors: '*'`.** Aviso do clang-tidy e erro, igual a `-Werror`. Exige versao fixa
da ferramenta, senao um check novo reprova codigo que ninguem tocou.

**Versao fixada de clang-format e clang-tidy.** `clang-format` 18 quebra *trailing return type*
de um jeito e 19+ de outro, entao o mesmo arquivo passa numa maquina e reprova em outra, e o
portao vira ruido. As versoes vem de wheel do PyPI, nao do distro.

**Um comando de clang-tidy por arquivo, com stamp.** O clang-tidy nao paraleliza sozinho e
reanalisa toda a libstdc++ por arquivo. Como comandos independentes, o ninja distribui pelos
jobs e so refaz o desatualizado. A dependencia inclui **todos** os headers do projeto, porque
o clang-tidy nao produz depfile e um stamp que ignorasse headers ficaria valido depois de uma
mudanca de header -- escondendo aviso novo exatamente onde ele apareceria.

**Alvo indisponivel nao pode ser alvo ausente.** `dauercollect_add_unavailable_tool_target`
cria um alvo que **falha com mensagem** quando a ferramenta nao esta instalada. Sem isso,
`--target check-format` numa maquina sem clang-format falharia com "unknown target", que se le
como erro de digitacao -- e a rotina documentada no README passaria a nao existir em silencio.

Para rodar a matriz da CI localmente, sem esperar o runner: `scripts/ci-local.sh` (ver README).

---

## Parte 11 -- Roteiro de estudo

Uma ordem sugerida, do mais isolado ao mais acoplado. Cada etapa e verificavel.

**Etapa 1 -- Dominio (1 a 2 h).** Leia `domain/` inteiro; sao ~410 linhas somando headers e
implementacao, e boa parte disso e comentario explicando o porque. Rode
`ctest --preset debug -L domain`. Depois: **quebre alguma coisa de proposito** -- mude `floor`
para `round` em `format_iso8601_utc` e veja qual teste reclama. Se nenhum reclamar, voce
encontrou uma lacuna de teste (e vale escrever o caso).

**Etapa 2 -- J1939 (2 a 3 h).** Leia `j1939.cpp` com a tabela de bits da Parte 4.2 ao lado.
Pegue o quadro `0CF00400#FF7D96E02E00FFFF` e decodifique **no papel**: identificador em
binario, campos, PGN, e o SPN 190 a partir dos bytes. Confira contra
`tests/acquisition_tests.cpp`.

**Etapa 3 -- Fila duravel (3 a 4 h).** A parte mais densa. Leia `journal_reading_queue.cpp`
inteiro, depois responda sem olhar: por que `fsync` do diretorio? por que `ftruncate` em vez de
so parar de ler? o que quebra se `rename` vier antes de `fsync`? Depois rode a demonstracao:

```bash
./build/debug/dauercollect_app --journal /tmp/e.journal --max-cycles 8 --broker-port 9999
cat /tmp/e.journal        # so linhas P
printf 'lixo\n' >> /tmp/e.journal
./build/debug/dauercollect_app --journal /tmp/e.journal --max-cycles 1 --broker-port 9999
# repare no aviso de bytes descartados, e no arquivo cortado
```

**Etapa 4 -- MQTT (2 a 3 h).** Abra a [especificacao](http://docs.oasis-open.org/mqtt/mqtt/v3.1.1/os/mqtt-v3.1.1-os.html)
nas secoes 2.2, 3.1, 3.3 e 3.4, e leia `mqtt_codec.cpp` em paralelo. Depois suba um broker e
observe os bytes:

```bash
docker run -d --rm --name mq -p 1883:1883 eclipse-mosquitto:2 \
  sh -c "printf 'listener 1883\nallow_anonymous true\n' > /m.conf; exec mosquitto -c /m.conf"
mosquitto_sub -h 127.0.0.1 -t 'dauer/#' -v &
./build/debug/dauercollect_app --max-cycles 10
docker rm -f mq
```

**Etapa 5 -- O ciclo (1 h).** `collector.cpp` sao 67 linhas. Leia, depois leia
`tests/app_tests.cpp` e identifique qual teste corresponde a qual regra do cabecalho de
`collector.hpp`.

**Etapa 6 -- Integracao (1 a 2 h).** A bancada completa:

```bash
sudo scripts/vcan-demo.sh setup
scripts/vcan-demo.sh run
scripts/vcan-demo.sh offline    # a demonstracao que importa
```

**Etapa 7 -- Contribua com algo.** A limitacao conhecida (teto do journal) esta descrita em
[ARCHITECTURE.md](ARCHITECTURE.md#limitacao-conhecida-a-fila-nao-tem-teto) com as saidas
possiveis e a medicao que falta. E um exercicio real, com uma decisao de projeto de verdade
dentro.

### Perguntas para conferir se entendeu

Sem consultar o codigo:

1. Por que `Equipment` lanca excecao e `parse_journal_record` devolve `nullopt` para a **mesma**
   condicao?
2. O que acontece se `restore_sequences` for removido? Quando o sintoma aparece?
3. Por que `ack` ignora uma confirmacao que nao casa, em vez de corrigir a fila?
4. Por que `fsync` no arquivo nao basta, e o diretorio tambem precisa?
5. Por que parar o escoamento na primeira falha, em vez de tentar as proximas?
6. Por que o payload MQTT nao carrega `fleet` e `equipment`, mas o registro do journal carrega?
7. O que o `crash_safety_tests` **nao** prova?
8. Por que `SimulatedReadingSource` usa dois relogios diferentes?

As respostas estao, respectivamente, nas partes 1.2/3.4, 1.5, 5.5, 5.3, 7, 3.1, 9.4 e 4.6.

---

## Apendice -- Fontes normativas

Todas verificadas e acessiveis publicamente.

| Assunto | Fonte |
|---|---|
| MQTT 3.1.1 | [OASIS Standard](http://docs.oasis-open.org/mqtt/mqtt/v3.1.1/os/mqtt-v3.1.1-os.html) -- secoes 2.2 (cabecalho fixo), 3.1 (CONNECT), 3.3 (PUBLISH), 3.4 (PUBACK), 4.7 (topicos) |
| SocketCAN | [Linux kernel networking docs](https://www.kernel.org/doc/html/latest/networking/can.html) |
| `write(2)` | [POSIX / Open Group](https://pubs.opengroup.org/onlinepubs/9699919799/functions/write.html) -- escrita parcial |
| `fsync(2)` | [POSIX / Open Group](https://pubs.opengroup.org/onlinepubs/9699919799/functions/fsync.html) |
| `poll(2)` | [man7](https://man7.org/linux/man-pages/man2/poll.2.html) |
| Seguranca em tratador de sinal | [signal-safety(7)](https://man7.org/linux/man-pages/man7/signal-safety.7.html) |
| Durabilidade em disco | [LWN: Ensuring data reaches disk](https://lwn.net/Articles/457667/) |
| Formato de data e hora | [RFC 3339](https://www.rfc-editor.org/rfc/rfc3339) |
| CRC-32 (IEEE 802.3) | [Catalogo CRC (RevEng)](https://reveng.sourceforge.io/crc-catalogue/all.htm) |
| Prefixo de prioridade do journald | [sd-daemon(3)](https://www.freedesktop.org/software/systemd/man/sd-daemon.html) |
| Endurecimento de servico | [systemd.exec(5)](https://www.freedesktop.org/software/systemd/man/systemd.exec.html) |
| `std::chrono::parse` | [cppreference](https://en.cppreference.com/w/cpp/chrono/parse) |

**SAE J1939** (partes -21 e -71) e norma paga e nao tem versao publica. O que este projeto
implementa -- decomposicao do identificador de 29 bits, distincao PDU1/PDU2, extracao de SPN
alinhados a byte em little-endian e os marcadores `0xFF`/`0xFE` -- e descrito em qualquer
material introdutorio sobre o protocolo, e a tabela de PGN usada esta em
[ARCHITECTURE.md](ARCHITECTURE.md#decodificacao-j1939).
