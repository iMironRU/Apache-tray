# Установка Apache Tray на текущий компьютер.
# Запуск (правый клик -> «Выполнить с помощью PowerShell») или:
#   powershell -ExecutionPolicy Bypass -File install.ps1
# Скрипт сам поднимет права администратора.
#
# Ключи:
#   -NoAutostart  — не создавать автозапуск при входе
#   -NoLaunch     — не запускать приложение после установки

param(
    [switch]$NoAutostart,
    [switch]$NoLaunch
)

$ErrorActionPreference = 'Stop'
$AppName = 'ApacheTray'
$ExeName = 'ApacheTray.exe'

# каталог скрипта (совместимо с PowerShell 2.0 на Windows 7)
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Definition

# --- самоподнятие прав ---
$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$pr = New-Object Security.Principal.WindowsPrincipal($id)
if (-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host "Требуются права администратора — перезапуск через UAC..."
    $me = Join-Path $ScriptDir 'install.ps1'
    $a  = @('-NoProfile','-ExecutionPolicy','Bypass','-File',('"{0}"' -f $me))
    if ($NoAutostart) { $a += '-NoAutostart' }
    if ($NoLaunch)    { $a += '-NoLaunch' }
    Start-Process powershell.exe -Verb RunAs -ArgumentList $a
    return
}

# --- источник ---
$src = Join-Path $ScriptDir $ExeName
if (-not (Test-Path $src)) {
    throw "Рядом со скриптом нет $ExeName. Положите install.ps1 и $ExeName в одну папку."
}

# --- назначение ---
$dest = Join-Path $env:ProgramFiles $AppName
New-Item -ItemType Directory -Force -Path $dest | Out-Null
$target = Join-Path $dest $ExeName

# остановить работающий экземпляр, чтобы файл не был занят
Get-Process $AppName -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 400

Copy-Item $src $target -Force
Write-Host "Скопировано: $target"

# --- автозапуск при входе (задача Планировщика с наивысшими правами) ---
if (-not $NoAutostart) {
    schtasks /Create /TN $AppName /TR ('"{0}"' -f $target) /SC ONLOGON /RL HIGHEST /F | Out-Null
    Write-Host "Автозапуск при входе: включён"
}

# --- ярлык в меню Пуск (для всех пользователей) ---
$lnkPath = Join-Path ([Environment]::GetFolderPath('CommonPrograms')) ("{0}.lnk" -f $AppName)
$sh  = New-Object -ComObject WScript.Shell
$lnk = $sh.CreateShortcut($lnkPath)
$lnk.TargetPath       = $target
$lnk.WorkingDirectory = $dest
$lnk.Description       = 'Apache Tray'
$lnk.Save()
Write-Host "Ярлык в меню Пуск создан"

# --- запуск ---
if (-not $NoLaunch) {
    Start-Process $target
    Write-Host "Запущено. Ищите перо в системном трее."
}

Write-Host ""
Write-Host "Готово. Установлено в: $dest"
