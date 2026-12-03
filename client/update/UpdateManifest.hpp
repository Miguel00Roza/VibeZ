#pragma once

#include <QByteArray>
#include <QString>

namespace vibez::update {

// Product name written into the signed manifest. A manifest for another
// product must never be accepted by the client.
inline constexpr char kProductName[] = "VibeZ";
inline constexpr int kManifestSchema = 1;

struct UpdateManifest {
    QString version;
    QString notes;
    QString installerName;
    qint64 installerSize{};
    QByteArray installerSha256; // 32 raw bytes
};

// A version is "major.minor.patch" with an optional "-suffix". Only the numeric
// core is used for ordering; any suffix sorts before the plain release, which
// matches the usual prerelease convention.
[[nodiscard]] bool IsValidVersion(const QString& version);

// Negative when lhs < rhs, zero when equal, positive when lhs > rhs.
[[nodiscard]] int CompareVersions(const QString& lhs, const QString& rhs);

// Parses the exact JSON schema published in update-manifest.json. Every field
// is validated because the manifest drives a download that will be executed.
[[nodiscard]] bool ParseManifest(const QByteArray& json, UpdateManifest& out, QString& error);

} // namespace vibez::update
