param(
    [string]$BuildExe = (Join-Path $PSScriptRoot 'build\ArrangeTerminalWindows.exe'),
    [string]$Destination = 'D:\Green Files\ArrangeTerminalWindows',
    [string]$ConfigPath = (Join-Path $PSScriptRoot 'config\ArrangeTerminalWindows.ini'),
    [string]$ShortcutPath = (Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\终端窗口一键排列.lnk'),
    [switch]$SkipShortcut
)

$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $BuildExe -PathType Leaf)) {
    throw "构建产物不存在：$BuildExe。请先在 WSL 运行 ./build.sh。"
}

$resolvedBuildExe = (Resolve-Path -LiteralPath $BuildExe).Path
New-Item -ItemType Directory -Path $Destination -Force | Out-Null

$destinationExe = Join-Path $Destination 'ArrangeTerminalWindows.exe'
$destinationIcon = Join-Path $Destination 'ArrangeTerminalWindows.ico'
$destinationConfig = Join-Path $Destination 'ArrangeTerminalWindows.ini'

Copy-Item -LiteralPath $resolvedBuildExe -Destination $destinationExe -Force
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'resources\ArrangeTerminalWindows.ico') -Destination $destinationIcon -Force

if (-not (Test-Path -LiteralPath $destinationConfig -PathType Leaf)) {
    Copy-Item -LiteralPath $ConfigPath -Destination $destinationConfig
}

if (-not $SkipShortcut) {
    $shortcutDirectory = Split-Path -Parent $ShortcutPath
    New-Item -ItemType Directory -Path $shortcutDirectory -Force | Out-Null
    $shell = New-Object -ComObject WScript.Shell
    $shortcut = $shell.CreateShortcut($ShortcutPath)
    $shortcut.TargetPath = $destinationExe
    $shortcut.Arguments = ''
    $shortcut.WorkingDirectory = $Destination
    $shortcut.IconLocation = "$($destinationExe),0"
    $shortcut.Description = 'Arrange Windows Terminal windows'
    $shortcut.Save()
}

[pscustomobject]@{
    Executable = $destinationExe
    Icon = $destinationIcon
    Config = $destinationConfig
    Shortcut = if ($SkipShortcut) { '(unchanged)' } else { $ShortcutPath }
} | Format-List
