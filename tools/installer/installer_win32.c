/*
 * installer_win32.c - Native Windows 10/11 x64 GUI Installer & Uninstaller
 * for Futebol Brasileiro '96 (Native Port - BYOR Compliant).
 *
 * Features:
 *  - Modern Win32 Wizard GUI (custom folder, Desktop & Start Menu .lnk shortcuts, progress bar)
 *  - Per-user installation (%LOCALAPPDATA%\Programs\Futebol Brasileiro 96) - no UAC admin needed
 *  - Registers standard Windows "Installed Apps" entry + generates unins000.exe uninstaller
 *  - Supports headless --silent --dir <path> --no-shortcuts and --uninstall --silent for CI/CTest
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <objbase.h>
#include <shobjidl.h>
#include <shellapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#define APP_DISPLAY_NAME "Futebol Brasileiro '96 (Port Nativo x64)"
#define APP_VERSION_STR  "0.4.0"
#define UNINSTALL_KEY    "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\FutebolBrasileiro96NativePort"
#define TRAILER_MAGIC    "FB96INST"

#define ID_EDIT_DIR      101
#define ID_BTN_BROWSE    102
#define ID_CHK_DESKTOP   103
#define ID_CHK_STARTMENU 104
#define ID_CHK_LAUNCH    105
#define ID_PROGRESS      106
#define ID_LBL_STATUS    107
#define ID_BTN_INSTALL   108
#define ID_BTN_CANCEL    109

static HWND g_hEditDir = NULL;
static HWND g_hChkDesktop = NULL;
static HWND g_hChkStart = NULL;
static HWND g_hChkLaunch = NULL;
static HWND g_hProgress = NULL;
static HWND g_hStatus = NULL;
static HWND g_hBtnInstall = NULL;
static HFONT g_fontTitle = NULL;
static HFONT g_fontBody = NULL;

static void make_dirs_recursive(const char* dir_utf8) {
    char tmp[MAX_PATH];
    snprintf(tmp, sizeof(tmp), "%s", dir_utf8);
    for (char* p = tmp + 3; *p; p++) {
        if (*p == '\\' || *p == '/') {
            char c = *p;
            *p = '\0';
            CreateDirectoryA(tmp, NULL);
            *p = c;
        }
    }
    CreateDirectoryA(tmp, NULL);
}

static bool create_shortcut_lnk(const char* target_exe, const char* work_dir, const char* lnk_path_utf8, const char* desc) {
    IShellLinkW* psl = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void**)&psl);
    if (FAILED(hr) || !psl) return false;

    wchar_t wtarget[MAX_PATH] = {0}, wwork[MAX_PATH] = {0}, wdesc[256] = {0}, wlnk[MAX_PATH] = {0};
    MultiByteToWideChar(CP_UTF8, 0, target_exe, -1, wtarget, MAX_PATH - 1);
    MultiByteToWideChar(CP_UTF8, 0, work_dir,   -1, wwork,   MAX_PATH - 1);
    MultiByteToWideChar(CP_UTF8, 0, desc,       -1, wdesc,   255);
    MultiByteToWideChar(CP_UTF8, 0, lnk_path_utf8, -1, wlnk, MAX_PATH - 1);

    IShellLinkW_SetPath(psl, wtarget);
    IShellLinkW_SetWorkingDirectory(psl, wwork);
    IShellLinkW_SetDescription(psl, wdesc);
    IShellLinkW_SetIconLocation(psl, wtarget, 0);

    IPersistFile* ppf = NULL;
    hr = IShellLinkW_QueryInterface(psl, &IID_IPersistFile, (void**)&ppf);
    bool ok = false;
    if (SUCCEEDED(hr) && ppf) {
        ok = SUCCEEDED(IPersistFile_Save(ppf, wlnk, TRUE));
        IPersistFile_Release(ppf);
    }
    IShellLinkW_Release(psl);
    return ok;
}

static void register_uninstaller(const char* install_dir, uint64_t bytes_installed) {
    HKEY hKey = NULL;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, UNINSTALL_KEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return;

    char unins_cmd[MAX_PATH + 32], icon_path[MAX_PATH];
    snprintf(unins_cmd, sizeof(unins_cmd), "\"%s\\unins000.exe\" --uninstall", install_dir);
    snprintf(icon_path, sizeof(icon_path), "%s\\fb96_port.exe", install_dir);
    DWORD sz_kb = (DWORD)(bytes_installed / 1024ull);
    DWORD one = 1;

    RegSetValueExA(hKey, "DisplayName",     0, REG_SZ, (const BYTE*)APP_DISPLAY_NAME, (DWORD)strlen(APP_DISPLAY_NAME) + 1);
    RegSetValueExA(hKey, "DisplayVersion",  0, REG_SZ, (const BYTE*)APP_VERSION_STR,  (DWORD)strlen(APP_VERSION_STR) + 1);
    RegSetValueExA(hKey, "Publisher",       0, REG_SZ, (const BYTE*)"Projeto Recompilacao FB96 (BYOR)", 33);
    RegSetValueExA(hKey, "InstallLocation", 0, REG_SZ, (const BYTE*)install_dir,      (DWORD)strlen(install_dir) + 1);
    RegSetValueExA(hKey, "DisplayIcon",     0, REG_SZ, (const BYTE*)icon_path,        (DWORD)strlen(icon_path) + 1);
    RegSetValueExA(hKey, "UninstallString", 0, REG_SZ, (const BYTE*)unins_cmd,        (DWORD)strlen(unins_cmd) + 1);
    RegSetValueExA(hKey, "EstimatedSize",   0, REG_DWORD, (const BYTE*)&sz_kb, sizeof(sz_kb));
    RegSetValueExA(hKey, "NoModify",        0, REG_DWORD, (const BYTE*)&one,   sizeof(one));
    RegSetValueExA(hKey, "NoRepair",        0, REG_DWORD, (const BYTE*)&one,   sizeof(one));
    RegCloseKey(hKey);
}

static bool extract_embedded_payload(const char* install_dir, bool make_desktop, bool make_startmenu,
                                     bool register_reg, char* err_out, size_t err_cap) {
    char self_path[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, self_path, sizeof(self_path));
    FILE* f = fopen(self_path, "rb");
    if (!f) { snprintf(err_out, err_cap, "Nao foi possivel ler o instalador: %s", self_path); return false; }

    if (_fseeki64(f, -24, SEEK_END) != 0) { fclose(f); snprintf(err_out, err_cap, "Instalador invalido."); return false; }
    uint64_t pay_off = 0, pay_len = 0;
    char magic[8] = {0};
    fread(&pay_off, 8, 1, f);
    fread(&pay_len, 8, 1, f);
    fread(magic, 1, 8, f);
    if (memcmp(magic, TRAILER_MAGIC, 8) != 0 || pay_len < 4) {
        fclose(f);
        snprintf(err_out, err_cap, "Pacote de instalacao ausente ou corrompido.");
        return false;
    }

    make_dirs_recursive(install_dir);
    _fseeki64(f, (__int64)pay_off, SEEK_SET);
    uint32_t file_count = 0;
    fread(&file_count, 4, 1, f);
    if (file_count == 0 || file_count > 64) { fclose(f); snprintf(err_out, err_cap, "Indice de arquivos invalido."); return false; }

    uint64_t total_written = 0;
    for (uint32_t i = 0; i < file_count; i++) {
        uint16_t name_len = 0;
        uint32_t data_len = 0;
        fread(&name_len, 2, 1, f);
        fread(&data_len, 4, 1, f);
        if (name_len == 0 || name_len >= 240) { fclose(f); snprintf(err_out, err_cap, "Nome interno invalido."); return false; }

        char rel_name[256] = {0};
        uint8_t sha[32];
        fread(rel_name, 1, name_len, f);
        fread(sha, 1, 32, f);

        char dst_path[MAX_PATH];
        snprintf(dst_path, sizeof(dst_path), "%s\\%s", install_dir, rel_name);
        FILE* out = fopen(dst_path, "wb");
        if (!out) {
            fclose(f);
            snprintf(err_out, err_cap, "Sem permissao para gravar: %s", dst_path);
            return false;
        }

        uint8_t buf[65536];
        uint32_t rem = data_len;
        while (rem > 0) {
            uint32_t chunk = (rem > sizeof(buf)) ? (uint32_t)sizeof(buf) : rem;
            if (fread(buf, 1, chunk, f) != chunk) { fclose(out); fclose(f); snprintf(err_out, err_cap, "Erro de leitura."); return false; }
            fwrite(buf, 1, chunk, out);
            rem -= chunk;
        }
        fclose(out);
        total_written += data_len;

        if (g_hProgress) SendMessageA(g_hProgress, PBM_SETPOS, (WPARAM)(((i + 1) * 85) / file_count), 0);
    }
    fclose(f);

    /* Copy installer stub (without payload trailer!) as lightweight unins000.exe */
    FILE* fs = fopen(self_path, "rb");
    if (fs) {
        char unins_path[MAX_PATH];
        snprintf(unins_path, sizeof(unins_path), "%s\\unins000.exe", install_dir);
        FILE* fu = fopen(unins_path, "wb");
        if (fu) {
            uint8_t buf[65536];
            uint64_t rem = pay_off;
            while (rem > 0) {
                size_t chunk = (rem > sizeof(buf)) ? sizeof(buf) : (size_t)rem;
                if (fread(buf, 1, chunk, fs) != chunk) break;
                fwrite(buf, 1, chunk, fu);
                rem -= chunk;
            }
            fclose(fu);
        }
        fclose(fs);
    }

    char main_exe[MAX_PATH];
    snprintf(main_exe, sizeof(main_exe), "%s\\fb96_port.exe", install_dir);

    if (make_desktop || make_startmenu) {
        CoInitialize(NULL);
        if (make_desktop) {
            char desktop[MAX_PATH] = {0};
            if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desktop))) {
                char lnk[MAX_PATH];
                snprintf(lnk, sizeof(lnk), "%s\\Futebol Brasileiro 96.lnk", desktop);
                create_shortcut_lnk(main_exe, install_dir, lnk, APP_DISPLAY_NAME);
            }
        }
        if (make_startmenu) {
            char programs[MAX_PATH] = {0};
            if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_PROGRAMS, NULL, 0, programs))) {
                char lnk[MAX_PATH];
                snprintf(lnk, sizeof(lnk), "%s\\Futebol Brasileiro 96.lnk", programs);
                create_shortcut_lnk(main_exe, install_dir, lnk, APP_DISPLAY_NAME);
            }
        }
        CoUninitialize();
    }

    if (register_reg) {
        register_uninstaller(install_dir, total_written);
    }
    if (g_hProgress) SendMessageA(g_hProgress, PBM_SETPOS, 100, 0);
    return true;
}

static int run_uninstaller(const char* explicit_dir, bool silent) {
    char target_dir[MAX_PATH] = {0};
    if (explicit_dir && explicit_dir[0]) {
        snprintf(target_dir, sizeof(target_dir), "%s", explicit_dir);
    } else {
        GetModuleFileNameA(NULL, target_dir, sizeof(target_dir));
        char* slash = strrchr(target_dir, '\\');
        if (slash) *slash = '\0';
    }

    if (!silent) {
        int ans = MessageBoxA(NULL,
            "Deseja desinstalar o Futebol Brasileiro '96 (Port Nativo Windows x64)?\n\n"
            "(Seus arquivos de ROM originais e preferencias em %APPDATA% serao preservados.)",
            "Desinstalar Futebol Brasileiro '96", MB_YESNO | MB_ICONQUESTION);
        if (ans != IDYES) return 0;
    }

    const char* files[] = { "fb96_port.exe", "SDL3.dll", "README.md", "LICENCAS.md" };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        char p[MAX_PATH];
        snprintf(p, sizeof(p), "%s\\%s", target_dir, files[i]);
        DeleteFileA(p);
    }

    /* Remove shortcuts if pointing to this installation */
    if (!explicit_dir) {
        char desktop[MAX_PATH] = {0}, programs[MAX_PATH] = {0}, lnk[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desktop))) {
            snprintf(lnk, sizeof(lnk), "%s\\Futebol Brasileiro 96.lnk", desktop);
            DeleteFileA(lnk);
        }
        if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_PROGRAMS, NULL, 0, programs))) {
            snprintf(lnk, sizeof(lnk), "%s\\Futebol Brasileiro 96.lnk", programs);
            DeleteFileA(lnk);
        }
        RegDeleteKeyA(HKEY_CURRENT_USER, UNINSTALL_KEY);
    } else {
        /* Silent test mode: delete unins000.exe inside target_dir as well if invoked externally */
        char u[MAX_PATH];
        snprintf(u, sizeof(u), "%s\\unins000.exe", target_dir);
        DeleteFileA(u);
        RemoveDirectoryA(target_dir);
    }

    if (!silent) {
        MessageBoxA(NULL, "Futebol Brasileiro '96 foi removido com sucesso.", "Desinstalacao Concluida", MB_OK | MB_ICONINFORMATION);
    }
    return 0;
}

static LRESULT CALLBACK InstallerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_fontTitle = CreateFontA(-22, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                      OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, "Segoe UI");
            g_fontBody  = CreateFontA(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                      OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, "Segoe UI");

            HWND hTitle = CreateWindowExA(0, "STATIC", "Futebol Brasileiro '96 — Instalador Windows x64",
                                          WS_CHILD | WS_VISIBLE, 24, 18, 510, 30, hwnd, NULL, NULL, NULL);
            SendMessageA(hTitle, WM_SETFONT, (WPARAM)g_fontTitle, TRUE);

            HWND hSub = CreateWindowExA(0, "STATIC",
                "Instala o aplicativo nativo recompilado (v" APP_VERSION_STR " + SDL3). Em conformidade com BYOR,\n"
                "nenhuma ROM proprietaria esta inclusa — selecione seu arquivo .SMC na primeira abertura.",
                WS_CHILD | WS_VISIBLE, 24, 52, 520, 40, hwnd, NULL, NULL, NULL);
            SendMessageA(hSub, WM_SETFONT, (WPARAM)g_fontBody, TRUE);

            HWND hDirLbl = CreateWindowExA(0, "STATIC", "Pasta de instalacao:",
                                           WS_CHILD | WS_VISIBLE, 24, 106, 200, 20, hwnd, NULL, NULL, NULL);
            SendMessageA(hDirLbl, WM_SETFONT, (WPARAM)g_fontBody, TRUE);

            char def_dir[MAX_PATH] = {0};
            const char* local_app = getenv("LOCALAPPDATA");
            if (local_app && local_app[0])
                snprintf(def_dir, sizeof(def_dir), "%s\\Programs\\Futebol Brasileiro 96", local_app);
            else
                snprintf(def_dir, sizeof(def_dir), "C:\\Games\\Futebol Brasileiro 96");

            g_hEditDir = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", def_dir,
                                         WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                         24, 128, 410, 26, hwnd, (HMENU)ID_EDIT_DIR, NULL, NULL);
            SendMessageA(g_hEditDir, WM_SETFONT, (WPARAM)g_fontBody, TRUE);

            HWND hBrowse = CreateWindowExA(0, "BUTTON", "Procurar...",
                                           WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                           442, 127, 98, 28, hwnd, (HMENU)ID_BTN_BROWSE, NULL, NULL);
            SendMessageA(hBrowse, WM_SETFONT, (WPARAM)g_fontBody, TRUE);

            g_hChkDesktop = CreateWindowExA(0, "BUTTON", "Criar atalho na Area de Trabalho (Desktop)",
                                            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                            24, 168, 420, 22, hwnd, (HMENU)ID_CHK_DESKTOP, NULL, NULL);
            SendMessageA(g_hChkDesktop, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
            SendMessageA(g_hChkDesktop, BM_SETCHECK, BST_CHECKED, 0);

            g_hChkStart = CreateWindowExA(0, "BUTTON", "Criar atalho no Menu Iniciar",
                                          WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                          24, 194, 420, 22, hwnd, (HMENU)ID_CHK_STARTMENU, NULL, NULL);
            SendMessageA(g_hChkStart, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
            SendMessageA(g_hChkStart, BM_SETCHECK, BST_CHECKED, 0);

            g_hChkLaunch = CreateWindowExA(0, "BUTTON", "Iniciar Futebol Brasileiro '96 ao concluir a instalacao",
                                           WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                           24, 220, 450, 22, hwnd, (HMENU)ID_CHK_LAUNCH, NULL, NULL);
            SendMessageA(g_hChkLaunch, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
            SendMessageA(g_hChkLaunch, BM_SETCHECK, BST_CHECKED, 0);

            g_hProgress = CreateWindowExA(0, PROGRESS_CLASSA, NULL,
                                          WS_CHILD | WS_VISIBLE, 24, 258, 516, 20, hwnd, (HMENU)ID_PROGRESS, NULL, NULL);
            SendMessageA(g_hProgress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

            g_hStatus = CreateWindowExA(0, "STATIC", "Pronto para instalar.",
                                        WS_CHILD | WS_VISIBLE, 24, 284, 516, 20, hwnd, (HMENU)ID_LBL_STATUS, NULL, NULL);
            SendMessageA(g_hStatus, WM_SETFONT, (WPARAM)g_fontBody, TRUE);

            g_hBtnInstall = CreateWindowExA(0, "BUTTON", "Instalar Agora",
                                            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                            304, 318, 124, 34, hwnd, (HMENU)ID_BTN_INSTALL, NULL, NULL);
            SendMessageA(g_hBtnInstall, WM_SETFONT, (WPARAM)g_fontBody, TRUE);

            HWND hCancel = CreateWindowExA(0, "BUTTON", "Cancelar",
                                           WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                           436, 318, 104, 34, hwnd, (HMENU)ID_BTN_CANCEL, NULL, NULL);
            SendMessageA(hCancel, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == ID_BTN_BROWSE) {
                BROWSEINFOA bi;
                ZeroMemory(&bi, sizeof(bi));
                bi.hwndOwner = hwnd;
                bi.lpszTitle = "Escolha a pasta de instalacao:";
                bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
                LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
                if (pidl) {
                    char sel[MAX_PATH] = {0};
                    if (SHGetPathFromIDListA(pidl, sel)) {
                        char full[MAX_PATH];
                        snprintf(full, sizeof(full), "%s\\Futebol Brasileiro 96", sel);
                        SetWindowTextA(g_hEditDir, full);
                    }
                    CoTaskMemFree(pidl);
                }
            } else if (id == ID_BTN_INSTALL) {
                char install_dir[MAX_PATH] = {0};
                GetWindowTextA(g_hEditDir, install_dir, sizeof(install_dir));
                bool mk_desk  = (SendMessageA(g_hChkDesktop, BM_GETCHECK, 0, 0) == BST_CHECKED);
                bool mk_start = (SendMessageA(g_hChkStart,   BM_GETCHECK, 0, 0) == BST_CHECKED);
                bool launch   = (SendMessageA(g_hChkLaunch,  BM_GETCHECK, 0, 0) == BST_CHECKED);

                EnableWindow(g_hBtnInstall, FALSE);
                SetWindowTextA(g_hStatus, "Extraindo binarios nativos x64 e configurando atalhos...");
                char err[256] = {0};
                if (extract_embedded_payload(install_dir, mk_desk, mk_start, true, err, sizeof(err))) {
                    SetWindowTextA(g_hStatus, "Instalacao concluida com sucesso!");
                    MessageBoxA(hwnd, "Futebol Brasileiro '96 foi instalado com sucesso!",
                                "Instalacao Concluida", MB_OK | MB_ICONINFORMATION);
                    if (launch) {
                        char exe[MAX_PATH];
                        snprintf(exe, sizeof(exe), "%s\\fb96_port.exe", install_dir);
                        ShellExecuteA(NULL, "open", exe, NULL, install_dir, SW_SHOWNORMAL);
                    }
                    DestroyWindow(hwnd);
                } else {
                    SetWindowTextA(g_hStatus, err);
                    MessageBoxA(hwnd, err, "Erro na Instalacao", MB_OK | MB_ICONERROR);
                    EnableWindow(g_hBtnInstall, TRUE);
                }
            } else if (id == ID_BTN_CANCEL) {
                DestroyWindow(hwnd);
            }
            return 0;
        }
        case WM_DESTROY:
            if (g_fontTitle) DeleteObject(g_fontTitle);
            if (g_fontBody)  DeleteObject(g_fontBody);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

int main(int argc, char* argv[]) {
    bool silent = false;
    bool uninstall = false;
    bool no_shortcuts = false;
    const char* custom_dir = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--silent") == 0) silent = true;
        else if (strcmp(argv[i], "--uninstall") == 0) uninstall = true;
        else if (strcmp(argv[i], "--no-shortcuts") == 0) no_shortcuts = true;
        else if (strcmp(argv[i], "--dir") == 0 && i + 1 < argc) custom_dir = argv[++i];
    }

    if (uninstall) {
        return run_uninstaller(custom_dir, silent);
    }

    if (silent) {
        char target[MAX_PATH] = {0};
        if (custom_dir && custom_dir[0]) {
            snprintf(target, sizeof(target), "%s", custom_dir);
        } else {
            const char* la = getenv("LOCALAPPDATA");
            snprintf(target, sizeof(target), "%s\\Programs\\Futebol Brasileiro 96", la ? la : ".");
        }
        char err[256] = {0};
        if (!extract_embedded_payload(target, !no_shortcuts, !no_shortcuts, !no_shortcuts, err, sizeof(err))) {
            fprintf(stderr, "[Installer Error] %s\n", err);
            return 1;
        }
        return 0;
    }

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSEXA wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = InstallerWndProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hIcon = LoadIconA(wc.hInstance, MAKEINTRESOURCEA(1));
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = "FB96SetupWizardWnd";
    RegisterClassExA(&wc);

    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int ww = 576, wh = 406;
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName,
                                "Instalador — Futebol Brasileiro '96 (Windows x64)",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE,
                                (sw - ww) / 2, (sh - wh) / 2, ww, wh,
                                NULL, NULL, wc.hInstance, NULL);
    if (!hwnd) return 1;

    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return 0;
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    (void)hInst; (void)hPrev; (void)lpCmd; (void)nShow;
    return main(__argc, __argv);
}
