# Builds DeckPult for Windows as a folder and a zip: app-windows\dist\DeckPult-<version>-win-x64.zip (D-049).
# Runs on Windows with Microsoft's .NET 8 SDK and Node.js. Nothing is signed, published or installed.
#
#   powershell -ExecutionPolicy Bypass -File scripts\package-windows.ps1 1.0.0 [-Firmware <folder>] [-Boards <folder>]
#
# -Firmware: the signed update files (*.dpfw, scripts/build-firmware.sh, made where the release key is).
# -Boards:   the images for new boards (scripts/build-board-images.sh); esptool is then packed too.
# Without them the app has no firmware updates or no board set-up, and the script says so.
param(
    [Parameter(Mandatory = $true)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version,
    [string]$Firmware = '',
    [string]$Boards = ''
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

# The Node.js in the app. To update: change the version and take the hash of node-v...-win-x64.zip from
# https://nodejs.org/dist/v<version>/SHASUMS256.txt. The same version as in release-mac.sh.
$NodeVersion = '24.24.0'
$NodeSha256 = '97cde0e6f2bfc44422cdb37ea507ca06f257b8bd70852ee532d44684e46561fc'
# To update: the digest that GitHub shows for esptool-v...-windows-amd64.zip.
$EsptoolVersion = '5.7.0'
$EsptoolSha256 = 'c97911246149141eab535b3a6dd5367cd3c16ba17098bce27ac6af780708c9e9'

$root = Split-Path -Parent $PSScriptRoot
# Absolute before the folder changes.
if ($Firmware) { $Firmware = (Resolve-Path $Firmware).Path }
if ($Boards) { $Boards = (Resolve-Path $Boards).Path }
Set-Location $root
$dist = Join-Path $root 'app-windows\dist'
$cache = Join-Path $dist 'cache'
$app = Join-Path $dist 'DeckPult'
$work = Join-Path $dist 'work'

function Step($text) { Write-Host "`n== $text" }
function Run($folder, [string[]]$command) {
    Push-Location $folder
    try {
        & $command[0] $command[1..($command.Length - 1)]
        if ($LASTEXITCODE -ne 0) { throw "$($command -join ' ') failed in $folder" }
    } finally { Pop-Location }
}
function Get-Checked($url, $sha256) {
    $file = Join-Path $cache (Split-Path -Leaf $url)
    if (-not (Test-Path $file)) {
        Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile "$file.part"
        Move-Item "$file.part" $file
    }
    if ((Get-FileHash $file -Algorithm SHA256).Hash -ne $sha256) { throw "$file is not the expected file; delete it and try again" }
    return $file
}

foreach ($old in $app, $work) { if (Test-Path $old) { Remove-Item -Recurse -Force $old } }
New-Item -ItemType Directory -Force $cache, $work | Out-Null

Step 'Editor, web deck and plugins'
Run 'editor' npm.cmd, ci, --silent
Run 'editor' npm.cmd, run, --silent, build
Run 'tools\virtual-deck' npm.cmd, ci, --silent
Run 'deck-web' npm.cmd, ci, --silent
Run 'deck-web' npm.cmd, run, --silent, build
Run 'plugin-host' npm.cmd, ci, --silent
Run 'plugin-host' npm.cmd, run, --silent, build

Step 'App'
# The build takes editor\dist and plugin-host\dist along (DeckPult.App.csproj).
Run $root dotnet, publish, 'app-windows\src\DeckPult.App', -c, Release, -r, win-x64, --self-contained, "-p:Version=$Version", -p:DebugType=none, -o, $app
Copy-Item -Recurse 'deck-web\dist' (Join-Path $app 'webdeck')

Step "Node.js $NodeVersion"
$nodeName = "node-v$NodeVersion-win-x64"
Expand-Archive (Get-Checked "https://nodejs.org/dist/v$NodeVersion/$nodeName.zip" $NodeSha256) $work
New-Item -ItemType Directory -Force (Join-Path $app 'node'), (Join-Path $app 'licenses') | Out-Null
Copy-Item (Join-Path $work "$nodeName\node.exe") (Join-Path $app 'node\node.exe')
Copy-Item 'LICENSE' (Join-Path $app 'licenses\DeckPult-GPL-3.0.txt')
Copy-Item (Join-Path $work "$nodeName\LICENSE") (Join-Path $app 'licenses\Node.js.txt')
Copy-Item 'editor\node_modules\svelte\LICENSE.md' (Join-Path $app 'licenses\Svelte.txt')

if ($Firmware) {
    Step 'Firmware updates'
    New-Item -ItemType Directory -Force (Join-Path $app 'firmware') | Out-Null
    Copy-Item (Join-Path $Firmware '*.dpfw') (Join-Path $app 'firmware')
} else { Write-Warning 'no -Firmware: this app cannot update decks' }

if ($Boards) {
    Step "New boards and esptool $EsptoolVersion"
    Copy-Item -Recurse $Boards (Join-Path $app 'boards')
    $name = "esptool-v$EsptoolVersion-windows-amd64"
    Expand-Archive (Get-Checked "https://github.com/espressif/esptool/releases/download/v$EsptoolVersion/$name.zip" $EsptoolSha256) (Join-Path $work 'esptool')
    New-Item -ItemType Directory -Force (Join-Path $app 'tools') | Out-Null
    $tool = Get-ChildItem -Recurse (Join-Path $work 'esptool') -Filter 'esptool.exe' | Select-Object -First 1
    Copy-Item $tool.FullName (Join-Path $app 'tools\esptool.exe')
    $license = Get-ChildItem -Recurse (Join-Path $work 'esptool') -Filter 'LICENSE' | Select-Object -First 1
    if ($license) { Copy-Item $license.FullName (Join-Path $app 'licenses\esptool.txt') }
} else { Write-Warning 'no -Boards: this app cannot set up new boards' }

Step 'Zip'
$zip = Join-Path $dist "DeckPult-$Version-win-x64.zip"  # UpdateCheck.cs looks for this ending
if (Test-Path $zip) { Remove-Item -Force $zip }
Compress-Archive -Path $app -DestinationPath $zip
Remove-Item -Recurse -Force $work
"$((Get-FileHash $zip -Algorithm SHA256).Hash.ToLower())  $(Split-Path -Leaf $zip)" | Set-Content -Encoding ascii "$zip.sha256"
Write-Host "Built $zip (unsigned). The folder to run: $app\DeckPult.exe"
