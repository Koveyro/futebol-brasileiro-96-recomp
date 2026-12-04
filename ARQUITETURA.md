# Arquitetura do Sistema — Port Nativo Windows de Futebol Brasileiro '96

## 1. Visão Geral da Arquitetura

O projeto adota a arquitetura de **Recompilação Estática Progressiva com Camada de Compatibilidade de Hardware SNES** (mesmo paradigma técnico consagrado por *N64Recomp* e *SNESRecomp*), dividida em quatro camadas desacopladas:

```mermaid
flowchart TD
    ROM["ROM Original do Usuário (BYOR)\nFutebol Brasileiro 96.smc"] --> RECOMP["1. Recompilador Estático 65816 -> C17\ntools/recompiler/fb96_recomp.py"]
    RECOMP --> GENC["2. Código C Nativo Gerado (x64)\nbuild/generated/fb96_recomp_generated.c"]
    GENC --> RUNTIME["3. Runtime & Validador Lockstep\nsrc/recomp_runtime.c"]
    ROM --> LOADER["Normalizador de Cabeçalho TEG em RAM\n(Sem alterar arquivo original)"]
    LOADER --> HWLAYER["4. Camada de Hardware SNES (PPU / SPC700 / DSP / DMA)\nLakeSnes MIT Hardware Backend"]
    RUNTIME <--> HWLAYER
    HWLAYER --> SDL3["5. Plataforma Nativa Windows x64 (SDL3)\nVídeo 60Hz, Áudio 32040Hz, Gamepads 1P-2P, UI & P2P Serverless Rollback Netcode"]
```

---

## 2. Decisões Tecnológicas e Justificativa (Fase 2)

### Avaliação do Ecossistema `SNESRecomp`
Investigamos diretamente o código-fonte das duas vertentes existentes de `SNESRecomp`:

1. **`RetroPortingToolKit/snesrecomp`:**
   - **Prós:** Analisador estático maduro com rastreamento abstrato de `(M, X)` e pilha `PHP/PLP`.
   - **Limitações Críticas Encontradas:** Licenciado sob **PolyForm Noncommercial License 1.0.0** (restritiva) e contém shaders GPL-3/LGPL-2.1; além disso, `probe_rom.py` interpreta incorretamente `Futebol Brasileiro 96.smc` devido ao cabeçalho `$00:FFC0–$00:FFDF` zerado e `0x5C` em `$00:FFD8`.
2. **`sp00nznet/snesrecomp` + `LakeSnes`:**
   - **Prós:** Licenciado sob **MIT License**; isola PPU scanline-accurate, áudio SPC700/BRR real, DMA/HDMA de 8 canais e expõe o gancho `g_cpuRecompHook(Cpu*)` para substituição progressiva e validação *lockstep* função a função.
   - **Limitações Encontradas e Corrigidas:** Usava SDL2 (nosso projeto exige **SDL3**) e continha *Undefined Behavior* (`0x400 << 0x5C`) em `snes_other.c` ao ler `$00:FFD8` desta ROM específica.

### Stack Definitiva Escolhida
- **Recompilador Estático Próprio (`tools/recompiler/fb96_recomp.py`):** Analisador de fluxo de controle (CFG) + interpretação abstrata `(M, X, p_stack)` em Python 3, gerando funções C17 nativas limpas e auditáveis sem restrições de licença PolyForm.
- **Camada de Compatibilidade de Hardware (`third_party/LakeSnes`, MIT):** Fornece PPU, SPC700/DSP (áudio BRR autêntico), DMA/HDMA e WRAM, enquanto o código 65816 é progressivamente migrado para C nativo até eliminar o despacho interpretado residual.
- **Runtime e Plataforma Windows x64 (`src/main_sdl3.c`, C17/C++20 + SDL3 3.4.20):** Renderização acelerada por GPU, `SDL_AudioStream` em `32.040 Hz` estéreo, suporte nativo a múltiplos controles XInput/HID via `SDL_Gamepad` e modo `--headless` determinístico.
- **Build System:** `CMake 4.5+` + `Ninja 1.13+` + compilador x86_64 (`GCC 16.2 MinGW-w64` ou `MSVC`).

---

## 3. Estado Final da Migração e Camadas Nativas (Etapas 1 a 6 Concluídas — v1.0.0)

1. **Kernel, Vetores, Loop Principal, I/O, DMA/HDMA, OAM e Áudio SPC700 (Concluído):** Vetores `$00:FF97/$FF9B`, inicialização `$80:8002`, loop principal `$80:80D4` (com cessão exata em fronteira de quadro `FB96_I_MAIN`) e rotinas gráficas/sonoras do banco `$80` rodando em C17 nativo.
2. **Todos os 10 Bancos Executáveis Reais da ROM Integrados (`$80, $83, $84, $85, $86, $8A, $8B, $8C, $98, $A4`):** **`2.025` funções (`98.656` instruções 65816)** recompiladas em 16 partes C (`build/generated/fb96_gen_part_00..15.c`), atingindo **`99,71%` de cobertura total de CPU** e **`99,36%` na lógica ativa de jogo** com **`0` falhas em mais de `17.000` verificações lockstep** e equivalência exata `16.16` dos 22 atletas em partida.
3. **Camada Desktop Nativa Windows 10/11 x64 (`src/app/`):** Executável `WIN32` (`fb96_port.exe`), renderizador TrueType GDI+SDL3 com estética anos 90, persistência JSON em `%APPDATA%`, logs rotativos, atualizador HTTPS e instalador Win32 standalone (`dist/FutebolBrasileiro96_Setup_x64.exe` + pasta portátil `dist/FutebolBrasileiro96_Portable_x64/`).
4. **Camada Multiplayer Online 1v1 P2P Serverless (`src/net/netplay_p2p.c`):** Conexão direta entre jogadores via Token Base32 (`FB96-1-...` com STUN RFC 5389 + *UDP Hole Punching*) e descoberta automática de salas via broadcast UDP (`27961`), sincronizada por **Rollback Netcode Determinístico** sem depender de nenhum servidor externo ou AWS.
