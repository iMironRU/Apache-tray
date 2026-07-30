#include "autostart.h"
#include <stdio.h>

#define TASK_NAME L"ApacheTray"

/* Запустить командную строку скрыто, дождаться завершения и вернуть код
   выхода процесса (или ненулевое значение-маркер, если запуск не удался). */
static DWORD run_hidden_wait(wchar_t *cmdline) {
    STARTUPINFOW si = {0};
    PROCESS_INFORMATION pi = {0};
    si.cb          = sizeof(si);
    si.dwFlags     = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    if (!CreateProcessW(NULL, cmdline, NULL, NULL, FALSE,
                        CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return 0xFFFFFFFF;

    WaitForSingleObject(pi.hProcess, 15000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return code;
}

BOOL autostart_is_enabled(void) {
    wchar_t cmd[512];
    _snwprintf(cmd, 512, L"schtasks /Query /TN \"%s\"", TASK_NAME);
    return run_hidden_wait(cmd) == 0;
}

BOOL autostart_enable(void) {
    wchar_t exe[MAX_PATH];
    if (!GetModuleFileNameW(NULL, exe, MAX_PATH)) return FALSE;

    /* Значение /TR само должно заключать путь к exe в кавычки (из-за пробелов),
       поэтому экранируем внутренние кавычки обратными слэшами. */
    wchar_t cmd[1024];
    _snwprintf(cmd, 1024,
               L"schtasks /Create /TN \"%s\" /TR \"\\\"%s\\\"\" "
               L"/SC ONLOGON /RL HIGHEST /F",
               TASK_NAME, exe);
    return run_hidden_wait(cmd) == 0;
}

BOOL autostart_disable(void) {
    wchar_t cmd[512];
    _snwprintf(cmd, 512, L"schtasks /Delete /TN \"%s\" /F", TASK_NAME);
    return run_hidden_wait(cmd) == 0;
}
