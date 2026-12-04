#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>

#include "fb96/app_updater.h"
#include "fb96/app_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static CRITICAL_SECTION s_updCs;
static bool s_updCsInit = false;
static Fb96UpdateStatus s_status;
static char s_pendingUrl[512] = {0};

static void ensure_cs(void) {
    if (!s_updCsInit) {
        InitializeCriticalSection(&s_updCs);
        s_updCsInit = true;
    }
}

void fb96_updater_init(void) {
    ensure_cs();
    EnterCriticalSection(&s_updCs);
    memset(&s_status, 0, sizeof(s_status));
    s_status.state = FB96_UPD_IDLE;
    snprintf(s_status.latest_version, sizeof(s_status.latest_version), "%s", FB96_APP_VERSION);
    snprintf(s_status.message, sizeof(s_status.message), "Versao instalada: v%s", FB96_APP_VERSION);
    LeaveCriticalSection(&s_updCs);
}

int fb96_semver_compare(const char* v_a, const char* v_b) {
    if (!v_a || !v_b) return 0;
    if (*v_a == 'v' || *v_a == 'V') v_a++;
    if (*v_b == 'v' || *v_b == 'V') v_b++;
    int a[3] = {0, 0, 0}, b[3] = {0, 0, 0};
    sscanf(v_a, "%d.%d.%d", &a[0], &a[1], &a[2]);
    sscanf(v_b, "%d.%d.%d", &b[0], &b[1], &b[2]);
    for (int i = 0; i < 3; i++) {
        if (a[i] < b[i]) return -1;
        if (a[i] > b[i]) return 1;
    }
    return 0;
}

static bool extract_json_str(const char* json, const char* key, char* out, size_t cap) {
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(json, pat);
    if (!p) return false;
    p = strchr(p + strlen(pat), ':');
    if (!p) return false;
    p++;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != '"') return false;
    p++;
    size_t j = 0;
    while (*p && *p != '"' && j + 1 < cap) {
        if (*p == '\\' && p[1]) p++;
        out[j++] = *p++;
    }
    out[j] = '\0';
    return true;
}

static bool fetch_http_manifest(const char* url_utf8, char* out_buf, size_t cap) {
    wchar_t wurl[512] = {0};
    MultiByteToWideChar(CP_UTF8, 0, url_utf8, -1, wurl, 511);

    URL_COMPONENTS uc;
    ZeroMemory(&uc, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {0}, path[512] = {0};
    uc.lpszHostName = host; uc.dwHostNameLength = 255;
    uc.lpszUrlPath  = path; uc.dwUrlPathLength  = 511;
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc)) return false;

    HINTERNET hSession = WinHttpOpen(L"FB96-NativePort-Updater/0.4",
                                     WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;
    WinHttpSetTimeouts(hSession, 2500, 2500, 3000, 3000);

    HINTERNET hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); return false; }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", path[0] ? path : L"/",
                                        NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) { WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); return false; }

    bool ok = false;
    if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hReq, NULL)) {
        DWORD status_code = 0, sc_sz = sizeof(status_code);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &sc_sz, WINHTTP_NO_HEADER_INDEX);
        if (status_code == 200) {
            size_t total = 0;
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0 && total + 1 < cap) {
                DWORD to_read = (avail < (DWORD)(cap - 1 - total)) ? avail : (DWORD)(cap - 1 - total);
                DWORD got = 0;
                if (!WinHttpReadData(hReq, out_buf + total, to_read, &got) || got == 0) break;
                total += got;
            }
            out_buf[total] = '\0';
            ok = (total > 0);
        }
    }

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

bool fb96_updater_check_sync(const char* manifest_url_or_path, Fb96UpdateStatus* out) {
    Fb96UpdateStatus st;
    memset(&st, 0, sizeof(st));
    snprintf(st.latest_version, sizeof(st.latest_version), "%s", FB96_APP_VERSION);

    if (!manifest_url_or_path || !manifest_url_or_path[0]) {
        st.state = FB96_UPD_ERROR;
        snprintf(st.message, sizeof(st.message), "URL de atualizacao nao configurada.");
        if (out) *out = st;
        return false;
    }

    char payload[8192] = {0};
    bool fetched = false;
    if (strncmp(manifest_url_or_path, "http://", 7) == 0 || strncmp(manifest_url_or_path, "https://", 8) == 0) {
        fetched = fetch_http_manifest(manifest_url_or_path, payload, sizeof(payload));
    } else {
        const char* fpath = manifest_url_or_path;
        if (strncmp(fpath, "file:///", 8) == 0) fpath += 8;
        FILE* f = fopen(fpath, "rb");
        if (f) {
            size_t n = fread(payload, 1, sizeof(payload) - 1, f);
            payload[n] = '\0';
            fclose(f);
            fetched = (n > 0);
        }
    }

    if (!fetched) {
        st.state = FB96_UPD_ERROR;
        snprintf(st.message, sizeof(st.message), "Servidor de atualizacao indisponivel / modo offline (v%s).", FB96_APP_VERSION);
        LOG_WARN("Atualizador: nao foi possivel consultar manifesto em %s", manifest_url_or_path);
        if (out) *out = st;
        return false;
    }

    if (!extract_json_str(payload, "version", st.latest_version, sizeof(st.latest_version))) {
        st.state = FB96_UPD_ERROR;
        snprintf(st.message, sizeof(st.message), "Manifesto de atualizacao invalido.");
        if (out) *out = st;
        return false;
    }
    extract_json_str(payload, "notes", st.release_notes, sizeof(st.release_notes));
    extract_json_str(payload, "download_url", st.download_url, sizeof(st.download_url));

    if (fb96_semver_compare(FB96_APP_VERSION, st.latest_version) < 0) {
        st.state = FB96_UPD_AVAILABLE;
        snprintf(st.message, sizeof(st.message), "Nova versao v%s disponivel! (Atual: v%s)", st.latest_version, FB96_APP_VERSION);
        LOG_INFO("Atualizador: nova versao disponivel v%s (%s)", st.latest_version, st.download_url);
    } else {
        st.state = FB96_UPD_UP_TO_DATE;
        snprintf(st.message, sizeof(st.message), "Aplicativo atualizado na versao mais recente (v%s).", FB96_APP_VERSION);
        LOG_INFO("Atualizador: aplicativo atualizado (v%s)", FB96_APP_VERSION);
    }

    if (out) *out = st;
    return true;
}

static DWORD WINAPI updater_thread_proc(LPVOID param) {
    (void)param;
    char url[512];
    EnterCriticalSection(&s_updCs);
    snprintf(url, sizeof(url), "%s", s_pendingUrl);
    LeaveCriticalSection(&s_updCs);

    Fb96UpdateStatus res;
    fb96_updater_check_sync(url, &res);

    EnterCriticalSection(&s_updCs);
    s_status = res;
    LeaveCriticalSection(&s_updCs);
    return 0;
}

void fb96_updater_check_async(const char* manifest_url_or_path) {
    ensure_cs();
    EnterCriticalSection(&s_updCs);
    if (s_status.state == FB96_UPD_CHECKING) {
        LeaveCriticalSection(&s_updCs);
        return;
    }
    s_status.state = FB96_UPD_CHECKING;
    snprintf(s_status.message, sizeof(s_status.message), "Verificando atualizacoes...");
    snprintf(s_pendingUrl, sizeof(s_pendingUrl), "%s", manifest_url_or_path ? manifest_url_or_path : "");
    LeaveCriticalSection(&s_updCs);

    HANDLE h = CreateThread(NULL, 0, updater_thread_proc, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

void fb96_updater_get_status(Fb96UpdateStatus* out) {
    ensure_cs();
    EnterCriticalSection(&s_updCs);
    if (out) *out = s_status;
    LeaveCriticalSection(&s_updCs);
}

void fb96_updater_open_download(void) {
    Fb96UpdateStatus st;
    fb96_updater_get_status(&st);
    if (st.download_url[0]) {
        ShellExecuteA(NULL, "open", st.download_url, NULL, NULL, SW_SHOWNORMAL);
    }
}
