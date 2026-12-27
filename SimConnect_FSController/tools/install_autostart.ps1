<#
.SYNOPSIS
  PCクライアントを、MSFS 2024の起動と同時に自動で起動するように設定する。
.DESCRIPTION
  Releaseをビルドし、exeを %LOCALAPPDATA%\FSController へコピーして、MSFSの exe.xml に登録する。
  exe.xml に他のアドオンの項目があれば残す。書き換える前の exe.xml は exe.xml.bak に残す。
  -Uninstall で、exe.xml から本機の項目を消し、コピーしたexe(とログ)も消す。
  Claudeのアプリからではなく、通常のPowerShellで実行すること(AppData配下への書き込みがMSFSから見えないことがあるため)。
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File SimConnect_FSController\tools\install_autostart.ps1
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File SimConnect_FSController\tools\install_autostart.ps1 -Uninstall
#>
param(
    [switch]$Uninstall,
    [switch]$NoBuild,                                              # ビルド済みのexeをそのまま使う
    [string[]]$SimDir,                                             # exe.xml を置くフォルダ。省略するとSteam版・Store版を探す
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA 'FSController')
)
$ErrorActionPreference = 'Stop'

$AddonName = 'FSController'
$ExeName = 'SimConnect_FSController.exe'
$InstalledExe = Join-Path $InstallDir $ExeName
$ProjectDir = Split-Path $PSScriptRoot -Parent
$Sln = Join-Path $ProjectDir 'SimConnect_FSController.sln'
$BuiltExe = Join-Path $ProjectDir "x64\Release\$ExeName"

if (-not $SimDir) {
    # MSFS 2024の設定フォルダ(Steam版、Microsoft Store版)。UserCfg.opt があるものだけを使う
    $candidates = @(
        (Join-Path $env:APPDATA 'Microsoft Flight Simulator 2024'),
        (Join-Path $env:LOCALAPPDATA 'Packages\Microsoft.Limitless_8wekyb3d8bbwe\LocalCache')
    )
    $SimDir = @($candidates | Where-Object { Test-Path (Join-Path $_ 'UserCfg.opt') })
    if ($SimDir.Count -eq 0) {
        throw "MSFS 2024の設定フォルダが見つからない: $($candidates -join ', ')"
    }
}
if ($InstalledExe -match '[^\x20-\x7e]') {
    throw "exe.xml は Windows-1252 なので、ASCII以外を含むパスは書けない: $InstalledExe (-InstallDir で別の場所を指定する)"
}

function Stop-InstalledClient {
    Get-Process ($ExeName -replace '\.exe$', '') -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -eq $InstalledExe } |
        ForEach-Object {
            Write-Host "動作中のクライアントを終了する (PID $($_.Id))"
            Stop-Process -Id $_.Id -Force
            $_.WaitForExit()
        }
}

function Invoke-ReleaseBuild {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $msbuild = & $vswhere -latest -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
    if (-not $msbuild) {
        throw 'MSBuildが見つからない(Visual Studio 2022が必要)'
    }
    & $msbuild $Sln /p:Configuration=Release /p:Platform=x64 /m /v:minimal /nologo
    if ($LASTEXITCODE -ne 0) {
        throw 'ビルドに失敗した'
    }
}

function Read-ExeXml([string]$path) {
    $xml = New-Object xml
    if (Test-Path $path) {
        $xml.Load($path)
    } else {
        $xml.LoadXml(@'
<?xml version="1.0" encoding="Windows-1252"?>
<SimBase.Document Type="SimConnect" version="1,0">
  <Descr>Auto launch external applications on MSFS start</Descr>
  <Filename>exe.xml</Filename>
  <Disabled>False</Disabled>
  <Launch.ManualLoad>False</Launch.ManualLoad>
</SimBase.Document>
'@)
    }
    return $xml
}

function Save-ExeXml([xml]$xml, [string]$path) {
    if (Test-Path $path) {
        Copy-Item $path "$path.bak" -Force
    }
    $settings = New-Object System.Xml.XmlWriterSettings
    $settings.Indent = $true
    $settings.Encoding = [System.Text.Encoding]::GetEncoding(1252)
    $writer = [System.Xml.XmlWriter]::Create($path, $settings)
    try {
        $xml.Save($writer)
    } finally {
        $writer.Close()
    }
}

function Remove-Addon([xml]$xml) {
    foreach ($node in @($xml.DocumentElement.SelectNodes("Launch.Addon[Name='$AddonName']"))) {
        [void]$node.ParentNode.RemoveChild($node)
    }
}

function Add-Addon([xml]$xml) {
    $addon = $xml.CreateElement('Launch.Addon')
    foreach ($pair in @(@('Name', $AddonName), @('Disabled', 'False'), @('Path', $InstalledExe))) {
        $element = $xml.CreateElement($pair[0])
        $element.InnerText = $pair[1]
        [void]$addon.AppendChild($element)
    }
    [void]$xml.DocumentElement.AppendChild($addon)
}

if ($Uninstall) {
    Stop-InstalledClient
    foreach ($dir in $SimDir) {
        $path = Join-Path $dir 'exe.xml'
        if (Test-Path $path) {
            $xml = Read-ExeXml $path
            Remove-Addon $xml
            Save-ExeXml $xml $path
            Write-Host "exe.xml から外した: $path"
        }
    }
    if (Test-Path $InstallDir) {
        Remove-Item $InstallDir -Recurse -Force
        Write-Host "消した: $InstallDir"
    }
    return
}

if (-not $NoBuild) {
    Invoke-ReleaseBuild
}
if (-not (Test-Path $BuiltExe)) {
    throw "ビルドしたexeが無い: $BuiltExe"
}
Stop-InstalledClient
New-Item -ItemType Directory -Force $InstallDir | Out-Null
Copy-Item $BuiltExe $InstallDir -Force
Write-Host "コピーした: $InstalledExe"
foreach ($dir in $SimDir) {
    $path = Join-Path $dir 'exe.xml'
    $xml = Read-ExeXml $path
    Remove-Addon $xml
    Add-Addon $xml
    Save-ExeXml $xml $path
    Write-Host "exe.xml に登録した: $path"
}
Write-Host "次にMSFSを起動すると、クライアントも起動する。ログ: $([IO.Path]::ChangeExtension($InstalledExe, '.log'))"
