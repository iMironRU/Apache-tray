#ifndef APACHE_TRAY_APACHE_H
#define APACHE_TRAY_APACHE_H

#include <windows.h>

#define AP_MAX_INSTANCES 32
#define AP_MAX_PORTS     16
#define AP_MAX_PUBS      32

/* Опубликованная база 1С (из default.vrd). */
typedef struct {
    wchar_t base[128];        /* виртуальный путь публикации, напр. /mybase   */
    wchar_t target[MAX_PATH]; /* файловая база (путь) или "Srvr\Ref" серверной */
    BOOL    isFile;           /* TRUE — файловая, FALSE — серверная            */
} Pub1c;

typedef enum {
    AP_STOPPED = 0,
    AP_RUNNING = 1,
    AP_PARTIAL = 2,   /* переходное состояние (ожидание старта/стопа) */
    AP_UNKNOWN = 3
} ApStatus;

typedef enum {
    AP_KIND_SERVICE = 0,   /* установлен как служба Windows (управляется через SCM) */
    AP_KIND_PROCESS = 1    /* отдельный httpd.exe, не оформленный как служба        */
} ApKind;

typedef struct {
    ApKind    kind;
    wchar_t   serviceName[256];        /* имя ключа в SCM, пусто для отдельного процесса */
    wchar_t   displayName[256];        /* человекочитаемая подпись                       */
    wchar_t   exePath[MAX_PATH];       /* полный путь к httpd.exe                        */
    wchar_t   serverRoot[MAX_PATH];    /* вычисленный ServerRoot (по возможности)        */
    wchar_t   confPath[MAX_PATH];      /* вычисленный httpd.conf (по возможности)        */
    DWORD     pid;                     /* pid основного процесса, 0 если не запущен      */
    ApStatus  status;
    int       ports[AP_MAX_PORTS];
    int       portCount;

    int       bits;                    /* разрядность httpd.exe: 32, 64 или 0 (неизвестно) */
    BOOL      has1c;                   /* подключён ли модуль веб-сервера 1С               */
    wchar_t   mod1cName[64];           /* имя dll модуля 1С, напр. wsap24.dll              */
    wchar_t   ver1c[64];               /* версия 1С, напр. 8.3.24.1548                     */

    Pub1c     pubs[AP_MAX_PUBS];       /* опубликованные базы 1С */
    int       pubCount;
} ApInstance;

/* Найти все инстансы Apache (сначала службы, потом отдельные процессы).
   Заполняет до AP_MAX_INSTANCES записей, возвращает их количество. */
int  ap_enumerate(ApInstance *out, int max);

/* Общий статус для иконки в трее по всем инстансам. */
ApStatus ap_overall_status(const ApInstance *list, int count);

/* Управление жизненным циклом. Возвращают TRUE при успехе. Могут ненадолго
   блокироваться, ожидая нужного состояния службы/процесса. */
BOOL ap_start(const ApInstance *inst);
BOOL ap_stop(const ApInstance *inst);
BOOL ap_restart(const ApInstance *inst);

/* Быстрые открытия. */
void ap_open_conf(const ApInstance *inst);
void ap_open_logs(const ApInstance *inst);
void ap_open_browser(const ApInstance *inst);
void ap_open_services(const ApInstance *inst);

/* Открыть опубликованную базу 1С в браузере (http://localhost:порт/base). */
void ap_open_publication(const ApInstance *inst, int pubIndex);

#endif /* APACHE_TRAY_APACHE_H */
