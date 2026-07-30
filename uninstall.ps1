# Удаление Apache Tray с текущего компьютера.
#   powershell -ExecutionPolicy Bypass -File uninstall.ps1
# Скрипт сам поднимет права администратора.

$ErrorActionPreference = 'Stop'
$AppName = 'ApacheTray'

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Definition

# --- самоподнятие прав ---
$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$pr = New-Object Security.Principal.WindowsPrincipal($id)
if (-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    $me = Join-Path $ScriptDir 'uninstall.ps1'
    $a  = @('-NoProfile','-ExecutionPolicy','Bypass','-File',('"{0}"' -f $me))
    Start-Process powershell.exe -Verb RunAs -ArgumentList $a
    return
}

# остановить приложение
Get-Process $AppName -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 400

# убрать автозапуск
schtasks /Delete /TN $AppName /F 2>$null | Out-Null
Write-Host "Автозапуск удалён"

# убрать ярлык
$lnkPath = Join-Path ([Environment]::GetFolderPath('CommonPrograms')) ("{0}.lnk" -f $AppName)
if (Test-Path $lnkPath) { Remove-Item $lnkPath -Force; Write-Host "Ярлык удалён" }

# убрать каталог
$dest = Join-Path $env:ProgramFiles $AppName
if (Test-Path $dest) { Remove-Item $dest -Recurse -Force; Write-Host "Удалён каталог $dest" }

Write-Host ""
Write-Host "Готово. Apache Tray удалён."
