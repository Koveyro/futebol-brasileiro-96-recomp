# Status da Recompilação — Futebol Brasileiro '96

## 1. Resumo Quantitativo Atual (Etapa 5 Concluída — Fases 1 a 7)

- **Funções 65816 Recompiladas Estaticamente para C17:** **`2.025` funções ativas** (**`98.656` instruções 65816** distribuídas em 16 unidades de tradução `build/generated/fb96_gen_part_00.c` .. `fb96_gen_part_15.c` + manifesto `fb96_gen_manifest.c`).
- **Raízes Falhas na Análise Estática (`failed_roots`):** **`0`** (100% das raízes rastreadas em `1P vs CPU` e `1P vs 2P` são compiladas com sucesso).
- **Cobertura Real de Instruções Executadas Nativamente em C:**
  - **Cobertura Total de CPU:** **`99,71%`**.
  - **Cobertura da Lógica Ativa de Jogo (excluindo o loop ocioso PRNG `$80:80D4`):** **`99,36%`**.
- **Validação Lockstep Bit-a-Bit por Sub-rotina (CPU + 128 KB WRAM + 64 KB VRAM + 512 B CGRAM + 544 B OAM):**
  - Boot + Menus + Modo Escenario: **`6.328 / 6.328` aprovadas (`Failed = 0`)**.
  - Partida Estendida em Campo (`1P vs CPU`): **`7.067 / 7.067` aprovadas (`Failed = 0`)**.
  - Suíte `full_match_regression` (`fb96_regression.exe`): **`1.619 / 1.619` aprovadas (`Failed = 0`)**, além de **`22 / 22` atletas com coordenadas `16.16` idênticas bit-a-bit à referência SNES**.
  - Suíte `local_2p_multiplayer_tests` (`fb96_local2p_tests.exe`): **`1.335 / 1.335` aprovadas (`Failed = 0`)** em partida `1P vs 2P`.
- **Suítes Automatizadas `CTest` (`5 / 5` aprovadas — `100%`):**
  - `pure_recomp_unit_tests` (`build/fb96_tests.exe`): **`9 / 9` aprovados** (`0` ciclos de interpretador).
  - `desktop_app_module_tests` (`build/fb96_app_tests.exe`): **`3 / 3` aprovados**.
  - `full_match_regression` (`build/fb96_regression.exe`): **`8 / 8` aprovados**.
  - `local_2p_multiplayer_tests` (`build/fb96_local2p_tests.exe`): **`5 / 5` aprovados**.
  - `serverless_p2p_netplay_tests` (`build/fb96_p2p_tests.exe`): **`5 / 5` aprovados** (`31` rollbacks executados, `0` desyncs, `128 KB` WRAM idênticos).

---

## 2. Bancos de Código Cobertos (`10 / 10` Bancos Executáveis da ROM)

Todos os 10 bancos executáveis de *Futebol Brasileiro '96* estão integrados na recompilação nativa C17:

| Banco | Subsistema Principal | Status |
|---|---|---|
| `$80` (`$00`) | Vetores NMI/IRQ (`$FF9B/$FF97`), Reset/Loop Principal (`$8002/$80D4`), PPU/DMA/HDMA, Metasprites OAM (`$947E/$957B`), Ordenação Y-Depth (`$9B04`), Projeção Isométrica (`$DCA9/$DCBD`), Controles 1P–4P (`$8604`), LZ e SPC700 (`$BE95/$C14F/$C24D`) | **Recompilado & Validado Lockstep** |
| `$83` | Menus de 8 Modos, Seleção dos 36 Clubes/Escudos, Substituições (`CAMBIOS`) e Passo Mestre da Física 3D/Colisão da Bola (`$8737` -> `$8798`, `$9D26`) | **Recompilado & Validado Lockstep** |
| `$84` | Iteradores dos 22 Jogadores (`$8288`, `$82D5`), Cursores `1P–4P` (`$8000`) e Animações de Atletas (`$8544`) | **Recompilado & Validado Lockstep** |
| `$85` | Escalonador da Partida (`$800C`, `$8354`), IA de Linha/Goleiro (`$EC15`, `$F0E3`), Posse, Passes e Chutes (`$F8B9`, `$FA91`, `$EECE`, `$F00A`) | **Recompilado & Validado Lockstep** |
| `$86` | Regras de Jogo, Gols e Placar (`$D98C`, `$DA83`, `$DB41`), Faltas, Cartões e Cortes de Câmera (`$D464`, `$D679`, `$D7FA`) | **Recompilado & Validado Lockstep** |
| `$8A` | Formações Táticas (`4-4-2`, `4-3-3`, etc.), Marcação e Estratégia (`$8200–$A40B`) | **Recompilado & Validado Lockstep** |
| `$8B` | Campeonato Brasileiro, Copa do Brasil, Chave e Estatísticas/Resultados (`$80A1–$D919`) | **Recompilado & Validado Lockstep** |
| `$8C` | Opções de Regras (`$ABB5`), Pênaltis e Treinamento (`$8000–$AE8B`) | **Recompilado & Validado Lockstep** |
| `$98` | Modo `ESCENARIO` (12 Cenários Brasileiros) e Setup de Campo/Árbitros (`$F24C`, `$FB34`) | **Recompilado & Validado Lockstep** |
| `$A4` | Geometria do Estádio/Traves (`$E0B3`), Cronômetro (`$9231`, `$9281`, `$9401`), HUD/Radar (`$9A7A`, `$D4A3`) e Replay | **Recompilado & Validado Lockstep** |

---

## 3. Avanços Técnicos Implementados na Etapa 3

1. **Propagação Inter-procedural `M/X` em Dois Estágios (`tools/recompiler/fb96_recomp.py`):** Tenta primeiro compilar cada função sem assumir preservação de `M/X` após chamadas indiretas/ambíguas (`assume_unknown_calls=False`), eliminando guardas `mx_check` desnecessárias quando o código subsequente executa `REP`/`SEP` ou não lê operandos imediatos dependentes de largura.
2. **Rastreamento Automático de Trampolins `RTS`/`RTL` (`src/recomp_runtime.c`):** Identifica despachos indiretos via empilhamento + `RTS` (`0x60`) / `RTL` (`0x6B`) distinguindo-os de retornos normais de `JSR`/`JSL`.
3. **Execução Nativa Cedente do Loop Principal (`FB96_I_MAIN` em `$80:80D4`):** Executa nativamente em C até mesmo o loop principal de entropia PRNG (`$0078`) cedendo de forma exata nas transições de `inVblank`, `frames` e interrupções pendentes para manter compatibilidade total com o loop de quadro SDL3 a 60 Hz e determinismo de savestate.
