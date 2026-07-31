/* winsock2 нужно подключать до windows.h (который тянет apache.h) */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>

#include "apache.h"

#include <winsvc.h>
#include <tlhelp32.h>
#include <iphlpapi.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <wctype.h>
#include <ctype.h>

/* ------------------------------------------------------------------ */
/*  Небольшие помощники для строк                                     */
/* ------------------------------------------------------------------ */

static void wlower(wchar_t *s) {
    for (; *s; ++s) *s = (wchar_t)towlower(*s);
}

static BOOL wcontains_ci(const wchar_t *hay, const wchar_t *needle) {
    wchar_t a[1024], b[256];
    lstrcpynW(a, hay, 1024);   wlower(a);
    lstrcpynW(b, needle, 256); wlower(b);
    return wcsstr(a, b) != NULL;
}

/* Выделить первый токен-путь из binPath службы.
   Поддерживает и "C:\a b\httpd.exe" -k runservice, и C:\a\httpd.exe -k ... */
static void extract_exe(const wchar_t *binPath, wchar_t *out, int outLen) {
    out[0] = 0;
    if (!binPath || !*binPath) return;
    const wchar_t *p = binPath;
    while (*p == L' ') p++;
    if (*p == L'"') {
        p++;
        int i = 0;
        while (*p && *p != L'"' && i < outLen - 1) out[i++] = *p++;
        out[i] = 0;
    } else {
        int i = 0;
        while (*p && *p != L' ' && i < outLen - 1) out[i++] = *p++;
        out[i] = 0;
    }
}

/* Из ...\bin\httpd.exe вычислить ServerRoot (родитель bin) и путь к conf. */
static void derive_paths(ApInstance *inst) {
    wchar_t dir[MAX_PATH];
    lstrcpynW(dir, inst->exePath, MAX_PATH);

    /* убрать имя файла -> ...\bin */
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (slash) *slash = 0;
    /* убрать \bin -> ServerRoot */
    slash = wcsrchr(dir, L'\\');
    if (slash) *slash = 0;

    lstrcpynW(inst->serverRoot, dir, MAX_PATH);
    _snwprintf(inst->confPath, MAX_PATH, L"%s\\conf\\httpd.conf", dir);
}

/* ------------------------------------------------------------------ */
/*  Разбор конфига: достаём порты Listen, когда инстанс остановлен     */
/* ------------------------------------------------------------------ */

static void add_port(ApInstance *inst, int port) {
    if (port <= 0 || port > 65535) return;
    for (int i = 0; i < inst->portCount; ++i)
        if (inst->ports[i] == port) return;
    if (inst->portCount < AP_MAX_PORTS)
        inst->ports[inst->portCount++] = port;
}

static void parse_listen_ports(ApInstance *inst) {
    HANDLE h = CreateFileW(inst->confPath, GENERIC_READ, FILE_SHARE_READ,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;

    DWORD size = GetFileSize(h, NULL);
    if (size == INVALID_FILE_SIZE || size == 0 || size > 4 * 1024 * 1024) {
        CloseHandle(h);
        return;
    }
    char *buf = (char *)malloc(size + 1);
    if (!buf) { CloseHandle(h); return; }
    DWORD read = 0;
    ReadFile(h, buf, size, &read, NULL);
    buf[read] = 0;
    CloseHandle(h);

    /* идём по строкам */
    char *line = buf;
    while (line && *line) {
        char *eol = strpbrk(line, "\r\n");
        char saved = 0;
        if (eol) { saved = *eol; *eol = 0; }

        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (_strnicmp(p, "Listen", 6) == 0 && (p[6] == ' ' || p[6] == '\t')) {
            p += 6;
            while (*p == ' ' || *p == '\t') p++;
            /* токен вида 80 | 0.0.0.0:80 | [::]:8443 https */
            char *colon = strrchr(p, ':');
            char *numstart = colon ? colon + 1 : p;
            int port = atoi(numstart);
            add_port(inst, port);
        }

        if (eol) { *eol = saved; line = eol + 1; }
        else break;
    }
    free(buf);
}

/* ------------------------------------------------------------------ */
/*  Разрядность httpd.exe (из PE-заголовка)                           */
/* ------------------------------------------------------------------ */

static int detect_bitness(const wchar_t *exePath) {
    HANDLE h = CreateFileW(exePath, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;

    int bits = 0;
    IMAGE_DOS_HEADER dos;
    DWORD read = 0;

    if (ReadFile(h, &dos, sizeof(dos), &read, NULL) && read == sizeof(dos)
        && dos.e_magic == IMAGE_DOS_SIGNATURE) {

        if (SetFilePointer(h, dos.e_lfanew, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER) {
            DWORD sig = 0;
            IMAGE_FILE_HEADER fh;
            if (ReadFile(h, &sig, sizeof(sig), &read, NULL) && sig == IMAGE_NT_SIGNATURE
                && ReadFile(h, &fh, sizeof(fh), &read, NULL) && read == sizeof(fh)) {
                switch (fh.Machine) {
                    case IMAGE_FILE_MACHINE_I386:  bits = 32; break;
                    case IMAGE_FILE_MACHINE_AMD64: bits = 64; break;
                    case IMAGE_FILE_MACHINE_ARM64: bits = 64; break;
                    default:                       bits = 0;  break;
                }
            }
        }
    }
    CloseHandle(h);
    return bits;
}

/* ------------------------------------------------------------------ */
/*  Модуль веб-сервера 1С (LoadModule _1cws_module ... wsap24.dll)    */
/* ------------------------------------------------------------------ */

/* определена ниже, среди функций открытия файлов/папок */
static void resolve_conf_path(const ApInstance *inst, const wchar_t *val,
                              wchar_t *out, int outLen);

/* Версия из ресурса версии DLL — самый достоверный источник. */
static BOOL file_version(const wchar_t *path, wchar_t *out, int outLen) {
    DWORD dummy = 0;
    DWORD sz = GetFileVersionInfoSizeW(path, &dummy);
    if (!sz) return FALSE;

    void *buf = malloc(sz);
    if (!buf) return FALSE;

    BOOL ok = FALSE;
    if (GetFileVersionInfoW(path, 0, sz, buf)) {
        VS_FIXEDFILEINFO *ffi = NULL;
        UINT len = 0;
        if (VerQueryValueW(buf, L"\\", (LPVOID *)&ffi, &len) && ffi && len) {
            _snwprintf(out, outLen, L"%u.%u.%u.%u",
                       (unsigned)HIWORD(ffi->dwFileVersionMS),
                       (unsigned)LOWORD(ffi->dwFileVersionMS),
                       (unsigned)HIWORD(ffi->dwFileVersionLS),
                       (unsigned)LOWORD(ffi->dwFileVersionLS));
            ok = TRUE;
        }
    }
    free(buf);
    return ok;
}

/* Запасной вариант: 1С ставится в ...\1cv8\<версия>\bin\, поэтому версию
   можно достать из компонента пути вида 8.3.24.1548. */
static BOOL version_from_path(const wchar_t *path, wchar_t *out, int outLen) {
    const wchar_t *seg = path;

    while (*seg) {
        /* границы очередного компонента пути */
        const wchar_t *end = seg;
        while (*end && *end != L'\\' && *end != L'/') end++;

        int digits = 0, dots = 0, bad = 0;
        for (const wchar_t *c = seg; c < end; ++c) {
            if (*c >= L'0' && *c <= L'9')      digits++;
            else if (*c == L'.')               dots++;
            else                             { bad = 1; break; }
        }
        if (!bad && digits && dots >= 2) {
            int len = (int)(end - seg);
            if (len > outLen - 1) len = outLen - 1;
            memcpy(out, seg, len * sizeof(wchar_t));
            out[len] = 0;
            return TRUE;
        }

        seg = (*end) ? end + 1 : end;
    }
    return FALSE;
}

/* Разобрать httpd.conf и найти подключение модуля 1С. */
static void detect_1c_module(ApInstance *inst) {
    inst->has1c = FALSE;
    inst->mod1cName[0] = 0;
    inst->ver1c[0] = 0;

    HANDLE h = CreateFileW(inst->confPath, GENERIC_READ, FILE_SHARE_READ,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD size = GetFileSize(h, NULL);
    if (size == INVALID_FILE_SIZE || size == 0 || size > 4 * 1024 * 1024) {
        CloseHandle(h); return;
    }
    char *buf = (char *)malloc(size + 1);
    if (!buf) { CloseHandle(h); return; }
    DWORD read = 0;
    ReadFile(h, buf, size, &read, NULL);
    buf[read] = 0;
    CloseHandle(h);

    char *line = buf;
    while (line && *line) {
        char *eol = strpbrk(line, "\r\n");
        char saved = 0;
        if (eol) { saved = *eol; *eol = 0; }

        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        /* закомментированные строки начинаются с '#' и сюда не попадут */
        if (_strnicmp(p, "LoadModule", 10) == 0 && (p[10] == ' ' || p[10] == '\t')) {
            p += 10;
            while (*p == ' ' || *p == '\t') p++;

            /* имя модуля */
            char name[128]; int i = 0;
            while (*p && *p != ' ' && *p != '\t' && i < 127) name[i++] = *p++;
            name[i] = 0;

            while (*p == ' ' || *p == '\t') p++;

            /* путь к dll (может быть в кавычках) */
            char dll[MAX_PATH]; i = 0;
            if (*p == '"') {
                p++;
                while (*p && *p != '"' && i < MAX_PATH - 1) dll[i++] = *p++;
            } else {
                while (*p && *p != ' ' && *p != '\t' && i < MAX_PATH - 1) dll[i++] = *p++;
            }
            dll[i] = 0;

            /* 1С регистрирует модуль как _1cws_module с dll вида wsapNN.dll */
            char lname[128], ldll[MAX_PATH];
            lstrcpynA(lname, name, 128); _strlwr(lname);
            lstrcpynA(ldll,  dll,  MAX_PATH); _strlwr(ldll);

            if (strstr(lname, "1cws") || strstr(ldll, "wsap")) {
                wchar_t wdll[MAX_PATH], resolved[MAX_PATH];
                MultiByteToWideChar(CP_UTF8, 0, dll, -1, wdll, MAX_PATH);
                resolve_conf_path(inst, wdll, resolved, MAX_PATH);

                inst->has1c = TRUE;

                /* имя файла модуля */
                wchar_t *slash = wcsrchr(resolved, L'\\');
                lstrcpynW(inst->mod1cName, slash ? slash + 1 : resolved, 64);

                /* версия: сначала из ресурса dll, иначе из пути */
                if (!file_version(resolved, inst->ver1c, 64))
                    version_from_path(resolved, inst->ver1c, 64);

                if (eol) *eol = saved;
                break;
            }
        }

        if (eol) { *eol = saved; line = eol + 1; } else break;
    }
    free(buf);
}

/* ------------------------------------------------------------------ */
/*  Опубликованные базы 1С (default.vrd, на который ссылается conf)    */
/* ------------------------------------------------------------------ */

/* Прочитать файл целиком в malloc-буфер (с завершающим нулём). */
static char *read_file_all(const wchar_t *path, DWORD *outLen) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD size = GetFileSize(h, NULL);
    if (size == INVALID_FILE_SIZE || size == 0 || size > 8 * 1024 * 1024) {
        CloseHandle(h); return NULL;
    }
    char *buf = (char *)malloc(size + 1);
    if (!buf) { CloseHandle(h); return NULL; }
    DWORD rd = 0;
    ReadFile(h, buf, size, &rd, NULL);
    buf[rd] = 0;
    CloseHandle(h);
    if (outLen) *outLen = rd;
    return buf;
}

/* Регистронезависимый strstr. */
static const char *stristr_a(const char *hay, const char *needle) {
    size_t nl = strlen(needle);
    for (; *hay; ++hay)
        if (_strnicmp(hay, needle, nl) == 0) return hay;
    return NULL;
}

/* Найти значение XML-атрибута name="..." (или '...'). Возвращает указатель на
   начало значения и его длину через outLen; NULL если нет. */
static const char *find_attr(const char *xml, const char *name, int *outLen) {
    size_t nl = strlen(name);
    const char *p = xml;
    while ((p = strstr(p, name)) != NULL) {
        const char *q = p + nl;
        /* перед именем — не буква/цифра/подчёркивание (чтобы ib не ловил «attrib») */
        if (p != xml && (isalnum((unsigned char)p[-1]) || p[-1] == '_')) { p = q; continue; }
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (*q != '=') { p = q; continue; }
        q++;
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        char quote = *q;
        if (quote != '"' && quote != '\'') { p = q; continue; }
        q++;
        const char *start = q;
        while (*q && *q != quote) q++;
        *outLen = (int)(q - start);
        return start;
    }
    return NULL;
}

/* Заменить &quot; на " на месте. */
static void unescape_quot(char *s) {
    char *r = s, *w = s;
    while (*r) {
        if (strncmp(r, "&quot;", 6) == 0) { *w++ = '"'; r += 6; }
        else                                *w++ = *r++;
    }
    *w = 0;
}

/* Достать значение key="..." из строки подключения (key задаётся в нижнем
   регистре, поиск по lib — копии в нижнем регистре, чтение из ib). */
static BOOL kv_after(const char *ib, const char *lib, const char *keyLower,
                     char *out, int outLen) {
    const char *p = strstr(lib, keyLower);
    if (!p) return FALSE;
    const char *v = ib + (p - lib) + strlen(keyLower);
    while (*v == ' ' || *v == '"' || *v == '=') v++;
    int i = 0;
    while (*v && *v != '"' && *v != ';' && i < outLen - 1) out[i++] = *v++;
    out[i] = 0;
    return i > 0;
}

/* Разобрать строку ib=... в целевую базу. */
static void parse_ib(const char *ibRaw, Pub1c *pub) {
    char ib[1024];
    lstrcpynA(ib, ibRaw, sizeof(ib));
    unescape_quot(ib);

    char lib[1024];
    lstrcpynA(lib, ib, sizeof(lib));
    _strlwr(lib);

    char val[MAX_PATH];
    if (strstr(lib, "file=")) {                       /* файловая база */
        if (kv_after(ib, lib, "file=", val, sizeof(val))) {
            MultiByteToWideChar(CP_UTF8, 0, val, -1, pub->target, MAX_PATH);
            pub->isFile = TRUE;
        }
    } else {                                          /* серверная база */
        char srvr[128] = "", ref[128] = "";
        kv_after(ib, lib, "srvr=", srvr, sizeof(srvr));
        kv_after(ib, lib, "ref=",  ref,  sizeof(ref));
        char combined[300];
        _snprintf(combined, sizeof(combined), "%s\\%s", srvr, ref);
        MultiByteToWideChar(CP_UTF8, 0, combined, -1, pub->target, MAX_PATH);
        pub->isFile = FALSE;
    }
}

/* Прочитать default.vrd и заполнить одну публикацию. */
static BOOL read_vrd(const wchar_t *path, Pub1c *pub) {
    char *xml = read_file_all(path, NULL);
    if (!xml) return FALSE;

    int bl = 0, il = 0;
    const char *b  = find_attr(xml, "base", &bl);
    const char *ib = find_attr(xml, "ib",   &il);

    if (b && bl > 0 && bl < 127) {
        char tmp[128];
        memcpy(tmp, b, bl); tmp[bl] = 0;
        MultiByteToWideChar(CP_UTF8, 0, tmp, -1, pub->base, 128);
    }
    if (ib && il > 0) {
        char tmp[1024];
        int n = il < 1023 ? il : 1023;
        memcpy(tmp, ib, n); tmp[n] = 0;
        parse_ib(tmp, pub);
    }
    free(xml);
    return pub->base[0] || pub->target[0];
}

/* Найти в httpd.conf все ManagedApplicationDescriptor и прочитать их vrd. */
static void detect_publications(ApInstance *inst) {
    inst->pubCount = 0;
    char *conf = read_file_all(inst->confPath, NULL);
    if (!conf) return;

    const char *p = conf;
    const char *marker = "ManagedApplicationDescriptor";
    size_t ml = strlen(marker);

    while ((p = stristr_a(p, marker)) != NULL && inst->pubCount < AP_MAX_PUBS) {
        p += ml;
        while (*p == ' ' || *p == '\t') p++;

        char vrd[MAX_PATH]; int i = 0; char q = 0;
        if (*p == '"' || *p == '\'') { q = *p; p++; }
        while (*p && (q ? *p != q : (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n'))
               && i < MAX_PATH - 1)
            vrd[i++] = *p++;
        vrd[i] = 0;
        if (!i) continue;

        wchar_t wvrd[MAX_PATH], resolved[MAX_PATH];
        MultiByteToWideChar(CP_UTF8, 0, vrd, -1, wvrd, MAX_PATH);
        resolve_conf_path(inst, wvrd, resolved, MAX_PATH);

        Pub1c *pub = &inst->pubs[inst->pubCount];
        memset(pub, 0, sizeof(*pub));
        if (read_vrd(resolved, pub)) inst->pubCount++;
    }
    free(conf);
}

/* Дозаполнить сведения, требующие чтения файлов (разрядность, модуль/базы 1С). */
static void fill_details(ApInstance *inst) {
    inst->bits = detect_bitness(inst->exePath);
    detect_1c_module(inst);
    detect_publications(inst);
}

/* ------------------------------------------------------------------ */
/*  Таблица живых процессов httpd.exe                                 */
/* ------------------------------------------------------------------ */

typedef struct {
    DWORD   pid;
    DWORD   ppid;
    wchar_t path[MAX_PATH];  /* полный путь в нижнем регистре, пусто если неизвестен */
} HttpdProc;

#define MAX_HTTPD_PROCS 256

static int collect_httpd_procs(HttpdProc *arr, int max) {
    int n = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    PROCESSENTRY32W pe;
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"httpd.exe") != 0) continue;
            if (n >= max) break;

            HttpdProc *hp = &arr[n];
            hp->pid  = pe.th32ProcessID;
            hp->ppid = pe.th32ParentProcessID;
            hp->path[0] = 0;

            HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                    pe.th32ProcessID);
            if (ph) {
                DWORD len = MAX_PATH;
                if (QueryFullProcessImageNameW(ph, 0, hp->path, &len))
                    wlower(hp->path);
                CloseHandle(ph);
            }
            n++;
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return n;
}

/* Входит ли `pid` в множество {root} U {прямые потомки root}? У Apache
   (MPM WinNT) один родитель + один рабочий дочерний процесс. */
static BOOL pid_in_tree(DWORD pid, DWORD root, const HttpdProc *arr, int n) {
    if (pid == root) return TRUE;
    for (int i = 0; i < n; ++i)
        if (arr[i].pid == pid && arr[i].ppid == root) return TRUE;
    return FALSE;
}

/* ------------------------------------------------------------------ */
/*  Слушающие TCP-порты для набора pid'ов                             */
/* ------------------------------------------------------------------ */

static void ports_for_tree(ApInstance *inst, DWORD root,
                           const HttpdProc *procs, int nprocs) {
    DWORD size = 0;
    if (GetExtendedTcpTable(NULL, &size, FALSE, AF_INET,
                            TCP_TABLE_OWNER_PID_LISTENER, 0) != ERROR_INSUFFICIENT_BUFFER
        && size == 0)
        return;

    MIB_TCPTABLE_OWNER_PID *tbl = (MIB_TCPTABLE_OWNER_PID *)malloc(size);
    if (!tbl) return;

    if (GetExtendedTcpTable(tbl, &size, FALSE, AF_INET,
                            TCP_TABLE_OWNER_PID_LISTENER, 0) == NO_ERROR) {
        for (DWORD i = 0; i < tbl->dwNumEntries; ++i) {
            MIB_TCPROW_OWNER_PID *row = &tbl->table[i];
            if (row->dwState != MIB_TCP_STATE_LISTEN) continue;
            if (!pid_in_tree(row->dwOwningPid, root, procs, nprocs)) continue;
            int port = (int)ntohs((u_short)(row->dwLocalPort & 0xFFFF));
            add_port(inst, port);
        }
    }
    free(tbl);
}

/* ------------------------------------------------------------------ */
/*  Перечисление служб                                                */
/* ------------------------------------------------------------------ */

static ApStatus map_svc_state(DWORD state) {
    switch (state) {
        case SERVICE_RUNNING:          return AP_RUNNING;
        case SERVICE_STOPPED:          return AP_STOPPED;
        case SERVICE_START_PENDING:
        case SERVICE_STOP_PENDING:
        case SERVICE_CONTINUE_PENDING:
        case SERVICE_PAUSE_PENDING:
        case SERVICE_PAUSED:           return AP_PARTIAL;
        default:                       return AP_UNKNOWN;
    }
}

static int enum_services(ApInstance *out, int max, const HttpdProc *procs, int nprocs) {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
    if (!scm) return 0;

    DWORD bytesNeeded = 0, count = 0, resume = 0;
    EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32,
                          SERVICE_STATE_ALL, NULL, 0,
                          &bytesNeeded, &count, &resume, NULL);
    if (bytesNeeded == 0) { CloseServiceHandle(scm); return 0; }

    BYTE *buf = (BYTE *)malloc(bytesNeeded);
    if (!buf) { CloseServiceHandle(scm); return 0; }

    int found = 0;
    resume = 0;
    if (EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32,
                              SERVICE_STATE_ALL, buf, bytesNeeded,
                              &bytesNeeded, &count, &resume, NULL)) {
        ENUM_SERVICE_STATUS_PROCESSW *svc = (ENUM_SERVICE_STATUS_PROCESSW *)buf;
        for (DWORD i = 0; i < count && found < max; ++i) {
            /* Открываем службу, чтобы прочитать путь к её бинарнику. */
            SC_HANDLE h = OpenServiceW(scm, svc[i].lpServiceName, SERVICE_QUERY_CONFIG);
            if (!h) continue;

            DWORD need = 0;
            QueryServiceConfigW(h, NULL, 0, &need);
            QUERY_SERVICE_CONFIGW *cfg = (QUERY_SERVICE_CONFIGW *)malloc(need);
            wchar_t exe[MAX_PATH] = {0};
            if (cfg && QueryServiceConfigW(h, cfg, need, &need))
                extract_exe(cfg->lpBinaryPathName, exe, MAX_PATH);
            free(cfg);
            CloseServiceHandle(h);

            if (!wcontains_ci(exe, L"httpd.exe")) continue;

            ApInstance *inst = &out[found];
            memset(inst, 0, sizeof(*inst));
            inst->kind = AP_KIND_SERVICE;
            lstrcpynW(inst->serviceName, svc[i].lpServiceName, 256);
            lstrcpynW(inst->displayName,
                      svc[i].lpDisplayName && svc[i].lpDisplayName[0]
                          ? svc[i].lpDisplayName : svc[i].lpServiceName, 256);
            lstrcpynW(inst->exePath, exe, MAX_PATH);
            derive_paths(inst);
            fill_details(inst);

            inst->status = map_svc_state(svc[i].ServiceStatusProcess.dwCurrentState);
            inst->pid    = svc[i].ServiceStatusProcess.dwProcessId;

            if (inst->pid)
                ports_for_tree(inst, inst->pid, procs, nprocs);
            if (inst->portCount == 0)
                parse_listen_ports(inst);   /* запасной вариант — из httpd.conf */

            found++;
        }
    }

    free(buf);
    CloseServiceHandle(scm);
    return found;
}

/* ------------------------------------------------------------------ */
/*  Перечисление отдельных процессов (httpd.exe вне служб)            */
/* ------------------------------------------------------------------ */

static BOOL pid_belongs_to_services(DWORD pid, const ApInstance *svc, int nsvc,
                                    const HttpdProc *procs, int nprocs) {
    for (int i = 0; i < nsvc; ++i)
        if (svc[i].pid && pid_in_tree(pid, svc[i].pid, procs, nprocs))
            return TRUE;
    return FALSE;
}

static int enum_standalone(ApInstance *out, int max, int startIndex,
                           const HttpdProc *procs, int nprocs) {
    int found = 0;
    for (int i = 0; i < nprocs && startIndex + found < max; ++i) {
        DWORD pid  = procs[i].pid;
        DWORD ppid = procs[i].ppid;

        /* пропускаем, если процесс относится к дереву службы */
        if (pid_belongs_to_services(pid, out, startIndex, procs, nprocs)) continue;

        /* инстансом считаем только «корневой» httpd: его родитель сам
           не является httpd.exe из нашего списка */
        BOOL parentIsHttpd = FALSE;
        for (int j = 0; j < nprocs; ++j)
            if (procs[j].pid == ppid) { parentIsHttpd = TRUE; break; }
        if (parentIsHttpd) continue;

        ApInstance *inst = &out[startIndex + found];
        memset(inst, 0, sizeof(*inst));
        inst->kind = AP_KIND_PROCESS;
        lstrcpynW(inst->exePath, procs[i].path, MAX_PATH);
        inst->serviceName[0] = 0;
        inst->pid    = pid;
        inst->status = AP_RUNNING;

        derive_paths(inst);
        fill_details(inst);
        _snwprintf(inst->displayName, 256, L"httpd.exe (процесс %lu)", pid);

        ports_for_tree(inst, pid, procs, nprocs);
        if (inst->portCount == 0)
            parse_listen_ports(inst);

        found++;
    }
    return found;
}

/* ------------------------------------------------------------------ */
/*  Публичный API                                                     */
/* ------------------------------------------------------------------ */

int ap_enumerate(ApInstance *out, int max) {
    if (max > AP_MAX_INSTANCES) max = AP_MAX_INSTANCES;

    HttpdProc procs[MAX_HTTPD_PROCS];
    int nprocs = collect_httpd_procs(procs, MAX_HTTPD_PROCS);

    int n = enum_services(out, max, procs, nprocs);
    n += enum_standalone(out, max, n, procs, nprocs);
    return n;
}

ApStatus ap_overall_status(const ApInstance *list, int count) {
    if (count == 0) return AP_STOPPED;
    int running = 0, stopped = 0;
    for (int i = 0; i < count; ++i) {
        if (list[i].status == AP_RUNNING)      running++;
        else if (list[i].status == AP_STOPPED) stopped++;
    }
    if (running && stopped) return AP_PARTIAL;
    if (running)            return AP_RUNNING;
    return AP_STOPPED;
}

/* --- управление службой через SCM ------------------------------- */

static BOOL wait_service_state(SC_HANDLE svc, DWORD target, DWORD timeoutMs) {
    SERVICE_STATUS_PROCESS ssp;
    DWORD need, waited = 0;
    while (waited < timeoutMs) {
        if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                                  (LPBYTE)&ssp, sizeof(ssp), &need))
            return FALSE;
        if (ssp.dwCurrentState == target) return TRUE;
        Sleep(250);
        waited += 250;
    }
    return FALSE;
}

static BOOL svc_control(const ApInstance *inst, int op) {
    /* op: 0 = старт, 1 = стоп */
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return FALSE;
    SC_HANDLE svc = OpenServiceW(scm, inst->serviceName,
                                 SERVICE_START | SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!svc) { CloseServiceHandle(scm); return FALSE; }

    BOOL ok = FALSE;
    if (op == 0) {
        ok = StartServiceW(svc, 0, NULL);
        if (ok || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING)
            ok = wait_service_state(svc, SERVICE_RUNNING, 20000);
    } else {
        SERVICE_STATUS st;
        ok = ControlService(svc, SERVICE_CONTROL_STOP, &st);
        if (ok || GetLastError() == ERROR_SERVICE_NOT_ACTIVE)
            ok = wait_service_state(svc, SERVICE_STOPPED, 20000);
    }

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok;
}

/* --- управление отдельным процессом через httpd.exe -k ---------- */

static BOOL httpd_signal(const ApInstance *inst, const wchar_t *action) {
    wchar_t params[512];
    _snwprintf(params, 512, L"-k %s", action);

    SHELLEXECUTEINFOW sei = {0};
    sei.cbSize       = sizeof(sei);
    sei.fMask        = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NO_CONSOLE;
    sei.lpVerb       = L"open";
    sei.lpFile       = inst->exePath;
    sei.lpParameters = params;
    sei.lpDirectory  = inst->serverRoot[0] ? inst->serverRoot : NULL;
    sei.nShow        = SW_HIDE;

    if (!ShellExecuteExW(&sei)) return FALSE;
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 15000);
        CloseHandle(sei.hProcess);
    }
    return TRUE;
}

BOOL ap_start(const ApInstance *inst) {
    if (inst->kind == AP_KIND_SERVICE) return svc_control(inst, 0);
    return httpd_signal(inst, L"start");
}

BOOL ap_stop(const ApInstance *inst) {
    if (inst->kind == AP_KIND_SERVICE) return svc_control(inst, 1);
    return httpd_signal(inst, L"stop");
}

BOOL ap_restart(const ApInstance *inst) {
    if (inst->kind == AP_KIND_SERVICE) {
        BOOL stopped = svc_control(inst, 1);
        (void)stopped;
        Sleep(500);
        return svc_control(inst, 0);
    }
    return httpd_signal(inst, L"restart");
}

/* --- открытие файлов/папок -------------------------------------- */

static BOOL path_exists(const wchar_t *p) {
    return p && p[0] && GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

/* Прочитать первый аргумент директивы (например ErrorLog) из httpd.conf.
   Возвращает значение (кавычки сняты) в виде широкой строки. */
static BOOL get_conf_value(const ApInstance *inst, const char *directive,
                           wchar_t *out, int outLen) {
    out[0] = 0;
    HANDLE h = CreateFileW(inst->confPath, GENERIC_READ, FILE_SHARE_READ,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    DWORD size = GetFileSize(h, NULL);
    if (size == INVALID_FILE_SIZE || size == 0 || size > 4 * 1024 * 1024) {
        CloseHandle(h); return FALSE;
    }
    char *buf = (char *)malloc(size + 1);
    if (!buf) { CloseHandle(h); return FALSE; }
    DWORD read = 0;
    ReadFile(h, buf, size, &read, NULL);
    buf[read] = 0;
    CloseHandle(h);

    size_t dlen = strlen(directive);
    BOOL found = FALSE;
    char *line = buf;
    while (line && *line) {
        char *eol = strpbrk(line, "\r\n");
        char saved = 0;
        if (eol) { saved = *eol; *eol = 0; }

        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (_strnicmp(p, directive, dlen) == 0 && (p[dlen] == ' ' || p[dlen] == '\t')) {
            p += dlen;
            while (*p == ' ' || *p == '\t') p++;
            char val[MAX_PATH]; int i = 0;
            if (*p == '"') {
                p++;
                while (*p && *p != '"' && i < MAX_PATH - 1) val[i++] = *p++;
            } else {
                while (*p && *p != ' ' && *p != '\t' && i < MAX_PATH - 1) val[i++] = *p++;
            }
            val[i] = 0;
            MultiByteToWideChar(CP_UTF8, 0, val, -1, out, outLen);
            found = TRUE;
        }
        if (eol) { *eol = saved; line = eol + 1; } else break;
        if (found) break;
    }
    free(buf);
    return found && out[0];
}

/* Привести (возможно относительный, с прямыми слэшами, относительно
   ServerRoot) путь из конфига к абсолютному пути Windows. */
static void resolve_conf_path(const ApInstance *inst, const wchar_t *val,
                              wchar_t *out, int outLen) {
    wchar_t v[MAX_PATH];
    lstrcpynW(v, val, MAX_PATH);
    for (wchar_t *c = v; *c; ++c) if (*c == L'/') *c = L'\\';

    BOOL absolute = (iswalpha(v[0]) && v[1] == L':') || v[0] == L'\\';
    if (absolute)
        lstrcpynW(out, v, outLen);
    else
        _snwprintf(out, outLen, L"%s\\%s", inst->serverRoot, v);
}

static void parent_dir(const wchar_t *path, wchar_t *out, int outLen) {
    lstrcpynW(out, path, outLen);
    wchar_t *slash = wcsrchr(out, L'\\');
    if (slash) *slash = 0;
}

/* Показать файл выделенным в Проводнике, а не открывать его — пользователь
   сам выбирает, чем открыть. */
static void reveal_in_explorer(const wchar_t *filePath) {
    wchar_t params[MAX_PATH + 16];
    _snwprintf(params, MAX_PATH + 16, L"/select,\"%s\"", filePath);
    ShellExecuteW(NULL, NULL, L"explorer.exe", params, NULL, SW_SHOWNORMAL);
}

void ap_open_conf(const ApInstance *inst) {
    if (path_exists(inst->confPath)) {
        reveal_in_explorer(inst->confPath);           /* выделить файл        */
    } else if (inst->confPath[0]) {
        wchar_t dir[MAX_PATH];
        parent_dir(inst->confPath, dir, MAX_PATH);     /* иначе — открыть папку */
        ShellExecuteW(NULL, L"open",
                      path_exists(dir) ? dir : inst->serverRoot,
                      NULL, NULL, SW_SHOWNORMAL);
    }
}

void ap_open_logs(const ApInstance *inst) {
    wchar_t dir[MAX_PATH] = L"";
    wchar_t val[MAX_PATH];

    /* Определяем реальное расположение логов по директиве ErrorLog. */
    if (get_conf_value(inst, "ErrorLog", val, MAX_PATH) && val[0] != L'|') {
        wchar_t resolved[MAX_PATH];
        resolve_conf_path(inst, val, resolved, MAX_PATH);
        parent_dir(resolved, dir, MAX_PATH);
    }

    /* Запасные варианты: <ServerRoot>\logs, затем сам ServerRoot. */
    if (!path_exists(dir))
        _snwprintf(dir, MAX_PATH, L"%s\\logs", inst->serverRoot);
    if (!path_exists(dir))
        lstrcpynW(dir, inst->serverRoot, MAX_PATH);

    if (path_exists(dir))
        ShellExecuteW(NULL, L"open", dir, NULL, NULL, SW_SHOWNORMAL);  /* только папка */
}

void ap_open_browser(const ApInstance *inst) {
    int port = inst->portCount ? inst->ports[0] : 80;
    wchar_t url[64];
    _snwprintf(url, 64, L"http://localhost:%d/", port);
    ShellExecuteW(NULL, L"open", url, NULL, NULL, SW_SHOWNORMAL);
}

void ap_open_publication(const ApInstance *inst, int idx) {
    if (idx < 0 || idx >= inst->pubCount) return;
    int port = inst->portCount ? inst->ports[0] : 80;
    const wchar_t *base = inst->pubs[idx].base;

    wchar_t url[320];
    if (base[0] == L'/')
        _snwprintf(url, 320, L"http://localhost:%d%s/", port, base);
    else
        _snwprintf(url, 320, L"http://localhost:%d/%s/", port, base);
    ShellExecuteW(NULL, L"open", url, NULL, NULL, SW_SHOWNORMAL);
}

/* Открыть оснастку «Службы». Windows не позволяет заранее выделить в
   services.msc конкретную службу — консоль просто открывается со списком. */
void ap_open_services(const ApInstance *inst) {
    (void)inst;
    ShellExecuteW(NULL, L"open", L"services.msc", NULL, NULL, SW_SHOWNORMAL);
}
