# Arquitetura do Multiplayer (Local 2P & Online 1v1 P2P Sem Servidor) — Futebol Brasileiro '96

## 1. Diretriz Central: 100% Peer-to-Peer (Zero Servidor / Zero AWS)

Atendendo à arquitetura definida para o projeto, **não existe nenhum servidor central, banco de dados externo ou infraestrutura AWS para hospedar ou manter**:
- Cada jogador executa apenas seu próprio `fb96_port.exe` com sua própria cópia local da ROM original (`BYOR`).
- A conexão 1 contra 1 ocorre **diretamente entre os dois computadores via UDP Peer-to-Peer**, utilizando **Tokens de Sala (`FB96-1-...`)** ou **Descoberta Automática de Salas de Lobby na Rede/VPN**.

---

## 2. Multiplayer Local 2 Jogadores (`1P vs 2P`)

- Ao clicar em **`JOGAR AGORA`**, o jogo entra no fluxo original completo de *Futebol Brasileiro '96*, onde `1P vs CPU` ou `1P vs 2P` é escolhido normalmente dentro do menu de controles do próprio jogo (`[1 VS 2]`, `$11E6 = 0x0004`).
- Suporta simultaneamente **Teclado Duplo sem conflito** e/ou **2 Gamepads USB/Bluetooth/XInput**, com opção **`INVERTER GAMEPADS 1P/2P`** e barra **`TESTE AO VIVO • JOGADOR 1 | JOGADOR 2`** na tela `CONFIGURAR CONTROLES (1P / 2P)`.

---

## 3. Como Funciona a Conexão P2P Sem Servidor (`src/net/netplay_p2p.c`)

```mermaid
sequenceDiagram
    participant Host as PC Jogador 1 (Host • 1P)
    participant STUN as STUN Público RFC 5389 (Opcional/Gratuito)
    participant Guest as PC Jogador 2 (Convidado • 2P)

    Host->>STUN: Binding Request UDP (descobre IP:Porta externo sem criar conta nem hospedar nada)
    STUN-->>Host: Endpoint Reflexivo WAN + Porta Local LAN
    Note over Host: Gera Token "FB96-1-XXXX-XXXX-XXXX-XXXX"\n(contém LAN IP:Porta, WAN IP:Porta, RoomKey e CRC4 da ROM)
    Host-->>Guest: Envia Token por WhatsApp / Discord (ou Descoberta Automática UDP 27961 em LAN/VPN)
    Guest->>Host: PKT_HELLO (UDP direto p/ LAN e WAN simultaneamente + validação SHA-256 da ROM)
    Host->>Guest: PKT_HELLO + PKT_LOBBY_STATE (Medição de Ping ms + Status PRONTO)
    Host->>Guest: Ambos marcam PRONTO -> PKT_START_MATCH (Semente determinística $0078 compartilhada)
    loop 60 quadros por segundo (Rollback Netcode Determinístico)
        Host->>Guest: PKT_INPUT_BUNDLE [16 quadros redundantes de 16 bits + checksum FNV-1a64 a cada 16f]
        Guest->>Host: PKT_INPUT_BUNDLE [16 quadros redundantes de 16 bits + checksum FNV-1a64 a cada 16f]
    end
```

### Três Modos de Conexão Direta Suportados Nativa e Transparentemente (`v1.1.0`)
1. **Código Rápido (`FB96-XXXXXXXX`) ou Token (`FB96-1-...`) entre Cidades com Travessia Automática de CGNAT (`src/net/p2p_signaling.c` + `src/net/netplay_p2p.c`):**
   - Em operadoras brasileiras de fibra com **CGNAT / NAT Restrito**, enviar pacotes de apenas um lado (`Convidado -> Host`) é bloqueado pelo roteador da operadora até que o Host também envie pacotes para o IP:Porta externo do Convidado.
   - A partir da `v1.1.0`, ao criar ou entrar na sala com **um único Token ou Código de 8 caracteres**, um canal assíncrono embutido sem servidor próprio troca automaticamente os endpoints STUN (`stun.cloudflare.com:3478`) dos dois jogadores, disparando **UDP Hole Punching Simultâneo Bidirecional** (incluindo portas adjacentes para NAT sequencial) e promovendo para **UDP Direto (`~15–35 ms`)**.
   - Caso uma das operadoras aplique **CGNAT Simétrico 100% fechado** bloqueando todo UDP, o jogo mantém a sala e os pacotes da partida funcionando automaticamente via **Túnel TCP `TCP_NODELAY` de Contingência**, sem precisar abrir portas no roteador, sem instalar VPN e sem servidor próprio!
2. **Descoberta Automática de Lobby em Rede Local ou VPN P2P (`Salas de Lobby na Rede`):** O Host anuncia um *beacon* UDP leve na porta `27961`. Qualquer amigo na mesma Wi-Fi/LAN ou VPN vê a sala aparecer sozinha na lista e entra com **1 clique**.
3. **Lista Local de Jogadores Recentes:** Salva em `%APPDATA%\FutebolBrasileiro96\settings.json` os apelidos e últimos tokens usados para reconexão rápida.

---

## 4. Rollback Netcode Determinístico 1v1

1. **Payload Ultracompacto (`2 bytes` por controle/quadro):** Envia janela redundante dos últimos `16` quadros em cada pacote UDP (`PKT_INPUT_BUNDLE`), de modo que perdas isoladas de pacotes UDP na internet **não causam travamento nem perda de comandos**.
2. **Anel de Snapshots (`16` estados completos em RAM via `snes_saveState`):** Quando o pacote real do adversário chega e difere da predição local, o motor restaura instantaneamente o *snapshot* do quadro divergente e ressimula os quadros intermediários no mesmo ciclo de `16,6 ms`.
3. **Semente PRNG `$0078` + Verificação de Checksum FNV-1a 64 bits:** Ambos os pares iniciam a seleção `TIMES DO BRASIL` (`1 VS 2`) com a mesma semente `$0078` e comparam continuamente o hash FNV-1a de 64 bits da WRAM de jogo (`$0000–$1FFF`) nos quadros confirmados, garantindo **zero *desync*** (comprovado em `tests/test_p2p_netplay.c` com `128 KB` de WRAM 100% idênticos após `31` *rollbacks* reais).

---

## 5. Regra Oficial de Abandono (W.O.) e Retorno Direto à Sala de Lobby (`v1.1.1`)

- **Saída pelo Menu (`ESC -> Abandonar Partida Online`):** O jogador que abandona dispara rajada `PKT_MATCH_FORFEIT` (UDP + Túnel CGNAT) mantendo o socket e a sala vivos, recebe a tela **`DERROTA POR ABANDONO (W.O.)`**, enquanto o jogador que permaneceu na partida tem o jogo encerrado imediatamente com a tela **`VITÓRIA POR W.O. — <Adversário> SAIU DA PARTIDA!`** e resultado oficial de vitória.
- **Fechamento da Janela (`X` / `Alt+F4`) ou Queda de Internet:** Ao fechar o jogo, `fb96_p2p_leave()` dispara rajada de `5x PKT_DISCONNECT` antes de encerrar o processo (e há *watchdog* automático de `5,0 s` caso o cabo/Wi-Fi do oponente caia de vez), concedendo **Vitória por W.O.** imediata para quem ficou.
- **Confirmação -> Volta Direta ao Lobby:** Ao pressionar **`ENTER`** (ou clicar em **`CONFIRMAR E VOLTAR À SALA DE LOBBY`**), os jogadores retornam diretamente para a **mesma Sala de Lobby 1v1 já conectada**, bastando marcar **`ESTOU PRONTO!`** para iniciar nova partida sem precisar gerar nem enviar outro código/token.
