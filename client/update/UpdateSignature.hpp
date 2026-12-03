#pragma once

#include <QByteArray>
#include <QString>

namespace vibez::update {

// Verifies the detached ECDSA P-256 / SHA-256 signature of the exact manifest
// bytes. The public key is compiled into the client (UpdatePublicKey.hpp); the
// private key never ships. Uses Windows CNG, so no crypto DLL is bundled.
[[nodiscard]] bool VerifyManifestSignature(const QByteArray& message,
                                           const QByteArray& signature,
                                           QString& error);

// Raw 64-byte public key (X || Y), used by the tests and by diagnostics.
[[nodiscard]] QByteArray EmbeddedPublicKey();

} // namespace vibez::update
