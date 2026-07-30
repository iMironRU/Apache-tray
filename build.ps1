# Сборка Apache Tray в x86 (Win7+) исполняемый файл без зависимостей.
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

$CC = "i686-w64-mingw32-gcc"
$RC = "i686-w64-mingw32-windres"

$flags = "-municode -O2 -s -mwindows -D_WIN32_WINNT=0x0601 -DWINVER=0x0601 -Isrc"
$libs  = "-lcomctl32 -lgdi32 -luser32 -lshell32 -ladvapi32 -liphlpapi -lws2_32 -lole32 -lversion -lwininet -lm"

Write-Host "[1/3] генерация app.ico"
& $CC -O2 -o makeicon.exe tools/makeicon.c -lgdi32 -lm
if ($LASTEXITCODE -ne 0) { throw "makeicon build failed" }
& .\makeicon.exe app.ico
if ($LASTEXITCODE -ne 0) { throw "makeicon run failed" }
Remove-Item makeicon.exe -Force

Write-Host "[2/3] ресурсы"
& $RC -i resource.rc -o resource_rc.o -O coff
if ($LASTEXITCODE -ne 0) { throw "windres failed" }

Write-Host "[3/3] линковка ApacheTray.exe (x86)"
& $CC $flags.Split(" ") -o ApacheTray.exe src/tray.c src/apache.c src/autostart.c src/update.c resource_rc.o $libs.Split(" ")
if ($LASTEXITCODE -ne 0) { throw "gcc failed" }

Write-Host "готово -> ApacheTray.exe"
