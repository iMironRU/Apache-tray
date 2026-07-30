#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wininet.h>
#include <shellapi.h>
#include <string.h>

#include "update.h"

#define GH_API L"https://api.github.com/repos/iMironRU/Apache-tray/releases/latest"

/* Команда веб-установки: тот же install-web.ps1, что и для ручной установки. */
#define UPDATE_CMD \
    L"-NoProfile -ExecutionPolicy Bypass -Command \"" \
    L"irm https://raw.githubusercontent.com/iMironRU/Apache-tray/main/install-web.ps1 | iex\""

/* Простой HTTPS GET через WinINet. Возвращает тело в buf (UTF-8, с нулём). */
static BOOL http_get(const wchar_t *url, char *buf, int cap, int *outLen) {
    *outLen = 0;

    HINTERNET hi = InternetOpenW(L"ApacheTray-Updater",
                                 INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!hi) return FALSE;

    DWORD flags = INTERNET_FLAG_SECURE | INTERNET_FLAG_RELOAD |
                  INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_UI;
    /* GitHub API требует заголовок Accept и User-Agent (его задаёт InternetOpen) */
    HINTERNET hu = InternetOpenUrlW(hi, url,
                                    L"Accept: application/vnd.github+json\r\n",
                                    (DWORD)-1, flags, 0);
    if (!hu) { InternetCloseHandle(hi); return FALSE; }

    int total = 0;
    DWORD got = 0;
    while (total < cap - 1 &&
           InternetReadFile(hu, buf + total, cap - 1 - total, &got) && got > 0)
        total += (int)got;
    buf[total] = 0;
    *outLen = total;

    InternetCloseHandle(hu);
    InternetCloseHandle(hi);
    return total > 0;
}

BOOL update_fetch_latest(wchar_t *outVer, int len) {
    outVer[0] = 0;

    char buf[16384];
    int n = 0;
    if (!http_get(GH_API, buf, (int)sizeof(buf), &n)) return FALSE;

    /* ищем "tag_name": "vX.Y.Z" */
    char *p = strstr(buf, "\"tag_name\"");
    if (!p) return FALSE;
    p = strchr(p, ':'); if (!p) return FALSE;
    p = strchr(p, '"'); if (!p) return FALSE;   /* открывающая кавычка значения */
    p++;
    if (*p == 'v' || *p == 'V') p++;            /* убрать ведущую v */

    char ver[64];
    int i = 0;
    while (*p && *p != '"' && i < 63) ver[i++] = *p++;
    ver[i] = 0;
    if (i == 0) return FALSE;

    MultiByteToWideChar(CP_UTF8, 0, ver, -1, outVer, len);
    return TRUE;
}

int update_version_cmp(const wchar_t *a, const wchar_t *b) {
    while (*a || *b) {
        int va = 0, vb = 0;
        while (*a >= L'0' && *a <= L'9') va = va * 10 + (*a++ - L'0');
        while (*b >= L'0' && *b <= L'9') vb = vb * 10 + (*b++ - L'0');
        if (va != vb) return va < vb ? -1 : 1;
        while (*a && (*a < L'0' || *a > L'9')) a++;   /* пропустить разделители */
        while (*b && (*b < L'0' || *b > L'9')) b++;
    }
    return 0;
}

void update_launch(void) {
    /* Приложение запущено с правами администратора, поэтому дочерний
       powershell тоже будет elevated — установщик не станет спрашивать UAC.
       install-web.ps1 сам остановит текущий экземпляр, перезапишет exe и
       запустит новую версию. */
    ShellExecuteW(NULL, L"open", L"powershell.exe", UPDATE_CMD, NULL, SW_HIDE);
}
