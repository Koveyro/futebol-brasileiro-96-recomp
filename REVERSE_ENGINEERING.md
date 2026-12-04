# Engenharia Reversa e Mapeamento Completo de Subsistemas — Futebol Brasileiro '96

Este documento registra exclusivamente endereços de memória, rotinas 65816, fórmulas matemáticas, tabelas e estruturas **comprovados diretamente no binário** `Futebol Brasileiro 96.smc` (`SHA-256: 1ba757806c40daa996e93649e6e25f0e8b772566713771ece132620986521c7a`, base Konami `SHVC-A4AW-JPN` localizada pelo grupo Twin Eagles Group).

---

## 1. Arquitetura de Bancos Reais da ROM (`LoROM + FastROM 3.58 MHz`)

A auditoria estática de todos os `64` bancos LoROM (`$80–$BF`, `32 KB` por banco) comprovou a separação exata entre código executável 65816 e bancos de dados/recursos:

| Bancos | Natureza | Conteúdo Comprovado |
|---|---|---|
| **`$80`** (`$00`) | **Código (Kernel)** | Boot/Reset (`$80:8000`), vetores nativos (`$00:FF97` IRQ, `$00:FF9B` NMI), pipeline NMI (`$80:80E0`), DMA/HDMA (`$80:81B3`, `$80:8D5E`, `$80:8EB3`), desempacotador de metasprites OAM (`$80:947E`), construtor OAM via `TCS` (`$80:957B`), ordenação Y-depth (`$80:9B04`), projeção isométrica (`$80:DCA9`/`$80:DCBD`), controles 1P–4P (`$80:8604`, `$80:C7C3`, `$80:C88C`), descompressor LZ (`$80:B527`) e comunicação SPC700 (`$80:BE95`, `$80:C14F`, `$80:C24D`). |
| **`$81–$82`** | **Dados / Tabelas** | Banco padrão de dados (`DBR = $81` carregado via `PEA $8100; PLB` no Reset), textos de interface, tabelas de clubes, elencos dos 36 times (`720` slots de atletas) e ponteiros de entidades (`$82:F7B0–$82:F7F8`). |
| **`$83`** | **Código (Menus & Física de Bola)** | Telas de menus, seleção dos 36 clubes e escudos (`$83:BA58–$83:F7C3`), substituições (`CAMBIOS`) e o passo mestre de física 3D e colisão da bola (`$83:8737` -> `$83:8798`, `$83:9D26`). |
| **`$84`** | **Código (Atletas & Cursores)** | Iteradores dos 22 jogadores em campo (`$84:8288` para Time 1 `$0500–$0F00`, `$84:82D5` para Time 2 `$1000–$1A00`), cursores `1P–4P` (`$84:8000`) e máquinas de animação/ação de atletas (`$84:8544`). |
| **`$85`** | **Código (Motor Central de Partida)** | Escalonador de partida (`$85:800C`, `$85:8354`), IA de linha e goleiros (`$85:EC15`, `$85:F0E3`), posse de bola, passes, chutes (`$85:F8B9`, `$85:FA91`, `$85:EECE`, `$85:F00A`) e inicialização de regras (`$85:A3FB`, `$85:A534`). |
| **`$86`** | **Código (Regras, Gols, Faltas e Câmera)** | Detecção de gol e atualização de placar (`$86:D98C`, `$86:DA83`, `$86:DB41`), faltas, cartões, tiros livres e cortes de cena (`$86:D464`, `$86:D679`, `$86:D7FA`). |
| **`$8A`** | **Código (Formações e Tática)** | Posicionamento tático (`4-4-2`, `4-3-3`, etc.), marcação e estratégia de equipe (`$8A:8200`, `$8A:9800–$8A:A40B`). |
| **`$8B`** | **Código (Campeonato, Copa e Resultados)** | Tabelas do Campeonato Brasileiro, chaveamento da Copa do Brasil, estatísticas pós-jogo e placar agregado (`$8B:80A1–$8B:D919`). |
| **`$8C`** | **Código (Opções e Pênaltis)** | Configuração de regras (`$8C:ABB5` — faltas `$1E50`, impedimento `$1E4A`), modo Pênaltis e Treinamento (`$8C:8000–$8C:AE8B`). |
| **`$98`** | **Código (Cenários e Setup de Entidades)** | Modo `ESCENARIO` (12 cenários do futebol brasileiro/sul-americano) e rotina de preparação das entidades em campo (`$98:F24C`, `$98:FB34`). |
| **`$A4`** | **Código (Geometria do Estádio, Cronômetro, HUD e Replay)** | Cálculo das linhas do gramado e traves (`$A4:E0B3`), cronômetro da partida (`$A4:9231`, `$A4:9281`, `$A4:9401`), HUD/radar (`$A4:9A7A`, `$A4:D4A3`) e sistema de Replay. |
| **`$87–$97, $99–$A3, $A5–$AE`** | **Gráficos / Tilemaps** | Sprites compactados (Konami LZ) de atletas, uniformes, escudos dos 36 clubes, estádios, fontes e animações. |
| **`$AF–$BF`** | **Áudio SPC700 / BRR** | Driver sonoro SPC700, sequências musicais e `136` amostras BRR (incluindo narração em português/espanhol: *"Gol!"*, *"Escanteio"*, *"Tiro livre"*, apitos e torcida). |

---

## 2. Mapa Detalhado da Memória WRAM (`128 KB`: `$7E:0000–$7F:FFFF`)

### 2.1 Página Zero e Variáveis Globais do Kernel (`$00:0000–$00:03FF`)

| Endereço | Tamanho | Função Comprovada |
|---|---|---|
| `$0000–$000F` | 16 B | Registradores temporários de trabalho e ponteiros indiretos (`JMP ($0000)` em `$80:8469`). |
| `$0010–$0017` | 8 B | Leitura bruta serial das portas de controle 1P–4P (`$80:C7C3` / Multitap `$80:C88C`). |
| `$0020–$0027` | 8 B | Máscara de botões **segurados** (16 bits por jogador: 1P em `$0020`, 2P em `$0022`, 3P em `$0024`, 4P em `$0026`). |
| `$0028–$002F` | 8 B | Máscara de **borda de subida** / botões recém-pressionados no quadro (`$80:8604`). |
| `$0032` | 2 B | Índice do estado primário na tabela mestre `$80:846C` (`0..9`). |
| `$0034, $0036` | 4 B | Subestados da máquina de telas/transições. |
| `$003A` | 2 B | Contador global de quadros lógicos (incrementado em `$80:844E`). |
| `$003C` | 2 B | Flag anti-reentrância do NMI (*lag frame guard* em `$80:80E0`). |
| `$004C–$004F` | 4 B | Índices de leitura/escrita da fila assíncrona de comandos SPC700 (`$80:BE95`). |
| `$0078` | 2 B | Semente PRNG acumulada continuamente pelo loop ocioso `$80:80D4` (`ADC $3A`) e consumida pela IA (`$85:EC15`, `$85:F0E3`). |
| `$0086` | 2 B | Índice do estádio selecionado (lido por `$A4:E0B3`). |
| `$0098, $009A` | 4 B | Posição X (`$0098`) e Y (`$009A`) da câmera isométrica do campo (usadas em `$80:DCA9`). |
| `$00C8` | 2 B | Ponteiro `DP` (`$0500–$1A00`) do atleta que detém atualmente a posse da bola (`0` = bola livre). |
| `$00F8` | 2 B | União (`OR`) dos botões recém-pressionados de todos os controles ativos. |
| `$0100–$01DE` | 223 B | **Pilha de Hardware da CPU 65816** (inicializada em `SP = $01AF`, crescendo para baixo). |
| `$01E0–$03DF` | 512 B | **Low OAM Shadow Buffer** (128 sprites × 4 bytes, preenchido via `TCS` em `$80:957B` e transferido via DMA em `$80:81B3`). |
| `$03E0–$03FF` | 32 B | **High OAM Shadow Buffer** (bit 9 de X e flag de tamanho para os 128 sprites). |

### 2.2 Arquitetura de Páginas Duplas das Entidades de Partida (`$0400–$1AFF`)

Uma descoberta central da engenharia reversa é que o motor da Konami divide cada página de `256` bytes (`$0400` até `$1AFF`) em duas metades usando realocação `TCD`:
- **`DP+$00..DP+$9F` (`160` bytes):** Estrutura física 3D da entidade ativa (`$0400` = **Bola**; `$0500–$0F00` = **11 Jogadores do Time 1**, onde `$0500` é o Goleiro; `$1000–$1A00` = **11 Jogadores do Time 2**, onde `$1000` é o Goleiro).
- **`DP+$A0..DP+$FF` (`96` bytes):** Estruturas auxiliares de cursores, times, geometria do gramado, câmera, tarefas e relógio!

#### Campos Internos de Cada Entidade (`DP = $0400` Bola e `DP = $0500..$1A00` Atletas)
Comprovados pelas rotinas `$83:8737`, `$80:DCA9`, `$80:9B04`, `$85:FA91` e `$98:F24C`:
- **`DP+$06` (fração 16-bit) / `DP+$08` (inteiro 16-bit):** Coordenada 3D **X** no campo em ponto-fixo `16.16`.
- **`DP+$0A` (fração 16-bit) / `DP+$0C` (inteiro 16-bit):** Coordenada 3D **Y** (profundidade lateral) em ponto-fixo `16.16`.
- **`DP+$0E` (fração 16-bit) / `DP+$10` (inteiro 16-bit):** Coordenada 3D **Z** (altura vertical acima do gramado) em ponto-fixo `16.16`.
- **`DP+$12` (16-bit):** Chave de profundidade para ordenação de desenho (*Painter's Algorithm* em `$80:9B04` -> `$1DA0`).
- **`DP+$1E` (16-bit):** Flag de visibilidade/ocultação da entidade (`0` = visível em `$80:9B04`).
- **`DP+$2A` / `DP+$2C` (16-bit):** Coordenadas projetadas de tela (`ScreenX`, `ScreenY_base`) calculadas por `$80:DCA9`:
  $$\text{ScreenY}_{\text{base}} = \text{CamY}\;(\$009A) + Y\;(\text{DP}+\$0C)$$
  $$\text{ScreenX} = \text{CamX}\;(\$0098) + X\;(\text{DP}+\$08) - \text{ScreenY}_{\text{base}}$$
- **`DP+$6C / +$6D`:** Flags de estado/ação do goleiro e posse (`$056C` / `$106C` limpos em `$85:F8E9` ao chutar/passar).

#### Estruturas Globais Alojadas nas Metades Superiores (`$xxA0..$xxFF`) e `$1B00–$1FFF`
- **`$04A0, $05A0, $06A0, $07A0`:** Indicadores/cursores de controle na cabeça dos atletas (`1P–4P`, processados em `$84:8000`).
- **`$0DA0` / `$0DA2` / `$0DE2`:** ID do Clube P1 (`0..35`), **Placar de Gols P1** (`$0DA2`) e nível do goleiro P1 (`$0DE2`).
- **`$0EA0` / `$0EA2` / `$0EE2`:** ID do Clube P2/CPU (`0..35`), **Placar de Gols P2** (`$0EA2`) e nível do goleiro P2 (`$0EE2`).
- **`$11E0–$11E6`:** Estado de fase da partida (`$11E0`) e configuração de controles 1P/2P/CPU/Multitap (`$11E6`).
- **`$12A0`:** Ponteiro `DP` do último atleta que tocou/passou a bola (salvo em `$85:F905`).
- **`$12A2–$12F2`:** Geometria física do estádio calculada por `$A4:E0B3` a partir das tabelas ROM `$A4:EC47` / `$A4:EC49`: comprimento total `$12A2` (ex.: `1856`), semi-comprimento `$12F2` (`928`), largura total `$12A4` (ex.: `640`), semi-largura `$12D8` (`320`), limites da área e traves (`$12C6–$12CC`). A origem `(0, 0)` do mundo 3D fica exatamente na marca central de saída de bola (`X ∈ [-$12F2, +$12F2]`, `Y ∈ [-$12D8, +$12D8]`).
- **`$13A0–$13F0`:** Sombras de scroll `BG1` (`$13A0/$13B0`), `BG2` (`$13C0/$13D0` + subpixel de clima `$13BE/$13CE` em `$80:8319`) e `BG3` HUD (`$13E0/$13F0`).
- **`$1400–$14FF`:** Tabela de corrotinas/tarefas ativas despachadas por `$80:B3FA` (`JML [$142C]`).
- **`$16D0–$16D7`:** **Cronômetro da Partida** — segundos (`$16D0`), minutos (`$16D2`) e sub-quadros (`$16D4`), atualizados por `$A4:9231`, `$A4:9281` e `$A4:9401`.
- **`$19E0–$19EA`:** Posição 3D `(X, Y, Z)` da bola no quadro anterior (salva por `$83:8737` para teste contínuo de cruzamento da linha do gol e colisão com traves).
- **`$1BF0, $1C20, $1C50`:** Estruturas do Árbitro principal e dos dois Bandeirinhas (`48` bytes cada, inicializadas em `$98:F26D`).
- **`$1D00–$1D36` & `$7E:E680`:** Estado do driver de áudio e fila circular de comandos/narração SPC700.
- **`$1D40–$1DFF`:** Tabela ordenada de ponteiros `DP` (`$1D40`) e chaves Y-depth (`$1DA0`) gerada a cada quadro por `$80:9B04`.
- **`$1E00–$1EE6`:** Descritores HDMA (`$1E00`), regras ativas — **Impedimento** (`$1E4A`), **Clima** (`$1E4C`), **Faltas** (`$1E50`), **Cartões** (`$1E52`), **Juiz** (`$1E58`) — e sombras de registradores PPU (`$1EA0` brilho, `$1EA4–$1EE6`).

---

## 3. Resumo dos 18 Subsistemas Exigidos na Fase 3

1. **Inicialização (`$00:FF90` -> `$80:8000`):** Transição `CLC; XCE`, limpeza `MVN` de WRAM, setup PPU (`$80:8640`), limpeza de VRAM (`$80:9FEE`), bypass de região (`$80:83DD`), upload do driver SPC700 (`$80:C33A`, `$80:BEEC`) e entrada no loop ocioso `$80:80D4`.
2. **Sistema de Menus (`$80:844C` + Banco `$83`):** Tabela de 10 estados em `$80:846C` despachando introdução, tela título e os 8 modos principais (`ABRE JOGO`, `CAMPEONATO`, `COPA DO BRASIL`, `CHAVE`, `ESCENARIO`, `PENALES`, `TREINAMENT`, `OPCOES`).
3. **Seleção de Times (`$83:BA58–$83:D0F2`, `$80:CAAF`):** Paginação `TIMES DO BRASIL` via botões `L`/`R`, gravação dos clubes em `$0DA0`/`$0EA0`, descompressão de escudos e foto perfilada do elenco.
4. **Seleção de Jogadores (`CAMBIOS`, `$83:D664–$83:DF92`):** Leitura das 20 fichas por clube no Banco `$81/$82`, exibição das 9 barras de atributos (`VELOCIDADE`, `PIQUE`, `PATEO`, `EXPERIENCIA`, `BALANCO`, `INTELIGENCIA`, `SALTO`, `DRIBBLE`, `FORCA`), condição moral e substituições.
5. **Formação e Posicionamento (`$8A:8200–$8A:A40B`):** Matrizes táticas (`4-4-2`, `4-3-3`, `3-5-2`, etc.) definindo coordenadas-alvo de cada camisa (`2..11`) conforme a zona da bola.
6. **Movimentação dos Jogadores (`$84:8288`, `$84:82D5`, `$85:FA91`):** Integração `16.16` de velocidade modulada pelos atributos de `VELOCIDADE`/`PIQUE` e estado de corrida (*dash*, botão `Y`), convertendo ângulos discretos via tabela trigonométrica `$85:9623`.
7. **Movimentação da Bola (`$83:8737` -> `$83:8798`):** Integração 3D `(X, Y, Z)` em ponto-fixo `16.16` com gravidade vertical, atrito do gramado (alterado por clima `BOM`/`CHUVA`/`NEVE` em `$1E4C`), curva (*efeito*) e amortecimento de quique.
8. **Física e Colisões (`$83:9D26`, `$85:EECE`, `$A4:E0B3`):** Teste de segmento entre `($19E0..$19EA)` e `($0408..$0410)` contra linhas laterais/fundo (`$12A2`, `$12A4`), traves/travessão (`$12C6–$12CC`) e raios cilíndricos dos 22 atletas.
9. **Inteligência Artificial (`$85:EC15`, `$85:F0E3`, `$8A:9800`):** Tomada de decisão de marcação, cobertura, linha de impedimento, reação do goleiro (`$0DE2`/`$0EE2`) e escolha entre passe/drible/chute alimentada por `$0078`.
10. **Sistema de Passes (`$85:F8B9`, `$85:F00A`):** Cálculo de receptor na direção do D-Pad, transferência de `$00C8` -> `$12A0` e impulso rasteiro (`B`) ou lançamento/passe em profundidade (`X`/`A`).
11. **Chutes e Cobranças (`$85:F617`, `$85:F9CE`, `$8C:A869`):** Barra/tempo de carga do chute (`A`), cálculo de elevação `VZ` e efeito lateral, além das máquinas de tiro de meta, escanteio, lateral, falta com barreira e pênaltis.
12. **Faltas e Regras (`$86:D464`, `$86:D679`, `$8C:ABB5`):** Verificação de carrinho sem bola (falta `$1E50`, cartão amarelo/vermelho `$1E52` e atuação do juiz `$1BF0`/`$1E58`) e checagem do penúltimo defensor no momento do passe para impedimento (`$1E4A`).
13. **Cronômetro (`$A4:9231`, `$A4:9281`, `$A4:9401`):** Contagem em `$16D0–$16D7` ajustada pela duração configurada nas opções, acréscimos e encerramento de 1º/2º tempo.
14. **Placar (`$86:D98C`, `$86:DA83`, `$8B:B344`):** Incremento de `$0DA2` (Time 1) e `$0EA2` (Time 2) ao cruzar o plano do gol abaixo do travessão, disparo da animação de comemoração e placar de pênaltis.
15. **Animações e Metasprites (`$80:947E`, `$80:957B`, `$80:9B04`, `$84:8544`):** Seleção de quadros por direção/ação, ordenação Y-depth em `$1D40`, desempacotamento de metasprites (com idioma de instruções sobrepostas `0xCF` em `$80:947E`) e escrita OAM via `TCS`.
16. **Efeitos Sonoros (`$80:BE95`, `$80:C14F`):** Enfileiramento em `$7E:E680` de chutes, trave, apito, torcida e amostras BRR de locução esportiva via porta `$2140`.
17. **Música (`$80:BEEC`, `$80:C24D`, `$80:C33A`):** Transferência de blocos de sequência e bancos de instrumentos para a RAM de 64 KB do SPC700 nos temas de abertura, menus, intervalo e encerramento.
18. **Sistema de Controle (`$80:C7C3`, `$80:8604`, `$80:C88C`):** Suporte nativo a 1P, 2P e Multitap (até 4 jogadores) com separação entre estado contínuo (`$0020–$0027`) e gatilho de 1 quadro (`$0028–$002F`).

---

## 4. Desafios de Recompilação Estática Superados

1. **Realocação Dinâmica de `DP` (`TCD`):** Acessos a `$2100` (PPU), `$4300` (DMA), `$0400–$1A00` (bola e 22 atletas) e `$1D00` (APU) são roteados integralmente pelo barramento do Banco `$00` (`fb96_rd_b0`/`fb96_wr_b0`).
2. **Separação Pilha CPU (`$0100–$01DE`) vs Sombra OAM (`$01E0–$03FF`):** Isolamento via `FB96_IS_CPU_STACK(sp)` durante o uso de `TCS` em `$80:957B`.
3. **Corrotinas e Saltos Indiretos (`fb96_call_sub` vs `fb96_tail_jump`):** Preservação das tarefas despachadas por `$80:B3FA` e `$85:800C`, além de rastreamento automático de trampolins `RTS`/`RTL`.
4. **Instruções 65816 Sobrepostas (*Byte-Skip Idiom* em `$80:947E`):** Detecção automática `explicit_next` emitindo `goto L_xxxx;` quando `addr + size` diverge da instrução seguinte ordenada.
5. **Análise Inter-procedural `M/X` em Dois Estágios + Loop Principal Nativo (`$80:80D4`):** Eliminação de guardas desnecessárias pós-chamada quando o chamador não depende de imediatos antes de `REP`/`SEP`, e execução nativa cedente em fronteira de VBlank para o loop principal de entropia PRNG.
