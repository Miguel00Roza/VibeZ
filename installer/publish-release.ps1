# Builds, signs and (optionally) publishes a VibeZ client update.
#
#   powershell -ExecutionPolicy Bypass -File installer\publish-release.ps1
#   powershell -ExecutionPolicy Bypass -File installer\publish-release.ps1 -Notes "Correcoes ..." -Publish
#
# Without -Publish everything is prepared in out\release\<version> and the exact
# "gh release create" command is printed. The client reads the signed manifest
# from https://github.com/Miguel00Roza/VibeZ/releases/latest/download/, so the
# release must be published (not draft) and marked as the latest one.
[CmdletBinding()]
param(
    # Defaults to version.txt. A different value is rejected: the manifest must
    # describe the binaries that were actually built.
    [string]$Version,
    [string]$Notes,
    [string]$BuildDir = 'out/build/vibez-windows-debug',
    [switch]$SkipBuild,
    [switch]$Publish
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent $PSScriptRoot
Push-Location $repoRoot
try {
    . (Join-Path $PSScriptRoot 'Common.ps1')
    . (Join-Path $PSScriptRoot 'Signing.ps1')

    $fileVersion = (Get-Content 'version.txt' -Raw).Trim()
    if (-not $Version) { $Version = $fileVersion }
    if ($Version -ne $fileVersion) {
        Fail "A versao pedida ($Version) difere de version.txt ($fileVersion). Atualize version.txt e recompile."
    }
    if ($Version -notmatch '^\d+\.\d+\.\d+$') {
        Fail "Versao invalida: '$Version'. Use major.minor.patch."
    }
    if (-not $Notes) { $Notes = "Atualizacao do VibeZ $Version." }

    if (-not $SkipBuild) {
        Write-Section "Compilando o instalador $Version"
        & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'build-installer.ps1') `
            -Product Client -AppVersion $Version -BuildDir $BuildDir
        if ($LASTEXITCODE -ne 0) { Fail "build-installer.ps1 falhou (codigo $LASTEXITCODE)." }
    }

    $installer = Join-Path $repoRoot "out/installer/VibeZ-Setup-$Version.exe"
    if (-not (Test-Path $installer)) {
        Fail "Instalador nao encontrado: $installer. Rode sem -SkipBuild ou compile com build-installer.ps1."
    }

    $releaseDir = Join-Path $repoRoot "out/release/$Version"
    if (Test-Path $releaseDir) { Remove-Item $releaseDir -Recurse -Force }
    New-Item -ItemType Directory -Path $releaseDir -Force | Out-Null

    $installerName = Split-Path $installer -Leaf
    $stagedInstaller = Join-Path $releaseDir $installerName
    Copy-Item -Path $installer -Destination $stagedInstaller -Force
    $sha256 = (Get-FileHash -Path $stagedInstaller -Algorithm SHA256).Hash.ToLowerInvariant()
    $size = (Get-Item $stagedInstaller).Length

    # Compact JSON without a BOM or trailing newline; these exact bytes are what
    # the client downloads and verifies.
    $manifest = [ordered]@{
        schema = 1
        product = 'VibeZ'
        version = $Version
        notes = $Notes
        installer = [ordered]@{
            name = $installerName
            size = $size
            sha256 = $sha256
        }
    } | ConvertTo-Json -Depth 4 -Compress

    $manifestPath = Join-Path $releaseDir 'update-manifest.json'
    [IO.File]::WriteAllText($manifestPath, $manifest, (New-Object System.Text.UTF8Encoding($false)))
    $signaturePath = "$manifestPath.sig"
    Sign-UpdateManifest -ManifestPath $manifestPath -SignaturePath $signaturePath
    $publicKey = Get-UpdatePublicKeyHex

    Write-Section 'Release pronta'
    Write-Host "  instalador: $stagedInstaller"
    Write-Host ("  tamanho:    {0:N1} MB" -f ($size / 1MB))
    Write-Host "  sha256:     $sha256"
    Write-Host "  manifesto:  $manifestPath"
    Write-Host "  assinatura: $signaturePath ($((Get-Item $signaturePath).Length) bytes)"
    Write-Host "  chave:      $publicKey"

    # Sanity check: the manifest must verify with the public key embedded in the
    # client. A mismatch means the header was not updated after rotating keys.
    $header = Join-Path $repoRoot 'client/update/UpdatePublicKey.hpp'
    $headerText = Get-Content $header -Raw
    $embedded = (([regex]::Matches($headerText, '"([0-9a-fA-F]{64})"') | ForEach-Object { $_.Groups[1].Value }) -join '').ToLowerInvariant()
    if ($embedded -ne $publicKey) {
        Fail "A chave publica de UpdatePublicKey.hpp nao corresponde a chave usada para assinar. Rode new-signing-key.ps1 -UpdateHeader."
    }

    $assetPaths = @($stagedInstaller, $manifestPath, $signaturePath)
    function Format-Argument([string]$value) {
        if ($value -match '[\s"]') { return '"' + ($value -replace '"', '\"') + '"' }
        return $value
    }
    $ghCommand = (@('gh', 'release', 'create', "v$Version") + $assetPaths +
        @('--title', "VibeZ $Version", '--notes', $Notes)) |
        ForEach-Object { Format-Argument $_ }
    $ghCommand = $ghCommand -join ' '

    if (-not $Publish) {
        Write-Host ''
        Write-Host 'Para publicar (o gh precisa estar autenticado):' -ForegroundColor Cyan
        Write-Host "  $ghCommand"
        Write-Host ''
        Write-Host 'Depois confirme que a release virou a "Latest" no GitHub.' -ForegroundColor Yellow
        return
    }

    $gh = Resolve-Tool -Name 'gh' -Candidates @('C:\Program Files\GitHub CLI\gh.exe')
    if (-not $gh) {
        Fail 'GitHub CLI (gh) nao encontrado. Instale com: winget install GitHub.cli'
    }

    Write-Section "Publicando v$Version"
    & $gh release create "v$Version" @assetPaths --title "VibeZ $Version" --notes $Notes
    if ($LASTEXITCODE -ne 0) { Fail "gh release create falhou (codigo $LASTEXITCODE)." }
    Write-Host ''
    Write-Host "Publicado. O cliente consulta https://github.com/Miguel00Roza/VibeZ/releases/latest/download/update-manifest.json" -ForegroundColor Green
} finally {
    Pop-Location
}
