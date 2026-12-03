#include "client/update/UpdateManifest.hpp"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>

#include <array>

namespace vibez::update {
namespace {

struct ParsedVersion {
    int major{};
    int minor{};
    int patch{};
    QString suffix;
    bool valid{};
};

ParsedVersion ParseVersion(const QString& version) {
    static const QRegularExpression pattern(
        QStringLiteral("^(\\d{1,6})\\.(\\d{1,6})\\.(\\d{1,6})(?:-([0-9A-Za-z.-]{1,32}))?$"));
    const QRegularExpressionMatch match = pattern.match(version);
    ParsedVersion parsed;
    if (!match.hasMatch()) return parsed;
    parsed.major = match.captured(1).toInt();
    parsed.minor = match.captured(2).toInt();
    parsed.patch = match.captured(3).toInt();
    parsed.suffix = match.captured(4);
    parsed.valid = true;
    return parsed;
}

QByteArray DecodeHex(const QString& hex) {
    QByteArray bytes;
    if (hex.size() % 2 != 0) return bytes;
    bytes.reserve(hex.size() / 2);
    for (qsizetype i = 0; i < hex.size(); i += 2) {
        bool ok = false;
        const int value = hex.mid(i, 2).toInt(&ok, 16);
        if (!ok) return {};
        bytes.append(static_cast<char>(value));
    }
    return bytes;
}

constexpr qint64 kMaxInstallerSize = 512LL * 1024 * 1024;

// Release asset names become a URL segment without escaping; keep them to a
// conservative character set so path traversal is impossible by construction.
bool IsSafeAssetName(const QString& name) {
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9._-]{1,120}$"));
    return pattern.match(name).hasMatch() && name != QStringLiteral(".") &&
           name != QStringLiteral("..");
}

} // namespace

bool IsValidVersion(const QString& version) { return ParseVersion(version).valid; }

int CompareVersions(const QString& lhs, const QString& rhs) {
    const ParsedVersion left = ParseVersion(lhs);
    const ParsedVersion right = ParseVersion(rhs);
    if (!left.valid || !right.valid) return 0;

    const std::array leftCore{left.major, left.minor, left.patch};
    const std::array rightCore{right.major, right.minor, right.patch};
    for (std::size_t i = 0; i < leftCore.size(); ++i) {
        if (leftCore[i] != rightCore[i]) return leftCore[i] < rightCore[i] ? -1 : 1;
    }
    if (left.suffix == right.suffix) return 0;
    if (left.suffix.isEmpty()) return 1;  // 1.2.3 > 1.2.3-rc1
    if (right.suffix.isEmpty()) return -1;
    return left.suffix.compare(right.suffix, Qt::CaseInsensitive);
}

bool ParseManifest(const QByteArray& json, UpdateManifest& out, QString& error) {
    error.clear();
    if (json.isEmpty()) {
        error = QStringLiteral("manifesto vazio");
        return false;
    }
    if (json.size() > 64 * 1024) {
        error = QStringLiteral("manifesto grande demais");
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (document.isNull() || !document.isObject()) {
        error = QStringLiteral("JSON inválido: ") + parseError.errorString();
        return false;
    }
    const QJsonObject root = document.object();

    if (root.value(QStringLiteral("schema")).toInt() != kManifestSchema) {
        error = QStringLiteral("schema de manifesto não suportado");
        return false;
    }
    if (root.value(QStringLiteral("product")).toString() != QLatin1String(kProductName)) {
        error = QStringLiteral("manifesto de outro produto");
        return false;
    }

    UpdateManifest parsed;
    parsed.version = root.value(QStringLiteral("version")).toString().trimmed();
    if (!IsValidVersion(parsed.version)) {
        error = QStringLiteral("versão inválida no manifesto");
        return false;
    }
    parsed.notes = root.value(QStringLiteral("notes")).toString();

    const QJsonObject installer = root.value(QStringLiteral("installer")).toObject();
    parsed.installerName = installer.value(QStringLiteral("name")).toString();
    if (!IsSafeAssetName(parsed.installerName)) {
        error = QStringLiteral("nome de instalador inválido");
        return false;
    }
    const QJsonValue sizeValue = installer.value(QStringLiteral("size"));
    if (!sizeValue.isDouble()) {
        error = QStringLiteral("tamanho do instalador ausente");
        return false;
    }
    parsed.installerSize = static_cast<qint64>(sizeValue.toDouble());
    if (parsed.installerSize <= 0 || parsed.installerSize > kMaxInstallerSize) {
        error = QStringLiteral("tamanho do instalador fora do limite");
        return false;
    }

    const QString sha256 = installer.value(QStringLiteral("sha256")).toString().trimmed();
    if (sha256.size() != 64) {
        error = QStringLiteral("SHA-256 do instalador inválido");
        return false;
    }
    parsed.installerSha256 = DecodeHex(sha256);
    if (parsed.installerSha256.size() != 32) {
        error = QStringLiteral("SHA-256 do instalador inválido");
        return false;
    }

    out = parsed;
    return true;
}

} // namespace vibez::update
