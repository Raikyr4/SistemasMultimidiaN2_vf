[CmdletBinding()]
param(
    [string]$Video,
    [ValidateRange(1, 65535)][int]$Porta = 5000,
    [ValidateRange(16, 3840)][int]$Largura = 640,
    [ValidateRange(16, 2160)][int]$Altura = 360,
    [ValidateRange(1, 120)][int]$Fps = 25,
    [ValidateRange(50, 50000)][int]$BitrateKbps = 500,
    [string]$ArquivoGravacao = 'gravacoes/recebido.ts'
)

$ErrorActionPreference = 'Stop'
$Video = if ($Video) { $Video } else {
    @(
        (Join-Path $PSScriptRoot 'exemplo.webm'),
        (Join-Path $PSScriptRoot 'exemplo.webm'),
        (Join-Path (Split-Path $PSScriptRoot -Parent) 'exemplo.webm'),
        (Join-Path (Split-Path $PSScriptRoot -Parent) 'exemplo.webm')
    ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
}
if (-not $Video -or -not (Test-Path -LiteralPath $Video -PathType Leaf)) {
    throw "Video nao encontrado. Coloque exemplo.webm em '$PSScriptRoot' ou passe -Video 'CAMINHO_DO_VIDEO'."
}
$Video = (Resolve-Path -LiteralPath $Video).Path

$gstSdk = $env:GSTREAMER_1_0_ROOT_MINGW_X86_64
if (-not $gstSdk) { $gstSdk = 'C:\Program Files\gstreamer\1.0\mingw_x86_64' }
$gstSdk = $gstSdk.TrimEnd('\', '/')
if (-not (Test-Path (Join-Path $gstSdk 'bin/pkg-config.exe'))) {
    throw 'SDK do GStreamer nao encontrado. Configure GSTREAMER_1_0_ROOT_MINGW_X86_64.'
}
$env:PATH = "$(Join-Path $gstSdk 'bin');$env:PATH"
$env:PKG_CONFIG_PATH = Join-Path $gstSdk 'lib/pkgconfig'

$candidatosCxx = @()
$gxxPath = Get-Command g++ -ErrorAction SilentlyContinue
if ($gxxPath) { $candidatosCxx += $gxxPath.Source }
$pastasRaiz = @(
    (Split-Path $PSScriptRoot -Parent),
    (Join-Path (Split-Path $PSScriptRoot -Parent) 'Atividade-Pipeline-GStream'),
    (Join-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) 'Atividade-Pipeline-GStream')
)
foreach ($pastaRaiz in $pastasRaiz) {
    $candidatosCxx += Join-Path $pastaRaiz '.ferramentas/w64devkit/bin/c++.exe'
}
$gxx = $null
foreach ($candidato in $candidatosCxx) {
    if (-not (Test-Path -LiteralPath $candidato -PathType Leaf)) { continue }
    $arquitetura = (& $candidato -dumpmachine 2>$null) -join ''
    if ($arquitetura -match 'x86_64') { $gxx = $candidato; break }
}
if (-not $gxx) { throw 'Compilador C++ MinGW-w64 x64 nao encontrado.' }
$env:PATH = "$(Split-Path $gxx -Parent);$env:PATH"
$pkgConfig = Join-Path $gstSdk 'bin/pkg-config.exe'
$textoFlags = (& $pkgConfig --cflags --libs gstreamer-1.0) -join ' '
if ($LASTEXITCODE -ne 0) { throw 'pkg-config nao encontrou GStreamer.' }
$marca = [string][char]0x1F
$flags = ($textoFlags -replace '\\ ', $marca).Split(' ', [StringSplitOptions]::RemoveEmptyEntries) |
    ForEach-Object { $_.Replace($marca, ' ') }

$pastaBuild = Join-Path $PSScriptRoot 'build'
New-Item -ItemType Directory -Force $pastaBuild | Out-Null
$executavel = Join-Path $pastaBuild 'principal.exe'
Write-Host 'Compilando principal.cpp...'
& $gxx -std=c++17 -Wall -Wextra (Join-Path $PSScriptRoot 'principal.cpp') `
    -o $executavel @flags
if ($LASTEXITCODE -ne 0) { throw 'Falha ao compilar principal.cpp.' }

Push-Location $PSScriptRoot
try {
    Write-Host "Iniciando: $Video"
    & $executavel $Video $Porta $Largura $Altura $Fps $BitrateKbps $ArquivoGravacao
    if ($LASTEXITCODE -ne 0) { throw "A aplicacao terminou com codigo $LASTEXITCODE." }
} finally {
    Pop-Location
}
