#include "client/update/UpdateSignature.hpp"

#include "client/update/UpdatePublicKey.hpp"

#include <QCryptographicHash>

#include <array>
#include <cstring>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>

namespace vibez::update {
namespace {

QString StatusText(const char* what, const NTSTATUS status) {
    return QStringLiteral("%1 (0x%2)")
        .arg(QString::fromLatin1(what))
        .arg(static_cast<quint32>(status), 8, 16, QLatin1Char('0'));
}

QByteArray DecodeHex(const char* hex) {
    const qsizetype length = static_cast<qsizetype>(std::strlen(hex));
    if (length != 128) return {};
    QByteArray bytes;
    bytes.reserve(64);
    for (qsizetype i = 0; i < length; i += 2) {
        bool ok = false;
        const int value = QByteArray(hex + i, 2).toInt(&ok, 16);
        if (!ok) return {};
        bytes.append(static_cast<char>(value));
    }
    return bytes;
}

} // namespace

QByteArray EmbeddedPublicKey() { return DecodeHex(kUpdatePublicKeyHex); }

bool VerifyManifestSignature(const QByteArray& message,
                             const QByteArray& signature,
                             QString& error) {
    error.clear();
    const QByteArray publicKey = EmbeddedPublicKey();
    if (publicKey.size() != 64) {
        error = QStringLiteral("chave pública de atualização inválida");
        return false;
    }
    if (signature.size() != 64) {
        error = QStringLiteral("assinatura do manifesto com tamanho inválido");
        return false;
    }

    BCRYPT_ALG_HANDLE algorithm = nullptr;
    NTSTATUS status =
        BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0);
    if (!BCRYPT_SUCCESS(status)) {
        error = StatusText("não foi possível abrir o provedor de assinatura", status);
        return false;
    }

    BCRYPT_ECCKEY_BLOB header{};
    header.dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    header.cbKey = 32;
    QByteArray blob(static_cast<qsizetype>(sizeof(header)), Qt::Uninitialized);
    std::memcpy(blob.data(), &header, sizeof(header));
    blob.append(publicKey);

    BCRYPT_KEY_HANDLE key = nullptr;
    status = BCryptImportKeyPair(algorithm, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key,
                                 reinterpret_cast<PUCHAR>(blob.data()),
                                 static_cast<ULONG>(blob.size()), 0);
    if (!BCRYPT_SUCCESS(status)) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        error = StatusText("chave pública de atualização inválida", status);
        return false;
    }

    const QByteArray digest = QCryptographicHash::hash(message, QCryptographicHash::Sha256);
    status = BCryptVerifySignature(key, nullptr,
                                   reinterpret_cast<PUCHAR>(const_cast<char*>(digest.constData())),
                                   static_cast<ULONG>(digest.size()),
                                   reinterpret_cast<PUCHAR>(const_cast<char*>(signature.constData())),
                                   static_cast<ULONG>(signature.size()), 0);

    BCryptDestroyKey(key);
    BCryptCloseAlgorithmProvider(algorithm, 0);

    if (!BCRYPT_SUCCESS(status)) {
        error = QStringLiteral("assinatura do manifesto não confere");
        return false;
    }
    return true;
}

} // namespace vibez::update
