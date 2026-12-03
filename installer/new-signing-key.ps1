# Creates the offline ECDSA P-256 key used to sign update-manifest.json.
#
# The private half is stored outside the repository (by default
# %USERPROFILE%\.vibez\update-signing.pem). Back it up: losing it means users
# cannot receive verified updates until a new client ships with a new public key.
#
#   powershell -ExecutionPolicy Bypass -File installer\new-signing-key.ps1
#   powershell -ExecutionPolicy Bypass -File installer\new-signing-key.ps1 -Force -UpdateHeader
[CmdletBinding()]
param(
    [string]$KeyPath,
    # Refuses to overwrite an existing key unless this is set. Overwriting it
    # invalidates every update published with the old key.
    [switch]$Force,
    # Writes the new public half into client/update/UpdatePublicKey.hpp.
    [switch]$UpdateHeader
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent $PSScriptRoot
Push-Location $repoRoot
try {
    . (Join-Path $PSScriptRoot 'Common.ps1')
    . (Join-Path $PSScriptRoot 'Signing.ps1')

    if (-not $KeyPath) { $KeyPath = Get-UpdateSigningKeyPath }
    if ((Test-Path $KeyPath) -and -not $Force) {
        Fail "A chave ja existe em $KeyPath. Use -Force para gerar outra (invalida atualizacoes publicadas)."
    }

    $keyDir = Split-Path -Parent $KeyPath
    if ($keyDir) { New-Item -ItemType Directory -Path $keyDir -Force | Out-Null }

    $openssl = Get-OpenSslPath
    & $openssl ecparam -name prime256v1 -genkey -noout -out $KeyPath
    if ($LASTEXITCODE -ne 0) { Fail 'Nao foi possivel gerar a chave ECDSA P-256.' }

    # Only the current user needs access to the private key.
    try {
        & icacls.exe $KeyPath /inheritance:r /grant:r "$($env:USERNAME):(R,W)" | Out-Null
    } catch {
        Write-Host '  aviso: nao foi possivel restringir as permissoes da chave.' -ForegroundColor Yellow
    }

    $hex = Get-UpdatePublicKeyHex -KeyPath $KeyPath
    Write-Host ''
    Write-Host "Chave privada: $KeyPath" -ForegroundColor Green
    Write-Host 'Guarde um backup offline. Ela nunca deve entrar no repositorio.' -ForegroundColor Yellow
    Write-Host 'Chave publica (128 hex):' -ForegroundColor Green
    Write-Host "  $($hex.Substring(0, 64))"
    Write-Host "  $($hex.Substring(64, 64))"

    if ($UpdateHeader) {
        $header = Join-Path $repoRoot 'client/update/UpdatePublicKey.hpp'
        if (-not (Test-Path $header)) { Fail "Cabecalho ausente: $header" }
        $content = Get-Content $header -Raw
        $pattern = '(?s)inline constexpr char kUpdatePublicKeyHex\[\] =.*?;'
        if ($content -notmatch $pattern) { Fail 'Nao encontrei kUpdatePublicKeyHex no cabecalho.' }
        $replacement = "inline constexpr char kUpdatePublicKeyHex[] =`r`n" +
            "    `"$($hex.Substring(0, 64))`"`r`n" +
            "    `"$($hex.Substring(64, 64))`";"
        $content = [regex]::Replace($content, $pattern, [System.Text.RegularExpressions.MatchEvaluator]{ param($m) $replacement })
        [IO.File]::WriteAllText($header, $content, (New-Object System.Text.UTF8Encoding($false)))
        Write-Host ''
        Write-Host "Chave publica gravada em $header" -ForegroundColor Green
    } else {
        Write-Host ''
        Write-Host 'Cole a chave publica em client/update/UpdatePublicKey.hpp ou rode com -UpdateHeader.' -ForegroundColor Cyan
    }
} finally {
    Pop-Location
}
