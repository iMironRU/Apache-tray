/* Проверка update_fetch_latest / update_version_cmp вживую. */
#include <stdio.h>
#include "../src/update.h"
#include "../src/version.h"

int wmain(void) {
    wchar_t v[32];
    if (update_fetch_latest(v, 32)) {
        int c = update_version_cmp(v, APP_VERSION);
        wprintf(L"latest=%s  local=%s  cmp=%d  (%s)\n",
                v, APP_VERSION, c,
                c > 0 ? L"есть обновление" : (c == 0 ? L"актуально" : L"локальная новее"));
    } else {
        wprintf(L"fetch FAILED\n");
    }
    return 0;
}
