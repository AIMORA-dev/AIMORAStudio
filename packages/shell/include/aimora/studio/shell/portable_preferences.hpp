// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <optional>
#include <utility>

namespace aimora::studio::shell {

// Only nonengineering, machine-independent preferences cross this boundary.
class PortablePreferences final {
  public:
    explicit PortablePreferences(QString path) : path_{std::move(path)} {}

    [[nodiscard]] const QString& path() const noexcept {
        return path_;
    }

    bool load(QSettings& settings, QString& error) {
        QFile file{path_};
        if (!file.exists()) {
            writable_ = true;
            return true;
        }
        if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) {
            error = QStringLiteral("Cannot read settings JSON (maximum size: 1 MiB).");
            return false;
        }
        original_ = file.readAll();
        QJsonParseError parseError;
        const auto document = QJsonDocument::fromJson(original_, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            error = QStringLiteral("Invalid settings JSON: %1").arg(parseError.errorString());
            return false;
        }
        values_ = document.object();
        const auto theme = values_.value(QStringLiteral("appearance.theme"));
        const auto scale = values_.value(QStringLiteral("interface.scalePercent"));
        const auto scalePercent = parseScalePercent(scale);
        const auto aliases = values_.value(QStringLiteral("commands.aliases"));
        if ((!theme.isUndefined() &&
             (!theme.isString() || (theme.toString() != QStringLiteral("system") &&
                                    theme.toString() != QStringLiteral("light") &&
                                    theme.toString() != QStringLiteral("dark")))) ||
            (!scale.isUndefined() && !scalePercent.has_value()) ||
            (!aliases.isUndefined() && !aliases.isObject())) {
            error = QStringLiteral("Invalid theme, interface scale, or aliases in settings JSON.");
            return false;
        }
        const auto aliasObject = aliases.toObject();
        for (auto iterator = aliasObject.begin(); iterator != aliasObject.end(); ++iterator) {
            if (!iterator.value().isString()) {
                error = QStringLiteral("Command aliases must map strings to strings.");
                return false;
            }
        }
        if (scalePercent.has_value()) {
            values_.insert(QStringLiteral("interface.scalePercent"), *scalePercent);
        }
        for (const auto& key : keys()) {
            if (values_.contains(key)) {
                QString localKey = key;
                localKey.replace(QLatin1Char('.'), QLatin1Char('/'));
                settings.setValue(localKey, values_.value(key).toVariant());
            }
        }
        writable_ = true;
        return true;
    }

    bool save(const QSettings& settings, QString& error) {
        if (!writable_) {
            return true; // Never replace a document rejected at startup.
        }
        QFile current{path_};
        if (current.exists() && (!current.open(QIODevice::ReadOnly) ||
                                 current.size() > 1024 * 1024 || current.readAll() != original_)) {
            error = QStringLiteral("Settings JSON changed externally; it was not overwritten.");
            return false;
        }
        if (!current.exists() && !original_.isEmpty()) {
            error = QStringLiteral("Settings JSON was removed externally; it was not recreated.");
            return false;
        }
        current.close();
        for (const auto& key : keys()) {
            QString localKey = key;
            localKey.replace(QLatin1Char('.'), QLatin1Char('/'));
            if (settings.contains(localKey)) {
                auto value = QJsonValue::fromVariant(settings.value(localKey));
                if (key == QStringLiteral("interface.scalePercent")) {
                    const auto scalePercent = parseScalePercent(value);
                    if (!scalePercent.has_value()) {
                        error = QStringLiteral("Invalid interface scale in local settings.");
                        return false;
                    }
                    value = QJsonValue{*scalePercent};
                }
                values_.insert(key, value);
            }
        }
        QSaveFile output{path_};
        const auto bytes = QJsonDocument{values_}.toJson(QJsonDocument::Indented);
        if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() ||
            !output.commit()) {
            error = QStringLiteral("Cannot publish settings JSON: %1").arg(output.errorString());
            return false;
        }
        original_ = bytes;
        return true;
    }

  private:
    // Older Studio builds wrote the string representation returned by QSettings.
    static std::optional<int> parseScalePercent(const QJsonValue& value) {
        int percent = value.toInt();
        if (value.isString()) {
            const QString text = value.toString();
            percent = text.toInt();
            if (text != QString::number(percent)) {
                return std::nullopt;
            }
        }
        if (percent < 75 || percent > 200) {
            return std::nullopt;
        }
        return percent;
    }

    static QStringList keys() {
        return {QStringLiteral("appearance.theme"),
                QStringLiteral("interface.scalePercent"),
                QStringLiteral("commands.aliases")};
    }
    QString path_;
    QByteArray original_;
    QJsonObject values_;
    bool writable_ = false;
};

} // namespace aimora::studio::shell
