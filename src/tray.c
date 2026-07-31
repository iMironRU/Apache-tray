/* Apache Tray — нативное приложение Win32 в трее для управления Apache.
   Собирается в x86-исполняемый файл без зависимостей для Windows 7 и новее. */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <math.h>
#include <stdio.h>
#include <wchar.h>

#include "apache.h"
#include "autostart.h"
#include "feather.h"
#include "update.h"
#include "version.h"

/* ----------------------------- константы ----------------------------- */

#define WM_TRAYICON        (WM_APP + 1)
#define WM_ACTION_DONE      (WM_APP + 2)
#define WM_UPD_RESULT       (WM_APP + 3)   /* wParam: 1 есть обновление; lParam: 1 ручная проверка */

#define ID_TRAY             1
#define TIMER_REFRESH       100
#define TIMER_UPDATE        101

#define IDM_REFRESH         2001
#define IDM_AUTOSTART       2002
#define IDM_EXIT            2003
#define IDM_UPDATE          2004
#define IDM_CHECKUPD        2005

/* действия над отдельным инстансом */
enum { ACT_NONE = 0, ACT_START, ACT_STOP, ACT_RESTART, ACT_CONF, ACT_LOGS, ACT_WEB,
       ACT_SERVICES, ACT_OPENBASE, ACT_REFRESH };

/* ------------------------------ палитра ------------------------------ */

#define COL_BG       RGB(0xF6, 0xF7, 0xF9)
#define COL_CARD     RGB(0xFF, 0xFF, 0xFF)
#define COL_BORDER   RGB(0xE1, 0xE4, 0xE8)
#define COL_TEXT     RGB(0x1F, 0x23, 0x28)
#define COL_SUBTLE   RGB(0x6B, 0x72, 0x80)
#define COL_GREEN    RGB(0x2F, 0x9E, 0x44)
#define COL_GRAY     RGB(0xAD, 0xB5, 0xBD)
#define COL_AMBER    RGB(0xF0, 0x8C, 0x00)
#define COL_BTN      RGB(0xF1, 0xF3, 0xF5)
#define COL_BTN_HOT  RGB(0xE7, 0xEB, 0xF0)
#define COL_ACCENT   RGB(0x22, 0x66, 0xD3)

/* --------------------------- глобальные ------------------------------ */

static HINSTANCE g_hInst;
static HWND      g_hMain;      /* скрытое окно-приёмник сообщений (владеет иконкой) */
static HWND      g_hPopup;     /* всплывающая панель                               */
static HICON     g_hTrayIcon;  /* текущая иконка в трее (пересоздаётся по статусу)  */
static HICON     g_hHeaderIcon;/* то же перо крупнее — для шапки панели            */
static NOTIFYICONDATAW g_nid;

static ApInstance g_list[AP_MAX_INSTANCES];
static int        g_count;

static HFONT g_fontName, g_fontBody, g_fontSmall;
static double g_scale = 1.0;

/* кликабельные области внутри панели */
typedef struct { RECT r; int action; int inst; int aux; int hot; } HotRect;
static HotRect g_hot[AP_MAX_INSTANCES * (8 + AP_MAX_PUBS) + 4];
static int     g_hotCount;
static int     g_hotHover = -1;

/* фоновый рабочий поток */
static volatile LONG g_busy = 0;
static int  g_pendingInst;
static int  g_pendingAct;

/* обновления с GitHub */
static wchar_t      g_latestVer[32] = L"";   /* версия последнего релиза, если новее */
static volatile LONG g_updChecking = 0;

static int S(int v) { return (int)(v * g_scale + 0.5); }

/* ------------------------ отрисовка иконки трея ---------------------- */

static COLORREF status_color(ApStatus s) {
    switch (s) {
        case AP_RUNNING: return COL_GREEN;
        case AP_PARTIAL: return COL_AMBER;
        default:         return COL_GRAY;
    }
}

/* Собрать иконку-перо заданного размера целиком в памяти (без .ico-файлов). */
static HICON make_feather_icon(COLORREF c, int sz) {
    if (sz < 8) sz = 8;

    BITMAPINFO bi = {0};
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = sz;
    bi.bmiHeader.biHeight      = -sz;         /* сверху вниз */
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HDC hdc = GetDC(NULL);
    HBITMAP color = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, hdc);
    if (!color) return NULL;

    render_feather(bits, sz, c, 1, 1);   /* альфа предумножена, строки сверху вниз */

    HBITMAP mask = CreateBitmap(sz, sz, 1, 1, NULL);   /* прозрачность несёт альфа-канал */
    ICONINFO ii = {0};
    ii.fIcon    = TRUE;
    ii.hbmColor = color;
    ii.hbmMask  = mask;
    HICON icon  = CreateIconIndirect(&ii);

    DeleteObject(color);
    DeleteObject(mask);
    return icon;
}

/* --------------------------- обновление данных ----------------------- */

static void refresh_data(void) {
    g_count = ap_enumerate(g_list, AP_MAX_INSTANCES);
}

static const wchar_t *status_text(ApStatus s) {
    switch (s) {
        case AP_RUNNING: return L"Работает";
        case AP_STOPPED: return L"Остановлен";
        case AP_PARTIAL: return L"Ожидание...";
        default:         return L"Неизвестно";
    }
}

static void update_tray(void) {
    ApStatus st = ap_overall_status(g_list, g_count);

    HICON old = g_hTrayIcon;
    g_hTrayIcon = make_feather_icon(status_color(st), GetSystemMetrics(SM_CXSMICON));
    g_nid.hIcon = g_hTrayIcon;

    /* то же перо крупнее — для шапки панели */
    HICON oldHdr = g_hHeaderIcon;
    g_hHeaderIcon = make_feather_icon(status_color(st), S(26));
    if (oldHdr) DestroyIcon(oldHdr);

    wchar_t tip[128];
    int running = 0;
    for (int i = 0; i < g_count; ++i)
        if (g_list[i].status == AP_RUNNING) running++;
    _snwprintf(tip, 128, L"Apache Tray — %d активно / %d всего", running, g_count);
    lstrcpynW(g_nid.szTip, tip, sizeof(g_nid.szTip) / sizeof(wchar_t));

    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);

    if (old) DestroyIcon(old);
}

/* --------------------------- фоновый поток --------------------------- */

static DWORD WINAPI action_thread(LPVOID param) {
    (void)param;
    if (g_pendingInst >= 0 && g_pendingInst < g_count) {
        const ApInstance *inst = &g_list[g_pendingInst];
        switch (g_pendingAct) {
            case ACT_START:   ap_start(inst);   break;
            case ACT_STOP:    ap_stop(inst);    break;
            case ACT_RESTART: ap_restart(inst); break;
        }
    }
    PostMessageW(g_hMain, WM_ACTION_DONE, 0, 0);
    return 0;
}

static void run_action(int instIdx, int act) {
    /* Неблокирующие действия выполняем сразу; операции жизненного цикла —
       в фоновом потоке, чтобы UI не подвисал при старте/остановке службы. */
    if (act == ACT_CONF)     { ap_open_conf(&g_list[instIdx]);     return; }
    if (act == ACT_LOGS)     { ap_open_logs(&g_list[instIdx]);     return; }
    if (act == ACT_WEB)      { ap_open_browser(&g_list[instIdx]);  return; }
    if (act == ACT_SERVICES) { ap_open_services(&g_list[instIdx]); return; }

    if (InterlockedCompareExchange(&g_busy, 1, 0) != 0) return;  /* уже занят */
    g_pendingInst = instIdx;
    g_pendingAct  = act;
    if (g_list[instIdx].status == AP_RUNNING || act == ACT_START)
        g_list[instIdx].status = AP_PARTIAL;   /* оптимистичная обратная связь */
    InvalidateRect(g_hPopup, NULL, FALSE);

    HANDLE t = CreateThread(NULL, 0, action_thread, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else { g_busy = 0; }
}

/* --------------------------- проверка обновлений --------------------- */

static DWORD WINAPI update_thread(LPVOID param) {
    int manual = (int)(INT_PTR)param;
    wchar_t latest[32];
    int available = 0;
    if (update_fetch_latest(latest, 32) &&
        update_version_cmp(latest, APP_VERSION) > 0) {
        lstrcpynW(g_latestVer, latest, 32);
        available = 1;
    }
    PostMessageW(g_hMain, WM_UPD_RESULT, (WPARAM)available, (LPARAM)manual);
    InterlockedExchange(&g_updChecking, 0);
    return 0;
}

/* manual=1 — ручная проверка (покажем «актуально», если нет обновления) */
static void update_check_async(int manual) {
    if (InterlockedCompareExchange(&g_updChecking, 1, 0) != 0) return;
    HANDLE t = CreateThread(NULL, 0, update_thread, (LPVOID)(INT_PTR)manual, 0, NULL);
    if (t) CloseHandle(t);
    else InterlockedExchange(&g_updChecking, 0);
}

/* Спросить согласие и запустить обновление; при согласии приложение выходит. */
static void update_prompt_and_run(void) {
    if (!g_latestVer[0]) return;
    wchar_t msg[256];
    _snwprintf(msg, 256,
               L"Доступна новая версия Apache Tray: %s (у вас %s).\n\n"
               L"Обновить сейчас? Приложение ненадолго закроется и запустится заново.",
               g_latestVer, APP_VERSION);
    int r = MessageBoxW(NULL, msg, L"Обновление Apache Tray",
                        MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND | MB_TOPMOST);
    if (r == IDYES) {
        update_launch();
        DestroyWindow(g_hMain);
    }
}

/* --------------------------- разметка панели ------------------------- */

/* размеры (без масштабирования) */
#define M_W        540
#define M_PAD      14
#define M_HEADER   46
#define M_CARD     140
#define M_GAP      10
#define M_BTN_H    28
#define M_PUBROW   18    /* высота строки одной опубликованной базы 1С */

/* описание кнопки в карточке инстанса */
typedef struct { const wchar_t *t; int act; int w; COLORREF acc; } CardBtn;

static void add_hot(RECT r, int act, int inst, int aux) {
    if (g_hotCount < (int)(sizeof(g_hot)/sizeof(g_hot[0]))) {
        g_hot[g_hotCount].r      = r;
        g_hot[g_hotCount].action = act;
        g_hot[g_hotCount].inst   = inst;
        g_hot[g_hotCount].aux    = aux;
        g_hot[g_hotCount].hot    = 0;
        g_hotCount++;
    }
}

/* Смещение ряда кнопок от верха карточки: путь занимает ~92px, ниже — список
   баз 1С (по строке на базу), затем кнопки. */
static int card_buttons_offset(const ApInstance *in) {
    return S(94) + in->pubCount * S(M_PUBROW) + (in->pubCount ? S(6) : S(4));
}

static int card_height(const ApInstance *in) {
    return card_buttons_offset(in) + S(M_BTN_H) + S(14);
}

static int popup_height(void) {
    if (g_count == 0)
        return S(M_HEADER) + S(M_CARD) + S(M_GAP) + S(M_PAD);
    int y = S(M_HEADER);
    for (int i = 0; i < g_count; ++i)
        y += card_height(&g_list[i]) + S(M_GAP);
    return y + S(M_PAD);
}

static void draw_button(HDC hdc, RECT r, const wchar_t *txt, BOOL hot, COLORREF accent) {
    HBRUSH b = CreateSolidBrush(hot ? COL_BTN_HOT : COL_BTN);
    HPEN   pen = CreatePen(PS_SOLID, 1, COL_BORDER);
    HGDIOBJ ob = SelectObject(hdc, b);
    HGDIOBJ op = SelectObject(hdc, pen);
    RoundRect(hdc, r.left, r.top, r.right, r.bottom, S(6), S(6));
    SelectObject(hdc, ob); SelectObject(hdc, op);
    DeleteObject(b); DeleteObject(pen);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, accent ? accent : COL_TEXT);
    SelectObject(hdc, g_fontSmall);
    DrawTextW(hdc, txt, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

static void paint_popup(HDC hdc, RECT client) {
    g_hotCount = 0;

    /* фон */
    HBRUSH bg = CreateSolidBrush(COL_BG);
    FillRect(hdc, &client, bg);
    DeleteObject(bg);

    SetBkMode(hdc, TRANSPARENT);

    /* заголовок: перо + название */
    if (g_hHeaderIcon)
        DrawIconEx(hdc, S(M_PAD), (S(M_HEADER) - S(26)) / 2, g_hHeaderIcon,
                   S(26), S(26), 0, NULL, DI_NORMAL);

    RECT h = { S(M_PAD) + S(32), 0, client.right - S(M_PAD), S(M_HEADER) };
    SelectObject(hdc, g_fontName);
    SetTextColor(hdc, COL_TEXT);
    DrawTextW(hdc, L"Apache", -1, &h, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    /* кнопка «Обновить» (справа вверху) */
    RECT rb = { client.right - S(M_PAD) - S(84), S(9),
                client.right - S(M_PAD),         S(9) + S(M_BTN_H) };
    draw_button(hdc, rb, L"Обновить", g_hotHover >= 0 && g_hot[g_hotHover].action == ACT_REFRESH, COL_ACCENT);
    add_hot(rb, ACT_REFRESH, -1, 0);

    int y = S(M_HEADER);

    if (g_count == 0) {
        RECT card = { S(M_PAD), y, client.right - S(M_PAD), y + S(M_CARD) };
        HBRUSH cb = CreateSolidBrush(COL_CARD);
        FillRect(hdc, &card, cb); DeleteObject(cb);
        SelectObject(hdc, g_fontBody);
        SetTextColor(hdc, COL_SUBTLE);
        DrawTextW(hdc, L"Apache не найден.\nУстановите службу или запустите httpd.exe.",
                  -1, &card, DT_CENTER | DT_VCENTER);
        return;
    }

    for (int i = 0; i < g_count; ++i) {
        ApInstance *in = &g_list[i];
        RECT card = { S(M_PAD), y, client.right - S(M_PAD), y + card_height(in) };

        /* фон карточки + рамка */
        HBRUSH cb = CreateSolidBrush(COL_CARD);
        HPEN   cp = CreatePen(PS_SOLID, 1, COL_BORDER);
        HGDIOBJ ob = SelectObject(hdc, cb);
        HGDIOBJ op = SelectObject(hdc, cp);
        RoundRect(hdc, card.left, card.top, card.right, card.bottom, S(10), S(10));
        SelectObject(hdc, ob); SelectObject(hdc, op);
        DeleteObject(cb); DeleteObject(cp);

        int cx = card.left + S(14);
        int cy = card.top + S(12);

        /* точка статуса */
        COLORREF sc = status_color(in->status);
        HBRUSH db = CreateSolidBrush(sc);
        HPEN   dp = CreatePen(PS_SOLID, 1, sc);
        ob = SelectObject(hdc, db); op = SelectObject(hdc, dp);
        Ellipse(hdc, cx, cy + S(3), cx + S(12), cy + S(15));
        SelectObject(hdc, ob); SelectObject(hdc, op);
        DeleteObject(db); DeleteObject(dp);

        /* имя */
        RECT rn = { cx + S(20), cy, card.right - S(14), cy + S(20) };
        SelectObject(hdc, g_fontName);
        SetTextColor(hdc, COL_TEXT);
        DrawTextW(hdc, in->displayName, -1, &rn, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        /* строка с деталями: тип · статус · порты */
        wchar_t portbuf[64] = L"";
        if (in->portCount == 0) lstrcpynW(portbuf, L"—", 64);
        for (int p = 0; p < in->portCount; ++p) {
            wchar_t t[12];
            _snwprintf(t, 12, p ? L", %d" : L"%d", in->ports[p]);
            wcsncat(portbuf, t, 63 - wcslen(portbuf));
        }
        const wchar_t *kindTxt = in->kind == AP_KIND_SERVICE ? L"Служба" : L"Процесс";
        const wchar_t *archTxt = in->bits == 64 ? L"x64" : (in->bits == 32 ? L"x86" : NULL);

        wchar_t detail[200];
        if (archTxt)
            _snwprintf(detail, 200, L"%s  ·  %s  ·  %s  ·  порт: %s",
                       kindTxt, archTxt, status_text(in->status), portbuf);
        else
            _snwprintf(detail, 200, L"%s  ·  %s  ·  порт: %s",
                       kindTxt, status_text(in->status), portbuf);

        RECT rd = { cx + S(20), cy + S(24), card.right - S(14), cy + S(42) };
        SelectObject(hdc, g_fontBody);
        SetTextColor(hdc, COL_SUBTLE);
        DrawTextW(hdc, detail, -1, &rd, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        /* строка про модуль веб-сервера 1С */
        wchar_t line1c[200];
        if (in->has1c) {
            if (in->ver1c[0])
                _snwprintf(line1c, 200, L"Модуль 1С: %s  ·  версия %s",
                           in->mod1cName, in->ver1c);
            else
                _snwprintf(line1c, 200, L"Модуль 1С: %s", in->mod1cName);
        } else {
            lstrcpynW(line1c, L"Модуль 1С: не подключён", 200);
        }
        RECT r1c = { cx + S(20), cy + S(44), card.right - S(14), cy + S(62) };
        SelectObject(hdc, g_fontBody);
        SetTextColor(hdc, in->has1c ? COL_TEXT : COL_SUBTLE);
        DrawTextW(hdc, line1c, -1, &r1c, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        /* строка с путём */
        RECT rp = { cx + S(20), cy + S(64), card.right - S(14), cy + S(80) };
        SelectObject(hdc, g_fontSmall);
        SetTextColor(hdc, COL_SUBTLE);
        DrawTextW(hdc, in->exePath, -1, &rp, DT_LEFT | DT_SINGLELINE | DT_PATH_ELLIPSIS);

        /* список опубликованных баз 1С — каждая строка кликабельна (открыть в браузере) */
        for (int b = 0; b < in->pubCount; ++b) {
            Pub1c *pb = &in->pubs[b];
            int ry = card.top + S(94) + b * S(M_PUBROW);
            RECT row = { cx + S(2), ry, card.right - S(12), ry + S(M_PUBROW) };

            int hotRow = (g_hotHover >= 0 && g_hot[g_hotHover].action == ACT_OPENBASE
                          && g_hot[g_hotHover].inst == i && g_hot[g_hotHover].aux == b);
            if (hotRow) {
                HBRUSH hb = CreateSolidBrush(COL_BTN_HOT);
                FillRect(hdc, &row, hb);
                DeleteObject(hb);
            }

            wchar_t line[320];
            _snwprintf(line, 320, L"▸ %s  —  %s%s",
                       pb->base[0] ? pb->base : L"(без имени)",
                       pb->isFile ? L"" : L"сервер: ",
                       pb->target);
            RECT rt = { row.left + S(10), ry, row.right, ry + S(M_PUBROW) };
            SelectObject(hdc, g_fontSmall);
            SetTextColor(hdc, hotRow ? COL_ACCENT : COL_TEXT);
            DrawTextW(hdc, line, -1, &rt, DT_LEFT | DT_SINGLELINE | DT_PATH_ELLIPSIS);

            add_hot(row, ACT_OPENBASE, i, b);
        }

        /* ряд кнопок */
        int by = card.top + card_buttons_offset(in);
        int bx = cx;
        BOOL running = (in->status == AP_RUNNING);

        CardBtn btns[6];
        int nb = 0;
        btns[nb++] = (CardBtn){ running ? L"Стоп" : L"Старт",
                                running ? ACT_STOP : ACT_START, 66,
                                running ? COL_TEXT : COL_GREEN };
        btns[nb++] = (CardBtn){ L"Рестарт", ACT_RESTART, 76, COL_ACCENT };
        btns[nb++] = (CardBtn){ L"Конфиг",  ACT_CONF,    70, COL_TEXT };
        btns[nb++] = (CardBtn){ L"Логи",    ACT_LOGS,    56, COL_TEXT };
        btns[nb++] = (CardBtn){ L"Сайт",    ACT_WEB,     56, COL_TEXT };
        /* «Службы» имеет смысл только для инстанса-службы */
        if (in->kind == AP_KIND_SERVICE)
            btns[nb++] = (CardBtn){ L"Службы", ACT_SERVICES, 72, COL_TEXT };

        for (int k = 0; k < nb; ++k) {
            RECT r = { bx, by, bx + S(btns[k].w), by + S(M_BTN_H) };
            int hotThis = 0;
            if (g_hotHover >= 0 && g_hot[g_hotHover].action == btns[k].act
                && g_hot[g_hotHover].inst == i) hotThis = 1;
            draw_button(hdc, r, btns[k].t, hotThis, btns[k].acc);
            add_hot(r, btns[k].act, i, 0);
            bx += S(btns[k].w) + S(6);
        }

        y += card_height(in) + S(M_GAP);
    }
}

/* ----------------------------- окно панели --------------------------- */

static void position_popup(void) {
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int w = S(M_W);
    int hgt = popup_height();
    int maxH = wa.bottom - wa.top - S(16);
    if (hgt > maxH) hgt = maxH;

    int gap = S(8);

    /* Панель задач (а с ней и трей) может быть у любого края экрана.
       Узнаём её край и открываем панель рядом с треем, а не всегда внизу. */
    APPBARDATA abd;
    ZeroMemory(&abd, sizeof(abd));
    abd.cbSize = sizeof(abd);
    UINT edge = ABE_BOTTOM;
    if (SHAppBarMessage(ABM_GETTASKBARPOS, &abd))
        edge = abd.uEdge;

    int x, y;
    switch (edge) {
        case ABE_TOP:                                        /* трей сверху справа */
            x = wa.right - w - gap;  y = wa.top + gap;               break;
        case ABE_LEFT:                                       /* трей снизу слева   */
            x = wa.left + gap;       y = wa.bottom - hgt - gap;      break;
        case ABE_RIGHT:                                      /* трей снизу справа  */
            x = wa.right - w - gap;  y = wa.bottom - hgt - gap;      break;
        case ABE_BOTTOM:                                     /* трей снизу справа  */
        default:
            x = wa.right - w - gap;  y = wa.bottom - hgt - gap;      break;
    }
    SetWindowPos(g_hPopup, HWND_TOPMOST, x, y, w, hgt, SWP_NOACTIVATE);
}

static void show_popup(void) {
    refresh_data();
    position_popup();
    ShowWindow(g_hPopup, SW_SHOW);
    SetForegroundWindow(g_hPopup);
    InvalidateRect(g_hPopup, NULL, TRUE);
}

static void hide_popup(void) {
    ShowWindow(g_hPopup, SW_HIDE);
}

static int hit_test(int x, int y) {
    POINT p = { x, y };
    for (int i = 0; i < g_hotCount; ++i)
        if (PtInRect(&g_hot[i].r, p)) return i;
    return -1;
}

static LRESULT CALLBACK PopupProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);

            /* двойная буферизация против мерцания */
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
            HGDIOBJ old = SelectObject(mem, bmp);
            paint_popup(mem, rc);
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);

            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            int h = hit_test(LOWORD(lp), HIWORD(lp));
            if (h != g_hotHover) {
                g_hotHover = h;
                InvalidateRect(hwnd, NULL, FALSE);
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (g_hotHover != -1) { g_hotHover = -1; InvalidateRect(hwnd, NULL, FALSE); }
            return 0;

        case WM_LBUTTONUP: {
            int h = hit_test(LOWORD(lp), HIWORD(lp));
            if (h >= 0) {
                int act  = g_hot[h].action;
                int inst = g_hot[h].inst;
                if (act == ACT_REFRESH) {
                    show_popup();
                } else if (act == ACT_OPENBASE && inst >= 0) {
                    ap_open_publication(&g_list[inst], g_hot[h].aux);
                } else if (inst >= 0) {
                    run_action(inst, act);
                }
            }
            return 0;
        }

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) hide_popup();
            return 0;

        case WM_CLOSE:
            hide_popup();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ------------------------------ меню трея ---------------------------- */

static void show_tray_menu(void) {
    POINT pt; GetCursorPos(&pt);
    HMENU m = CreatePopupMenu();

    AppendMenuW(m, MF_STRING, IDM_REFRESH, L"Обновить список");

    /* пункт обновления приложения появляется, только когда релиз новее */
    if (g_latestVer[0]) {
        wchar_t item[64];
        _snwprintf(item, 64, L"⬇ Обновить до v%s", g_latestVer);
        AppendMenuW(m, MF_STRING, IDM_UPDATE, item);
    }
    AppendMenuW(m, MF_STRING, IDM_CHECKUPD, L"Проверить обновления");

    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING | (autostart_is_enabled() ? MF_CHECKED : 0),
                IDM_AUTOSTART, L"Автозапуск при входе");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_EXIT, L"Выход");

    SetForegroundWindow(g_hMain);   /* нужно, чтобы меню корректно закрывалось */
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                             pt.x, pt.y, 0, g_hMain, NULL);
    DestroyMenu(m);

    switch (cmd) {
        case IDM_REFRESH:
            refresh_data(); update_tray();
            break;
        case IDM_UPDATE:
            update_prompt_and_run();
            break;
        case IDM_CHECKUPD:
            update_check_async(1);
            break;
        case IDM_AUTOSTART:
            if (autostart_is_enabled()) autostart_disable();
            else                        autostart_enable();
            break;
        case IDM_EXIT:
            DestroyWindow(g_hMain);
            break;
    }
}

/* ------------------------------ главное окно ------------------------- */

static LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_TRAYICON:
            switch (LOWORD(lp)) {
                case WM_LBUTTONUP:
                    if (IsWindowVisible(g_hPopup)) hide_popup();
                    else                           show_popup();
                    return 0;
                case WM_RBUTTONUP:
                case WM_CONTEXTMENU:
                    show_tray_menu();
                    return 0;
                case NIN_BALLOONUSERCLICK:   /* клик по уведомлению об обновлении */
                    update_prompt_and_run();
                    return 0;
            }
            return 0;

        case WM_ACTION_DONE:
            g_busy = 0;
            refresh_data();
            update_tray();
            if (IsWindowVisible(g_hPopup))
                InvalidateRect(g_hPopup, NULL, TRUE);
            return 0;

        case WM_UPD_RESULT: {
            int available = (int)wp;
            int manual    = (int)lp;
            if (available) {
                /* всплывающее уведомление в трее */
                NOTIFYICONDATAW n = g_nid;
                n.uFlags      = NIF_INFO;
                n.dwInfoFlags = NIIF_INFO;
                lstrcpynW(n.szInfoTitle, L"Apache Tray — доступно обновление",
                          sizeof(n.szInfoTitle)/sizeof(wchar_t));
                _snwprintf(n.szInfo, sizeof(n.szInfo)/sizeof(wchar_t),
                           L"Версия %s. Нажмите здесь или пункт меню «Обновить», чтобы обновиться.",
                           g_latestVer);
                Shell_NotifyIconW(NIM_MODIFY, &n);
            } else if (manual) {
                MessageBoxW(NULL, L"У вас установлена последняя версия.",
                            L"Apache Tray", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST);
            }
            return 0;
        }

        case WM_TIMER:
            if (wp == TIMER_REFRESH && !g_busy) {
                refresh_data();
                update_tray();
                if (IsWindowVisible(g_hPopup))
                    InvalidateRect(g_hPopup, NULL, FALSE);
            } else if (wp == TIMER_UPDATE) {
                update_check_async(0);
            }
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, TIMER_REFRESH);
            KillTimer(hwnd, TIMER_UPDATE);
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ----------------------------- инициализация ------------------------- */

static void init_fonts(void) {
    HDC dc = GetDC(NULL);
    g_scale = GetDeviceCaps(dc, LOGPIXELSX) / 96.0;
    ReleaseDC(NULL, dc);

    int base = S(9) * 10;   /* размер в пунктах не используем — задаём высоту в пикселях */
    (void)base;
    int hName  = -S(15);
    int hBody  = -S(13);
    int hSmall = -S(12);

    g_fontName  = CreateFontW(hName, 0,0,0, FW_SEMIBOLD, 0,0,0,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontBody  = CreateFontW(hBody, 0,0,0, FW_NORMAL, 0,0,0,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontSmall = CreateFontW(hSmall, 0,0,0, FW_NORMAL, 0,0,0,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, PWSTR cmd, int show) {
    (void)hPrev; (void)cmd; (void)show;
    g_hInst = hInst;

    /* один экземпляр */
    HANDLE mtx = CreateMutexW(NULL, TRUE, L"ApacheTray_SingleInstance_Mutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    init_fonts();

    /* скрытое окно-приёмник сообщений */
    WNDCLASSW wc = {0};
    wc.lpfnWndProc   = MainProc;
    wc.hInstance     = hInst;
    wc.lpszClassName = L"ApacheTrayMainWnd";
    RegisterClassW(&wc);
    g_hMain = CreateWindowExW(0, wc.lpszClassName, L"ApacheTray",
                              0, 0, 0, 0, 0, HWND_MESSAGE, NULL, hInst, NULL);

    /* окно панели (без рамки, tool window — чтобы не мелькало на панели задач) */
    WNDCLASSW pc = {0};
    pc.lpfnWndProc   = PopupProc;
    pc.hInstance     = hInst;
    pc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    pc.lpszClassName = L"ApacheTrayPopupWnd";
    RegisterClassW(&pc);
    g_hPopup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                               pc.lpszClassName, L"Apache",
                               WS_POPUP, 0, 0, S(M_W), S(200),
                               NULL, NULL, hInst, NULL);

    /* стартовые данные + иконка в трее */
    refresh_data();

    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize           = sizeof(g_nid);
    g_nid.hWnd             = g_hMain;
    g_nid.uID              = ID_TRAY;
    g_nid.uFlags           = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_hTrayIcon            = make_feather_icon(status_color(ap_overall_status(g_list, g_count)),
                                               GetSystemMetrics(SM_CXSMICON));
    g_nid.hIcon            = g_hTrayIcon;
    lstrcpynW(g_nid.szTip, L"Apache Tray", sizeof(g_nid.szTip)/sizeof(wchar_t));
    Shell_NotifyIconW(NIM_ADD, &g_nid);
    update_tray();

    SetTimer(g_hMain, TIMER_REFRESH, 5000, NULL);

    /* проверка обновлений: при старте и далее раз в 6 часов */
    SetTimer(g_hMain, TIMER_UPDATE, 6 * 60 * 60 * 1000, NULL);
    update_check_async(0);

    /* --show / --panel: открыть панель сразу (удобно для проверки) */
    if (cmd && (wcsstr(cmd, L"--show") || wcsstr(cmd, L"--panel")))
        show_popup();

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    if (g_hTrayIcon)   DestroyIcon(g_hTrayIcon);
    if (g_hHeaderIcon) DestroyIcon(g_hHeaderIcon);
    DeleteObject(g_fontName); DeleteObject(g_fontBody); DeleteObject(g_fontSmall);
    ReleaseMutex(mtx);
    return 0;
}
