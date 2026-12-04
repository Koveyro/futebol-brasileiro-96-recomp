# Guia de Compilação e Instalação (Build) — Windows x64

## 1. Pré-requisitos

O projeto utiliza **Python 3.11+**, **CMake 3.24+**, **Ninja**, compilador C17/C++20 **x86_64** (`MinGW-w64 GCC 16.2` via `w64devkit`) e **SDL3 (`3.4.20`)**, já incluídos localmente na árvore de ferramentas do workspace:
- `tools/toolchain/w64devkit/bin` (`gcc.exe`, `g++.exe`, `windres.exe`, `cpp.exe`)
- `tools/toolchain/cmake/bin/cmake.exe`
- `tools/toolchain/ninja/ninja.exe`
- `third_party/SDL3/x86_64-w64-mingw32` (`SDL3.dll`, headers e import libs)
- `third_party/LakeSnes/snes` (camada de compatibilidade de hardware MIT)

---

## 2. Compilando o Aplicativo GUI, Instalador e Suítes de Teste

No PowerShell, na pasta raiz do projeto:

```powershell
$env:PATH = "$PWD\tools\toolchain\w64devkit\bin;$PWD\tools\toolchain\cmake\bin;$PWD\tools\toolchain\ninja;" + $env:PATH

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 8
```

Artefatos gerados automaticamente:
1. **`build/fb96_port.exe` + `build/SDL3.dll`:** Executável GUI nativo Windows 10/11 x64 (`IMAGE_SUBSYSTEM_WINDOWS_GUI`, v1.0.0, ícone nativo e manifesto `PerMonitorV2` High-DPI).
2. **`dist/FutebolBrasileiro96_Setup_x64.exe`:** Instalador gráfico standalone Windows x64 com desinstalador embutido `unins000.exe`, criação de atalhos Desktop/Menu Iniciar e registro no Windows (`0` bytes de ROM proprietária incluídos — 100% BYOR).
3. **`dist/FutebolBrasileiro96_Portable_x64/`:** Distribuição portátil limpa (`fb96_port.exe`, `SDL3.dll`, `README.md`, `LICENCAS.md`) pronta para compactar e enviar a outro jogador sem precisar instalar (`0` bytes de ROM incluídos).
4. **`build/fb96_tests.exe`, `build/fb96_app_tests.exe`, `build/fb96_regression.exe`, `build/fb96_local2p_tests.exe`, `build/fb96_p2p_tests.exe`:** As 5 suítes automatizadas executáveis via `ctest --test-dir build --output-on-failure -V`.

---

## 3. Como Instalar ou Executar Diretamente

- **Pelo Instalador Windows:** Dê dois cliques em `dist\FutebolBrasileiro96_Setup_x64.exe`, escolha a pasta desejada (padrão `%LOCALAPPDATA%\Programs\Futebol Brasileiro 96`, sem exigir administrador) e clique em **Instalar Agora**.
- **Diretamente pela pasta de desenvolvimento:** Dê dois cliques em `build\fb96_port.exe` no Windows Explorer (não abre janela de terminal nem usa `.bat`).
- **Pular direto para o jogo via linha de comando (opcional):** `.\build\fb96_port.exe --direct-play --rom "Futebol Brasileiro 96.smc"`.

### Preferências e Logs no Windows
- **Preferências JSON:** `%APPDATA%\FutebolBrasileiro96\settings.json`
- **Logs de Diagnóstico:** `%APPDATA%\FutebolBrasileiro96\logs\fb96.log`
