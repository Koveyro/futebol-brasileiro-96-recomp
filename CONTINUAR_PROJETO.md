# Guia de Continuidade e Estado Final do Projeto (`v1.1.2`)

Todas as **6 Etapas (Fases 1 a 11)** do port nativo Windows x64 de *Futebol Brasileiro '96* foram **100% concluídas, validadas e documentadas**, incluindo:
- **`v1.1.0` — Travessia Automática de CGNAT entre Cidades** (`src/net/p2p_signaling.c` + `src/net/netplay_p2p.c`): Código Curto `FB96-XXXXXXXX`, *UDP Hole Punching* simultâneo automático com 1 único código/token e *Fallback* transparente de Túnel TCP `TCP_NODELAY` quando a operadora bloqueia UDP.
- **`v1.1.1` — Vitória por W.O. Instantânea e Retorno Direto à Sala de Lobby**: Quando qualquer jogador abandona uma partida online (pelo menu `ESC`, fechando a janela `X` / `Alt+F4` ou por queda de conexão), a partida encerra imediatamente para quem ficou com tela **`VITÓRIA POR W.O. — <Adversário> SAIU DA PARTIDA!`** (e **`DERROTA POR ABANDONO (W.O.)`** para quem abandonou), mantendo o socket/túnel ativo para voltar direto à **mesma Sala de Lobby 1v1** ao confirmar (`ENTER` / clique).
- **`v1.1.2` — Correção do Placar Real (`$0DA2`/`$0EA2`), Reconexão com o Mesmo Token e Descoberta/UI do Lobby**:
  1. Corrigida leitura do placar na WRAM de `$0DA4/$0EA4` (que eram flags de controle `0x8003` / `133`) para os endereços reais de gols `$0DA2/$0EA2` somente após a partida entrar em campo (`$12A2 == 1856`); saídas na seleção de clubes exibem `SAÍDA ANTES DO APITO INICIAL — VITÓRIA POR W.O. (3 x 0 OFICIAL)`.
  2. Corrigida preservação de `room_token` no Convidado (para o botão de copiar Token do Lobby e lista de Recentes nunca copiarem o token interno do Convidado por cima do Token da Sala do Host), adicionado *refresh* STUN a cada `12s` e *watchdog* de `6s` no Lobby para liberar a vaga e manter o CGNAT aberto para reconexão com o mesmo Token.
  3. Adicionado broadcast direcionado de sub-rede `/24` (`192.168.x.255`) para descoberta automática no Windows 11 com placas VirtualBox/Hyper-V e filtro de entradas vazias na lista de Salas/Recentes.

---

## 1. Resumo Completo do Que Está Pronto e Validado

1. **ROM Original Intacta (BYOR):**
   - `Futebol Brasileiro 96.smc` (`2.097.152` bytes, `SHA-256: 1ba757806c40daa996e93649e6e25f0e8b772566713771ece132620986521c7a`) preservada sem modificação; `0` bytes de ROM são incluídos nos pacotes de `dist/`.
2. **Recompilação Estática 65816 -> C17 (`tools/recompiler/fb96_recomp.py` + `src/recomp_runtime.c`):**
   - **`2.025` funções (`98.656` instruções 65816)** recompiladas em 16 unidades C17 (`build/generated/fb96_gen_part_00..15.c`), cobrindo os 10 bancos executáveis reais da ROM (`$80, $83–$86, $8A–$8C, $98, $A4`).
   - **`99,71%` de cobertura total de CPU** e **`99,36%` de cobertura de lógica ativa**, com **`0` falhas em mais de `17.000` verificações lockstep** e equivalência bit-a-bit `16.16` dos `22/22` atletas.
3. **Aplicativo Desktop Nativo Windows 10/11 x64 (`build/fb96_port.exe` — v1.1.2):**
   - Menu inicial limpo (sem o atalho redundante de clubes 2P local, conforme solicitado):
     - **`JOGAR AGORA`** (fluxo original completo para 1 Jogador, Campeonato, Copa do Brasil, Escenario, Pênaltis, Treinamento e 2 Jogadores Local `[1 VS 2]`),
     - **`MULTIPLAYER ONLINE 1v1 (P2P / TOKEN)`** (Sem Servidor),
     - **`CONFIGURAR CONTROLES (1P / 2P)`** (Teclado duplo + 2 Gamepads + Inversão 1P/2P + Teste ao vivo),
     - **`VIDEO & RESOLUCAO`**, **`AUDIO & VOLUME`**, **`ATUALIZADOR, ROM & LOGS`** e **`SAIR`**.
4. **Multiplayer Online 1v1 P2P Direto — Zero Servidor / Zero AWS (`src/net/netplay_p2p.c`):**
   - Conexão direta entre os jogadores via **Token de Sala (`FB96-1-...`)** com STUN público RFC 5389 gratuito + *UDP Hole Punching* (unilateral e bilateral) ou **Descoberta Automática de Salas de Lobby** em Rede Local / VPN P2P (porta UDP `27961`), verificação automática do SHA-256 da ROM, Lobby com indicador de Ping (ms) e botão **`ESTOU PRONTO!`**, **Rollback Netcode Determinístico** de 60 Hz com HUD de latência e tela pós-jogo.
5. **Distribuição Pronta em `dist/` (Zero ROM / BYOR):**
   - `dist/FutebolBrasileiro96_Setup_x64.exe` — Instalador gráfico Windows x64 com atalhos e desinstalador `unins000.exe`.
   - `dist/FutebolBrasileiro96_Portable_x64/` — Pasta portátil pronta para executar em qualquer PC Windows 10/11 x64 (`fb96_port.exe` + `SDL3.dll` + `README.md` + `LICENCAS.md`).
6. **5/5 Suítes Automatizadas `CTest` Aprovadas (`100%`):**
   - `pure_recomp_unit_tests` (`9/9`), `desktop_app_module_tests` (`3/3`), `full_match_regression` (`8/8`), `local_2p_multiplayer_tests` (`5/5`) e `serverless_p2p_netplay_tests` (`6/6`, incluindo W.O. + Revanche no mesmo Lobby + Travessia CGNAT entre cidades).

---

## 2. Comandos Rápidos para Recompilar ou Rodar os Testes

```powershell
# Na pasta raiz do projeto:
$env:PATH = "$PWD\tools\toolchain\w64devkit\bin;$PWD\tools\toolchain\cmake\bin;$PWD\tools\toolchain\ninja;" + $env:PATH

# Compilar aplicativo v1.1.2, pasta portátil e instalador em dist\
cmake --build build -j 8

# Executar todas as 5 suítes automatizadas CTest
ctest --test-dir build --output-on-failure -V
```
