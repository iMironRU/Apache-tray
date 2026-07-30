#ifndef APACHE_TRAY_UPDATE_H
#define APACHE_TRAY_UPDATE_H

#include <windows.h>

/* Спросить у GitHub последний релиз. При успехе кладёт версию (без ведущей
   'v', например "1.2.0") в outVer и возвращает TRUE. Сетевой вызов —
   выполнять в фоновом потоке. */
BOOL update_fetch_latest(wchar_t *outVer, int len);

/* Сравнить точечные версии ("1.2.0"): <0 если a<b, 0 если равны, >0 если a>b. */
int update_version_cmp(const wchar_t *a, const wchar_t *b);

/* Запустить веб-установщик (скачает свежий exe и перезапустит приложение).
   Само приложение после этого следует закрыть. */
void update_launch(void);

#endif /* APACHE_TRAY_UPDATE_H */
