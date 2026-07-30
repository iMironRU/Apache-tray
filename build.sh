#!/usr/bin/env bash
# Сборка Apache Tray в x86 (Win7+) исполняемый файл без зависимостей.
set -e
cd "$(dirname "$0")"

CC=${CC:-i686-w64-mingw32-gcc}
RC=${RC:-i686-w64-mingw32-windres}

FLAGS="-municode -O2 -s -mwindows -D_WIN32_WINNT=0x0601 -DWINVER=0x0601 -Isrc"
LIBS="-lcomctl32 -lgdi32 -luser32 -lshell32 -ladvapi32 -liphlpapi -lws2_32 -lole32 -lversion -lwininet -lm"

echo "[1/3] генерация app.ico"
"$CC" -O2 -o makeicon.exe tools/makeicon.c -lgdi32 -lm
./makeicon.exe app.ico
rm -f makeicon.exe

echo "[2/3] ресурсы"
"$RC" -i resource.rc -o resource_rc.o -O coff

echo "[3/3] линковка ApacheTray.exe (x86)"
"$CC" $FLAGS -o ApacheTray.exe \
    src/tray.c src/apache.c src/autostart.c src/update.c resource_rc.o $LIBS

echo "готово -> ApacheTray.exe"
