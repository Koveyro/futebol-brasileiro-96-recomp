# Licenças e Conformidade Legal — Projeto Port Futebol Brasileiro '96

## 1. Política Estrita de Propriedade Intelectual (BYOR — *Bring Your Own ROM*)

- **Nenhuma ROM, BIOS, gráfico extraído, amostra de áudio BRR ou código binário proprietário** da Konami ou de terceiros deve jamais ser incluído em pacotes públicos de distribuição ou repositórios públicos.
- O arquivo `.gitignore` bloqueia explicitamente `*.smc`, `*.sfc`, `work/`, `assets_extracted/` e `build/`.
- O instalador e o aplicativo final operam no modelo **BYOR (*Bring Your Own ROM*)**: o usuário fornece localmente seu próprio arquivo `Futebol Brasileiro 96.smc`, cuja integridade (SHA-256) é validada na inicialização para gerar/executar o port localmente.

---

## 2. Inventário de Dependências e Licenças Analisadas

| Componente | Versão | Licença | Compatibilidade Comercial / Distribuição | Status no Projeto |
|---|---|---|---|---|
| **SDL3 (`libsdl-org/SDL`)** | `3.4.20` | **zlib License** | Permissiva (permite distribuição estática ou dinâmica `SDL3.dll` com atribuição) | **Adotado** |
| **LakeSnes (`sp00nznet/LakeSnes` / `angelo-wf`)** | `main` | **MIT License** | Permissiva (exige apenas preservação do aviso de copyright MIT) | **Adotado** (Camada de compatibilidade PPU/SPC700/DSP/DMA) |
| **sp00nznet/snesrecomp** | `main` | **MIT License** | Permissiva (referência arquitetural de barramento e validação lockstep) | **Referência ArquiteturalCompatível** |
| **RetroPortingToolKit/snesrecomp** | `main` | **PolyForm Noncommercial 1.0.0** (+ shaders GPL-3) | **Restritiva** (proíbe uso comercial; shaders copyleft) | **NÃO incluído no binário** (substituído por nosso próprio recompilador `fb96_recomp.py`) |
| **Yoshifanatic1 ISSD Disassembly** | `main` | **GPL-3.0** | Copyleft forte | **NÃO incluído** (nenhum código copiado; análise feita diretamente na nossa ROM) |
| **CMake / Ninja / w64devkit (MinGW-w64 GCC)** | `4.5.1` / `1.13.2` / `2.11.0` | **BSD-3 / Apache-2.0 / Public Domain + GCC Runtime Library Exception** | Ferramentas de compilação; binários gerados não herdam copyleft | **Adotado (Toolchain de Build)** |

---

## 3. Avisos de Atribuição Obrigatórios na Distribuição Binária

Ao distribuir o executável Windows (`fb96_port.exe` + `SDL3.dll` + instalador), incluir na pasta `licenses/`:
1. Texto integral da **MIT License** referente ao núcleo de hardware SNES derivado de `LakeSnes` (`Copyright (c) 2021 angelo-wf` / `sp00nznet`).
2. Texto integral da **zlib License** referente à biblioteca **Simple DirectMedia Layer 3 (SDL3)**.
