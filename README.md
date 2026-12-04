# Futebol Brasileiro '96 — Aplicativo Nativo Recompilado para Windows (x64)

Aplicativo desktop nativo para Windows 10/11 (**x64 + SDL3**, v1.0.0) do clássico **Futebol Brasileiro '96** de Super Nintendo, construído por **recompilação estática 65816 -> C17** (**`2.025` funções / `98.656` instruções 65816 nativas**, alcançando **`99,71%` de cobertura total de CPU** e **`99,36%` de cobertura de lógica ativa**), preservando 100% da física, gráficos, escudos, narração/áudio BRR e jogabilidade originais.

> **Aviso Legal (BYOR — *Bring Your Own ROM*):** Este projeto, sua versão portátil e seu instalador **jamais distribuem** a ROM original, BIOS ou recursos extraídos protegidos por direitos autorais (`0` bytes de ROM incluídos). Cada jogador utiliza sua própria cópia local de `Futebol Brasileiro 96.smc` (`SHA-256: 1ba757806c40daa996e93649e6e25f0e8b772566713771ece132620986521c7a`), selecionada pelo diálogo nativo do Windows na primeira abertura.

---

## Principais Recursos (v1.0.0 — Completo)

- **Executável GUI Nativo Windows x64 (`fb96_port.exe`):** Abre diretamente sem terminal, sem `.bat`, sem Ghidra e sem emulador externo, com ícone próprio e suporte `PerMonitorV2` High-DPI para Windows 10 e 11.
- **Single Player, Multiplayer Local 2P e Multiplayer Online 1v1 P2P (100% Sem Servidor / Zero AWS):**
  - **1 Jogador & 2 Jogadores no Mesmo PC:** Suporte simultâneo a Teclado Duplo e/ou 2 Gamepads USB/Bluetooth/XInput com remapeamento visual completo, inversão rápida `1P <-> 2P` e barra de teste ao vivo.
  - **Multiplayer Online 1v1 P2P Direto (Sem Servidor):** Cada jogador abre seu próprio jogo e se conecta diretamente ao amigo via **Token de Sala (`FB96-1-...`)** copiado com 1 clique (com detecção STUN pública gratuita + *UDP Hole Punching* bidirecional) ou via **Descoberta Automática de Salas de Lobby** em Rede Local / VPN P2P (ZeroTier, Tailscale, Radmin), sincronizado por **Rollback Netcode Determinístico** e verificação de SHA-256 da ROM + checksum FNV-1a de 64 bits a cada 16 quadros (`0` *desyncs*, zero custos de hospedagem).
- **Interface Moderna Inspirada no Futebol Brasileiro dos Anos 90:** Menu inicial limpo (`JOGAR AGORA`, `MULTIPLAYER ONLINE 1v1 (P2P / TOKEN)`, `CONTROLES`, `VÍDEO`, `ÁUDIO`, `ATUALIZADOR & LOGS`), sobreposição de pausa (`ESC`/`F10`), resoluções `960×720` a `1920×1080`, Tela Cheia (`F11`), proporções `4:3 TV`, `8:7 SNES` e `16:9`, *scanlines* CRT e volume/mudo.
- **Distribuição Dupla (`dist/`):**
  - `dist/FutebolBrasileiro96_Setup_x64.exe` — Instalador gráfico Windows x64 com atalhos e desinstalador `unins000.exe`.
  - `dist/FutebolBrasileiro96_Portable_x64/` — Pasta portátil pronta para executar em qualquer PC Windows 10/11 x64.

---

## Documentação Completa

- [ROM_ANALYSIS.md](ROM_ANALYSIS.md) — Hash SHA-256, base `SHVC-A4AW-JPN`, anomalia do cabeçalho TEG e inventário dos 64 bancos.
- [REVERSE_ENGINEERING.md](REVERSE_ENGINEERING.md) — Mapeamento completo dos 18 subsistemas, bola/atletas `16.16`, projeção isométrica e OAM.
- [ARQUITETURA.md](ARQUITETURA.md) — Arquitetura de recompilação nativa, camada de hardware, UI desktop e netplay P2P serverless.
- [RECOMPILATION_STATUS.md](RECOMPILATION_STATUS.md) — Métricas das `2.025` funções nativas (`99,71%` cobertura) e resultados lockstep (`Failed = 0`).
- [MULTIPLAYER.md](MULTIPLAYER.md) — Arquitetura do Multiplayer Local 2P e Online 1v1 P2P Direto (Tokens, Descoberta UDP e Rollback Netcode sem servidor).
- [BUILD.md](BUILD.md) — Compilação do executável, pasta portátil, instalador e testes Windows x64.
- [TESTES.md](TESTES.md) — As 5 suítes automatizadas `CTest` (`100%` aprovadas).
- [LICENCAS.md](LICENCAS.md) — Auditoria de licenças (MIT / zlib) e conformidade estrita BYOR.
- [CONTINUAR_PROJETO.md](CONTINUAR_PROJETO.md) — Guia de estado completo e manutenção futura.
