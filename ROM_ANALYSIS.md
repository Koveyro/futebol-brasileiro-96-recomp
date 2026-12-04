# Análise Técnica da ROM — Futebol Brasileiro '96 (SNES)

## 1. Identificação e Integridade Criptográfica

- **Arquivo original analisado:** `Futebol Brasileiro 96.smc` (mantido 100% intacto; cópia de trabalho isolada em `work/futebol_brasileiro_96_working.sfc`).
- **Tamanho exato:** `2.097.152` bytes (`2,00 MiB` = `16 Mbit` = `64` bancos LoROM de `32 KiB`).
- **Cabeçalho de copiador SMC (512 bytes):** **Ausente** (`2097152 % 1024 == 0`). Apesar da extensão `.smc`, a imagem já está limpa (*de-headered* / formato `.sfc` puro).
- **SHA-256:** `1ba757806c40daa996e93649e6e25f0e8b772566713771ece132620986521c7a`
- **SHA-1:** `4e09a35b9404eee49fe56b86d15e82feb004cd36`
- **MD5:** `61178475a7cbea2d257f25c22e66a911`
- **CRC32:** `65545E88`
- **Soma real de bytes (16-bit):** `0x5BB0` (complemento esperado se cabeçalho fosse padrão: `0xA44F`).

---

## 2. Descoberta Forense sobre a Origem da ROM (`A4AWJP`)

Embora popularmente atribuído na internet como um hack direto da versão norte-americana *International Superstar Soccer Deluxe* (`SHVC-AWJE-USA`), a inspeção binária do cabeçalho estendido em `$00:FFB0` (`PC 0x007FB0`) comprova que **Futebol Brasileiro '96** foi construído sobre a base japonesa **Jikkyou World Soccer 2: Fighting Eleven** (`SHVC-A4AW-JPN`, lançada pela Konami em 22/09/1995):

| Endereço SNES | Offset Arquivo | Bytes Hex | Interpretação Real |
|---|---|---|---|
| `$00:FFB0–$00:FFB1` | `0x007FB0` | `41 34` (`"A4"`) | Maker Code oficial da **Konami** |
| `$00:FFB2–$00:FFB5` | `0x007FB2` | `41 57 4A 50` (`"AWJP"`) | Game Code **Fighting Eleven (Japan)** |
| `$00:FFC0–$00:FFD4` | `0x007FC0` | `21 × 0x00` | Título interno zerado pelo grupo de ROM hacking (Twin Eagles Group / TEG) |
| `$00:FFD5` | `0x007FD5` | `0x00` | *MapMode* zerado (original Konami: `0x30` = **FastROM + LoROM**) |
| `$00:FFD6` | `0x007FD6` | `0x00` | *Cartridge Type* = `0x00` (Somente ROM; **nenhum coprocessador**, **sem SRAM**) |
| `$00:FFD7` | `0x007FD7` | `0x00` | *ROM Size* zerado (real: `0x0B` = `2 MiB`) |
| `$00:FFD8–$00:FFDB` | `0x007FD8` | `5C A4 81 80` | **Código executável 65816 injetado sobre o cabeçalho!** Instrução `JML $8081A4` usada como trampolim para os vetores do modo de emulação (`$00:FFF4`/`$00:FFFE` apontam para `$FFD8`) |
| `$00:FFDC–$00:FFDF` | `0x007FDC` | `00 00 00 00` | Checksum e complemento zerados |

### Impacto Crítico em Recompiladores e Loaders Genéricos
Como `$00:FFD8` (*SRAM Size*) contém o opcode `0x5C` (`92` decimal), parsers ingênuos em C (incluindo `snes_other.c` do `LakeSnes` na linha `header->ramSize = 0x400 << data[location + 0x18]` e `probe_rom.py` do `SNESRecomp`) sofrem **Undefined Behavior de deslocamento de bits (`1024 << 92`)** ou interpretam a ROM como tendo `1 KiB` de tamanho e região `0xA4` inválida. Nosso runtime corrige isso carregando a imagem explicitamente como **LoROM FastROM 2 MiB sem SRAM (NTSC 60 Hz)** em memória, sem alterar o arquivo original nem destruir a instrução `JML $8081A4` em `$00:FFD8`.

---

## 3. Arquitetura de Hardware e Vetores de Interrupção

- **CPU:** Ricoh 5A22 / WDC 65C816 operando a **3,58 MHz (FastROM)** nos espelhos de banco `$80–$BF` (`MEMSEL $420D = 0x01`).
- **Mapeamento de Memória:** **LoROM** (`64` bancos × `32 KiB`, mapeados em `$00–$3F:$8000–$FFFF` e espelhados em FastROM `$80–$BF:$8000–$FFFF`).
- **Coprocessadores:** **Nenhum** (sem DSP-1, SA-1, Super FX, CX4 ou S-DD1).
- **Persistência:** **Sem SRAM** com bateria; utiliza sistema de *Passwords* codificados em memória WRAM.
- **Trava de Região:** Originalmente presente em `$80:83DD`, foi neutralizada na ROM pelo grupo TEG (`AD 3F 21` substituído por `A9 00 EA` + `80 5F` em `$80:83DF–$80:83E8`) para rodar tanto em consoles NTSC quanto PAL-M brasileiros.

### Tabela de Vetores e Trampolins (`$00:FF90–$00:FFFF`)
| Vetor | Endereço no Banco `$00` | Trampolim 65816 | Destino Efetivo (FastROM) |
|---|---|---|---|
| **RESET** (Nativo/Emul) | `$00:FF90` | `18 FB 78 5C 00 80 80` (`CLC; XCE; SEI; JML`) | **`$80:8000`** |
| **NMI (VBlank)** | `$00:FF9B` | `5C E0 80 80` (`JML`) | **`$80:80E0`** |
| **IRQ / BRK / COP** (Nativo) | `$00:FF97` | `5C A4 81 80` (`JML`) | **`$80:81A4`** |
| **IRQ / COP** (Emulação) | `$00:FFD8` | `5C A4 81 80` (`JML`) | **`$80:81A4`** |

---

## 4. Mapa de Bancos da ROM (`$80–$BF`) e Inventário de Recursos

A análise de entropia, densidade de instruções `JSL`/`RTS`/`RTL` e varredura estrutural revelou a seguinte divisão dos `2,00 MiB`:

| Faixa de Bancos (FastROM) | Offset no Arquivo | Função Principal Identificada |
|---|---|---|
| **`$80`** | `0x000000–0x007FFF` | Kernel do motor Konami: Reset, NMI, DMA/HDMA, leitura de 4 controles, máquina de estados, descompressor gráfico e comunicação SPC700 (`$2140–$2143`) |
| **`$81–$86`** | `0x008000–0x037FFF` | Lógica principal de jogo: Menus, seleção de times/escalação (`$83`), física de partida, movimentação de jogadores/bola, IA, árbitro, placar e regras (`$81, $82, $84, $85, $86`) |
| **`$87`** | `0x038000–0x03FFFF` | **Banco de Dados Textuais e Elencos:** 36 clubes × 20 jogadores (`0x03818E`), textos de menus e os 12 desafios do modo Cenário Brasileiro (`0x03EE20–0x03F0D0`) |
| **`$88–$89`** | `0x040000–0x04FFFF` | Tabelas gráficas, cabeças de jogadores em cobrança de pênalti e paletas |
| **`$8A–$8C`** | `0x050000–0x067FFF` | Atributos técnicos/físicos dos 720 jogadores (`0x050200` / `$8A:8200`, 7 bytes/jogador), táticas, formações e rotinas auxiliares de IA/animação |
| **`$8D–$97`** | `0x068000–0x0BFFFF` | Tilemaps e tiles gráficos comprimidos (estádios, gramados, telas de menu, cabelos dos atletas em `$97:CD58`) |
| **`$98–$9A`** | `0x0C0000–0x0D7FFF` | Sprites dinâmicos de partidas: detalhes de uniformes (`$98:C5D4`), números nas camisas (`$98:E5D4`), redes do gol (`$99:9A63`), letras `"GOAL"`, bola (`$9A:8000`), chuva/neve (`$9A:B429`) |
| **`$9B`** | `0x0D8000–0x0DFFFF` | Motor de animações de sprites, quadros OAM e máquina de estados de atletas |
| **`$9C–$AE`** | `0x0E0000–0x177FFF` | Gráficos de estádios, placar grande (`$A2:EB21`), bandeirinhas/juiz (`$A4:8204`), código auxiliar de partida (`$A4`), pênaltis (`$A7–$A8`) e cenas de comemoração |
| **`$AF–$BF`** | `0x178000–0x1FFFFF` | **Subsistema de Áudio SPC700 & Amostras de Voz BRR:** Driver SPC700, sequências musicais e **136 amostras BRR** (`488.961` bytes, incluindo narração localizada em português/espanhol, apito, chute e torcida) |

---

## 5. Inventário Extraído (Local em `work/inventory/`)

1. **`work/inventory/teams_and_rosters.json`:**
   - **36 equipes** completas (`720` registros de atletas; os primeiros `15` atletas de cada equipe — `540` jogadores ativos — foram localizados para clubes brasileiros de 1995/1996 como Cruzeiro, Palmeiras, Botafogo, Flamengo, Fluminense, Corinthians, São Paulo, Santos, Grêmio, Vasco, Portuguesa, Guarani, Juventude, Atlético-MG, Internacional, Paraná, etc., além de potências mundiais da época como Ajax, PSG, Bayern, Juventus, Real Madrid, Barcelona, Boca Juniors, River Plate e Colo-Colo).
   - Codificação de fonte dupla: Fonte Pequena (`'A' = 0x68..0x81`, `'a' = 0x82..0x9B`) e Fonte Alta de Menu (`'A' = 0x0B..0x24`).
2. **`work/inventory/brr_audio_inventory.json`:**
   - **136 cadeias de amostras BRR** válidas mapeadas nos bancos `$AF–$BF` totalizando `488,9 KB` de áudio ADPCM 4-bit do DSP da Sony.
3. **12 Cenários Históricos Brasileiros (`0x03EE20`):**
   - Ex.: *São Paulo 0×2 Palmeiras*, *Flamengo 2×2 Fluminense*, *Botafogo 1×2 Corinthians*, *Santos 0×1 Cruzeiro*, *Vasco 3×3 Portuguesa*, *Palmeiras 4×5 Grêmio*, entre outros.
