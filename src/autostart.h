#ifndef APACHE_TRAY_AUTOSTART_H
#define APACHE_TRAY_AUTOSTART_H

#include <windows.h>

/* Автозапуск реализован как задача Планировщика, запускаемая при входе в
   систему с наивысшими правами. Это единственный способ автоматически
   запускать elevated-приложение при входе без запроса UAC каждый раз. */

BOOL autostart_is_enabled(void);
BOOL autostart_enable(void);
BOOL autostart_disable(void);

#endif /* APACHE_TRAY_AUTOSTART_H */
