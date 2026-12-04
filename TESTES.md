# Suíte de Testes e Validação — Futebol Brasileiro '96

Todas as suítes são integradas ao **CTest** e podem ser executadas com um único comando:

```powershell
$env:PATH = "$PWD\tools\toolchain\w64devkit\bin;$PWD\tools\toolchain\cmake\bin;$PWD\tools\toolchain\ninja;" + $env:PATH
ctest --test-dir build --output-on-failure -V
```

---

## 1. Suíte 1 — Testes Unitários Puros de Código Recompilado (`build/fb96_tests.exe`)

Executa funções C17 geradas por `fb96_recomp.py` sobre um barramento simulado isolado (`MockBus`), **com zero ciclos do interpretador 65816** (`9/9` aprovados em `0,01s`):

1. **`fb96_fn_808604`:** Decodificação de controles 1P–4P, borda de subida (`$0028–$002F`), união `$00F8` e filtro de assinatura periférica.
2. **`fb96_fn_808232`:** Sincronização de sombras WRAM (`$1EA4–$1EE6`) para registradores PPU via realocação `DP = $2100`.
3. **`fb96_fn_808319`:** Acumulador subpixel `16.16` de rolagem climática (`$13BE` -> `$13C0`).
4. **`fb96_fn_80BE95`:** Bomba da fila circular de comandos/narração SPC700 (`$7E:E680` -> `$2140`).
5. **`fb96_fn_809FEE`:** Limpeza em bloco da VRAM via `$2115/$2116/$2118`.
6. **Primitivas ALU 65816 (`fb96_adc`, `fb96_sbc`, `ROL`):** Aritmética binária e BCD de 8 e 16 bits.
7. **`fb96_fn_80DCA9`:** Projeção de câmera isométrica do gramado (`ScreenY = CamY + WorldY`, `ScreenX = CamX + WorldX - ScreenY`).
8. **`fb96_fn_80947E`:** Desempacotador de metasprites OAM com guarda contra regressão do idioma de instruções sobrepostas (`$80:94E7 CMP long` sobrepondo `$80:94E8 STZ $0000,X`).
9. **`fb96_fn_809B04`:** Construtor da lista Y-depth da bola (`$0400`) e dos 22 atletas (`$0500–$1A00`) em `$1D40/$1DA0`.

---

## 2. Suíte 2 — Módulos do Aplicativo Desktop Windows (`build/fb96_app_tests.exe`)

Valida isoladamente os subsistemas da Fase 6 sem sobrescrever o `%APPDATA%` real do usuário (`3/3` aprovados):
1. **Logs de Diagnóstico (`app_log.c`):** Criação, cabeçalho Windows 10/11 + CPU/RAM e gravação em `logs\fb96.log`.
2. **Persistência de Preferências (`app_settings.c`):** Gravação atômica e releitura JSON de caminho da ROM, resolução, tela cheia, proporção `8:7`/`4:3`, filtro, scanlines, VSync, volume/mudo e teclas de Jogador 1 e Jogador 2.
3. **Atualizador do Aplicativo (`app_updater.c`):** Comparação SemVer e verificação de manifesto `UP_TO_DATE` e `UPDATE_AVAILABLE`.

---

## 3. Suíte 3 — Regressão Completa de Partida, Física, Regras e Rollback (`build/fb96_regression.exe`)

Executa uma sessão completa roteirizada desde o boot até partida aberta (`8/8` aprovados):

1. **Boot, Tela Título e Menu de 8 Modos:** Verifica OAM metasprites ativos (`61` sprites) e paleta CGRAM (`216` cores).
2. **Seleção de Clubes Brasileiros + Paginação `L/R`:** Verifica gravação independente de clubes em `$0DA0` (P1) e `$0EA0` (CPU/P2).
3. **Geometria do Estádio e Formação Inicial dos 22 Atletas:** Verifica dimensões reais do campo (`1856 × 640`), distância entre goleiros (`1811 px`) e posicionamento válido dos `22/22` jogadores.
4. **Física 3D da Bola, Passe e Arco de Chute Alto:** Verifica deslocamento horizontal (`48,3 px`), elevação vertical `|Z|` acima do gramado (`28,62 px`) sob gravidade e sincronismo da sombra de colisão `$19E0`.
5. **Cronômetro e Áudio SPC700/BRR:** Verifica contagem regressiva de `$16D0/$16D2` e energia PCM estéreo real gerada pelo DSP (`> 7,2 × 10^9`).
6. **Movimentação/Velocidade de Atletas & Equivalência `16.16` vs Referência SNES:** Verifica resposta direcional (`217,0 px`), delta de velocidade do botão `Y` (`48,0 px`) e comprova **0 bits de divergência nas coordenadas `16.16` dos `22/22` atletas** contra a execução 65816 pura de referência.
7. **Controles Simultâneos 2P & Checksum Determinístico para Rollback Netcode:** Injeção simultânea P1 (`$0020`) + P2 (`$0022`), *rollback* via `snes_loadState` de 90 quadros e reexecução com os mesmos comandos, comprovando **hash FNV-1a de 64 bits (`13AE14BAF0C0953D`) e PRNG `$0078` 100% idênticos**.
8. **Lockstep em Partida ao Vivo & Cobertura Nativa:** Verifica `1.619 / 1.619` sub-rotinas aprovadas (`Failed = 0`) e cobertura nativa **`99,71%` total / `99,36%` lógica ativa**.

---

## 4. Suíte 4 — Multiplayer Local 2 Jogadores (`build/fb96_local2p_tests.exe`)

Valida de ponta a ponta o fluxo real **Humano vs Humano (`1P vs 2P`)** no mesmo computador (`5/5` aprovados):

1. **Seleção do Modo `[1 VS 2]`:** Navegação e confirmação do modo de dois controles humanos em `$11E6 = 0x0004`.
2. **Seleção Independente de Clubes:** Jogador 1 (Porta 1) escolhe clube em `$0DA0` e Jogador 2 (Porta 2, incluindo paginação via botão `R`) escolhe clube distinto em `$0EA0`.
3. **Cara-ou-Coroa Interativo no Telão & Controles Simultâneos em Campo:** Passa pelo cara-ou-coroa interativo exclusivo do modo `1 VS 2` (chamada da moeda por `1P`, escolha de saída/bola pelo vencedor e escolha de lado pelo adversário) e comprova que a **Porta 1 controla um atleta do Time 1 (`$0500`, `172,0 px`)** enquanto a **Porta 2 controla simultaneamente um atleta do Time 2 (`$1A00`, `216,0 px`)**.
4. **Pausa e Retomada pelo Jogador 2:** Comprova que `Start` na Porta 2 congela `22/22` atletas e o cronômetro (`$16D0`), e que confirmar `RESUME` retoma imediatamente a movimentação dos `22` atletas.
5. **Validação Lockstep `1P vs 2P` em Campo:** **`1.335 / 1.335` verificações aprovadas (`Failed = 0`)** com entradas simultâneas nos dois controles.

---

## 5. Suíte 5 — Multiplayer Online 1v1 P2P Sem Servidor & Rollback Netcode (`build/fb96_p2p_tests.exe`)

Executa **duas instâncias independentes do console SNES + dois sockets UDP reais** em paralelo sem qualquer servidor externo (`5/5` aprovados):

1. **Codec de Token P2P (`FB96-1-...`):** Codificação e decodificação Base32 de endpoint LAN, endpoint WAN STUN, `RoomKey` e `CRC4` da ROM.
2. **Descoberta Automática de Lobby UDP Sem Servidor + Guarda de ROM Incompatível:** Verifica anúncio automático de sala via broadcast UDP e bloqueio imediato caso o convidado tente conectar com uma ROM de SHA-256 diferente.
3. **Handshake Direto por Token, Verificação Completa SHA-256 & Sincronia de `PRONTO`:** Ambos conectam diretamente via UDP, validam o SHA-256 de 64 caracteres, marcam `PRONTO` e sincronizam a mesma semente PRNG `$0078`.
4. **Partida 1v1 com Rollback Netcode Sob Assimetria de Quadros:** O Host (`1P`) e o Convidado (`2P`) escolhem clubes distintos via UDP enquanto os quadros avançam defasados para forçar predições erradas e **31 eventos reais de Rollback + Ressimulação**, encerrando com **`0` *desyncs* e `128 KB` de WRAM 100% idênticos bit-a-bit (`0x3272B16CA7D1B98D`)** nas duas pontas.
5. **Notificação Limpa de Encerramento (`PKT_DISCONNECT`):** Verifica transição imediata do par para a tela de resultado ao encerrar a sessão.
