#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include "fb96/app_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

static FILE* s_logFile = NULL;
static bool s_mirrorConsole = false;
static bool s_csInit = false;
static CRITICAL_SECTION s_cs;
static char s_appDir[512] = {0};
static char s_logPath[512] = {0};

typedef LONG (WINAPI *RtlGetVersionFn)(PRTL_OSVERSIONINFOW);

static void ensure_dirs(void) {
    if (s_appDir[0]) return;
    const char* appdata = getenv("APPDATA");
    if (appdata && appdata[0]) {
        snprintf(s_appDir, sizeof(s_appDir), "%s\\FutebolBrasileiro96", appdata);
    } else {
        snprintf(s_appDir, sizeof(s_appDir), ".\\FutebolBrasileiro96_Data");
    }
    CreateDirectoryA(s_appDir, NULL);
    char logs_dir[512];
    snprintf(logs_dir, sizeof(logs_dir), "%s\\logs", s_appDir);
    CreateDirectoryA(logs_dir, NULL);
    snprintf(s_logPath, sizeof(s_logPath), "%s\\fb96.log", logs_dir);
}

void fb96_app_data_dir(char* out, size_t cap) {
    ensure_dirs();
    snprintf(out, cap, "%s", s_appDir);
}

void fb96_log_file_path(char* out, size_t cap) {
    ensure_dirs();
    snprintf(out, cap, "%s", s_logPath);
}

bool fb96_log_init(bool mirror_to_console) {
    ensure_dirs();
    if (!s_csInit) {
        InitializeCriticalSection(&s_cs);
        s_csInit = true;
    }
    s_mirrorConsole = mirror_to_console;

    /* Rotate log if > 2 MiB */
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExA(s_logPath, GetFileExInfoStandard, &fad)) {
        if (fad.nFileSizeLow > 2u * 1024u * 1024u) {
            char prev_path[512];
            snprintf(prev_path, sizeof(prev_path), "%s\\logs\\fb96.prev.log", s_appDir);
            MoveFileExA(s_logPath, prev_path, MOVEFILE_REPLACE_EXISTING);
        }
    }

    s_logFile = fopen(s_logPath, "a");
    if (!s_logFile) return false;

    /* Log OS & hardware diagnostics for Windows 10/11 support */
    RTL_OSVERSIONINFOW osvi;
    ZeroMemory(&osvi, sizeof(osvi));
    osvi.dwOSVersionInfoSize = sizeof(osvi);
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    if (ntdll) {
        RtlGetVersionFn fn = (RtlGetVersionFn)(void*)GetProcAddress(ntdll, "RtlGetVersion");
        if (fn) fn(&osvi);
    }
    SYSTEM_INFO sysinfo;
    GetSystemInfo(&sysinfo);
    MEMORYSTATUSEX memstat;
    memstat.dwLength = sizeof(memstat);
    GlobalMemoryStatusEx(&memstat);

    const char* win_name = (osvi.dwMajorVersion == 10 && osvi.dwBuildNumber >= 22000) ? "Windows 11" :
                           (osvi.dwMajorVersion == 10) ? "Windows 10" : "Windows";

    fb96_log(FB96_LOG_INFO, "================================================================");
    fb96_log(FB96_LOG_INFO, "Futebol Brasileiro '96 - Aplicativo Nativo Windows x64 iniciado");
    fb96_log(FB96_LOG_INFO, "Sistema: %s (v%lu.%lu Build %lu) | CPUs logicas: %lu | RAM total: %llu MB",
             win_name,
             (unsigned long)osvi.dwMajorVersion, (unsigned long)osvi.dwMinorVersion,
             (unsigned long)osvi.dwBuildNumber,
             (unsigned long)sysinfo.dwNumberOfProcessors,
             (unsigned long long)(memstat.ullTotalPhys / (1024ull * 1024ull)));
    fb96_log(FB96_LOG_INFO, "Arquivo de log: %s", s_logPath);
    return true;
}

void fb96_log_shutdown(void) {
    if (!s_csInit) return;
    EnterCriticalSection(&s_cs);
    if (s_logFile) {
        fflush(s_logFile);
        fclose(s_logFile);
        s_logFile = NULL;
    }
    LeaveCriticalSection(&s_cs);
}

void fb96_log(Fb96LogLevel level, const char* fmt, ...) {
    if (!s_csInit) {
        InitializeCriticalSection(&s_cs);
        s_csInit = true;
    }
    SYSTEMTIME st;
    GetLocalTime(&st);
    const char* lvl = (level == FB96_LOG_ERROR) ? "ERROR" :
                      (level == FB96_LOG_WARN)  ? "WARN " : "INFO ";

    char body[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);

    EnterCriticalSection(&s_cs);
    if (s_logFile) {
        fprintf(s_logFile, "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] %s\n",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                lvl, body);
        fflush(s_logFile);
    }
    if (s_mirrorConsole) {
        FILE* out = (level == FB96_LOG_ERROR) ? stderr : stdout;
        fprintf(out, "[%s] %s\n", lvl, body);
        fflush(out);
    }
    LeaveCriticalSection(&s_cs);
}

void fb96_open_logs_folder(void) {
    ensure_dirs();
    char logs_dir[512];
    snprintf(logs_dir, sizeof(logs_dir), "%s\\logs", s_appDir);
    ShellExecuteA(NULL, "open", logs_dir, NULL, NULL, SW_SHOWNORMAL);
}
