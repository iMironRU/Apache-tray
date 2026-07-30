# Apache Tray — веб-установщик «в одну команду».
#
#   irm https://raw.githubusercontent.com/iMironRU/Apache-tray/main/install-web.ps1 | iex
#
# Качает свежий ApacheTray.exe из GitHub Releases, ставит в Program Files,
# включает автозапуск при входе, создаёт ярлык и запускает. Сам поднимает права.
# Требуется PowerShell 3.0+ (для очень старых Win7 без обновлений используйте
# локальный install.ps1 рядом с exe).

$ErrorActionPreference = 'Stop'
$AppName = 'ApacheTray'
$ExeName = 'ApacheTray.exe'
$ExeUrl  = 'https://github.com/iMironRU/Apache-tray/releases/latest/download/ApacheTray.exe'
$SelfUrl = 'https://raw.githubusercontent.com/iMironRU/Apache-tray/main/install-web.ps1'

# GitHub требует TLS 1.2
try { [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12 } catch {}

# --- самоподнятие прав: скачиваем себя во временный файл и перезапускаем через UAC ---
$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$pr = New-Object Security.Principal.WindowsPrincipal($id)
if (-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host "Требуются права администратора — перезапуск через UAC..."
    $tmp = Join-Path $env:TEMP 'ApacheTray-install.ps1'
    Invoke-WebRequest $SelfUrl -OutFile $tmp -UseBasicParsing
    # Сам файл в репозитории без BOM (иначе irm|iex спотыкается о BOM в первой
    # строке). Но при запуске через -File Windows PowerShell без BOM читает
    # кириллицу в 1251 и падает, поэтому временную копию пересохраняем с BOM.
    $selfText = [System.IO.File]::ReadAllText($tmp, [System.Text.Encoding]::UTF8)
    [System.IO.File]::WriteAllText($tmp, $selfText, (New-Object System.Text.UTF8Encoding($true)))
    Start-Process powershell.exe -Verb RunAs -ArgumentList `
        @('-NoProfile','-ExecutionPolicy','Bypass','-File',('"{0}"' -f $tmp))
    return
}

# --- назначение ---
$dest = Join-Path $env:ProgramFiles $AppName
New-Item -ItemType Directory -Force -Path $dest | Out-Null
$target = Join-Path $dest $ExeName

# остановить работающий экземпляр, чтобы файл не был занят
Get-Process $AppName -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 400

Write-Host "Загрузка $ExeName из GitHub Releases..."
Invoke-WebRequest $ExeUrl -OutFile $target -UseBasicParsing
Write-Host "Скачано: $target"

# --- автозапуск при входе ---
schtasks /Create /TN $AppName /TR ('"{0}"' -f $target) /SC ONLOGON /RL HIGHEST /F | Out-Null
Write-Host "Автозапуск при входе: включён"

# --- ярлык в меню Пуск ---
$lnkPath = Join-Path ([Environment]::GetFolderPath('CommonPrograms')) ("{0}.lnk" -f $AppName)
$sh  = New-Object -ComObject WScript.Shell
$lnk = $sh.CreateShortcut($lnkPath)
$lnk.TargetPath       = $target
$lnk.WorkingDirectory = $dest
$lnk.Description       = 'Apache Tray'
$lnk.Save()
Write-Host "Ярлык в меню Пуск создан"

# --- запуск ---
Start-Process $target
Write-Host ""
Write-Host "Готово. Apache Tray установлен в $dest и запущен — ищите перо в трее."
