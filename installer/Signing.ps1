# ECDSA P-256 helpers for signing update-manifest.json.
#
# Dot-source Common.ps1 before this file (Fail and Resolve-Tool live there).
# The private key is deliberately kept outside the repository; only the public
# half is compiled into the client. The signature format expected by the client
# is the raw IEEE P1363 concatenation (32-byte R || 32-byte S), while OpenSSL
# emits ASN.1/DER, so ConvertFrom-DerEcdsaSignature does the conversion.

function Get-OpenSslPath {
    $openssl = Resolve-Tool -Name 'openssl' -Candidates @(
        'C:\Program Files\Git\usr\bin\openssl.exe',
        'C:\Program Files\OpenSSL-Win64\bin\openssl.exe',
        'C:\Program Files\OpenSSL\bin\openssl.exe'
    )
    if (-not $openssl) {
        Fail 'openssl.exe nao encontrado. Instale o Git para Windows ou defina OPENSSL no PATH.'
    }
    return $openssl
}

function Get-UpdateSigningKeyPath {
    if ($env:VIBEZ_UPDATE_SIGNING_KEY) { return $env:VIBEZ_UPDATE_SIGNING_KEY }
    return (Join-Path $env:USERPROFILE '.vibez\update-signing.pem')
}

# 128 hexadecimal characters: 32-byte X || 32-byte Y, big-endian.
function Get-UpdatePublicKeyHex {
    param([string]$KeyPath = (Get-UpdateSigningKeyPath))
    if (-not (Test-Path $KeyPath)) {
        Fail "Chave de assinatura ausente: $KeyPath. Rode installer\new-signing-key.ps1."
    }

    $openssl = Get-OpenSslPath
    $temp = [IO.Path]::GetTempFileName()
    try {
        & $openssl pkey -in $KeyPath -pubout -outform DER -out $temp 2>$null | Out-Null
        if ($LASTEXITCODE -ne 0) { Fail 'Nao foi possivel exportar a chave publica.' }

        # SubjectPublicKeyInfo ends with 0x04 || X || Y. Taking the last 64 bytes
        # is stable for P-256 regardless of the ASN.1 header length.
        $der = [IO.File]::ReadAllBytes($temp)
        if ($der.Length -lt 65 -or $der[$der.Length - 65] -ne 0x04) {
            Fail 'A chave publica nao esta no formato EC P-256 esperado.'
        }
        $raw = New-Object byte[] 64
        [Array]::Copy($der, $der.Length - 64, $raw, 0, 64)
        return ([BitConverter]::ToString($raw) -replace '-', '').ToLowerInvariant()
    } finally {
        Remove-Item $temp -Force -ErrorAction SilentlyContinue
    }
}

function ConvertFrom-DerEcdsaSignature {
    param([byte[]]$Der)

    if ($Der.Length -lt 8 -or $Der[0] -ne 0x30) { Fail 'Assinatura DER invalida (SEQUENCE ausente).' }

    $offset = 1
    $lengthByte = $Der[$offset]
    if (($lengthByte -band 0x80) -ne 0) {
        $lengthBytes = $lengthByte -band 0x7f
        $offset += $lengthBytes
    }
    $offset++

    if ($Der[$offset] -ne 0x02) { Fail 'Assinatura DER invalida (INTEGER R ausente).' }
    $rLength = $Der[$offset + 1]
    $rStart = $offset + 2

    $sTag = $rStart + $rLength
    if ($Der[$sTag] -ne 0x02) { Fail 'Assinatura DER invalida (INTEGER S ausente).' }
    $sLength = $Der[$sTag + 1]
    $sStart = $sTag + 2

    $r = New-Object byte[] $rLength
    [Array]::Copy($Der, $rStart, $r, 0, $rLength)
    $s = New-Object byte[] $sLength
    [Array]::Copy($Der, $sStart, $s, 0, $sLength)

    # DER integers are signed and may carry a leading zero; P-256 values are at
    # most 32 bytes. Right-align both into the 64-byte raw signature.
    function Remove-LeadingZeros([byte[]]$Bytes) {
        $index = 0
        while ($index -lt $Bytes.Length - 1 -and $Bytes[$index] -eq 0) { $index++ }
        if ($index -eq 0) { return $Bytes }
        $trimmed = New-Object byte[] ($Bytes.Length - $index)
        [Array]::Copy($Bytes, $index, $trimmed, 0, $trimmed.Length)
        return $trimmed
    }

    $r = Remove-LeadingZeros $r
    $s = Remove-LeadingZeros $s
    if ($r.Length -gt 32 -or $s.Length -gt 32) { Fail 'Assinatura ECDSA maior que P-256.' }

    $raw = New-Object byte[] 64
    [Array]::Copy($r, 0, $raw, 32 - $r.Length, $r.Length)
    [Array]::Copy($s, 0, $raw, 64 - $s.Length, $s.Length)
    return $raw
}

# Signs the exact bytes of ManifestPath and writes a 64-byte .sig beside it.
function Sign-UpdateManifest {
    param(
        [Parameter(Mandatory)][string]$ManifestPath,
        [Parameter(Mandatory)][string]$SignaturePath,
        [string]$KeyPath = (Get-UpdateSigningKeyPath)
    )
    if (-not (Test-Path $ManifestPath)) { Fail "Manifesto ausente: $ManifestPath" }
    if (-not (Test-Path $KeyPath)) {
        Fail "Chave de assinatura ausente: $KeyPath. Rode installer\new-signing-key.ps1."
    }

    $openssl = Get-OpenSslPath
    $derPath = [IO.Path]::GetTempFileName()
    try {
        & $openssl dgst -sha256 -sign $KeyPath -out $derPath $ManifestPath
        if ($LASTEXITCODE -ne 0) { Fail 'OpenSSL nao conseguiu assinar o manifesto.' }
        $raw = [byte[]](ConvertFrom-DerEcdsaSignature -Der ([IO.File]::ReadAllBytes($derPath)))
        if ($raw.Length -ne 64) { Fail 'Assinatura convertida com tamanho inesperado.' }
        [IO.File]::WriteAllBytes($SignaturePath, $raw)
    } finally {
        Remove-Item $derPath -Force -ErrorAction SilentlyContinue
    }
}
