// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QtGlobal>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <wincred.h>

namespace aimora::studio {

inline constexpr wchar_t credentialName[] = L"AIMORA/Studio/Center/v1";

inline bool rememberStudio(const QByteArray& secret) {
    if (secret.size() != 64 || QByteArray::fromHex(secret).toHex() != secret) {
        return false;
    }
    auto bytes = QByteArray::fromHex(secret);
    CREDENTIALW item{};
    item.Type = CRED_TYPE_GENERIC;
    item.TargetName = const_cast<wchar_t*>(credentialName);
    item.Persist = CRED_PERSIST_LOCAL_MACHINE;
    item.CredentialBlobSize = 32;
    item.CredentialBlob = reinterpret_cast<LPBYTE>(bytes.data());
    return CredWriteW(&item, 0) != FALSE;
}

inline void forgetStudio() {
    CredDeleteW(credentialName, CRED_TYPE_GENERIC, 0);
}
inline QByteArray savedProof() {
    PCREDENTIALW item = nullptr;
    if (!CredReadW(credentialName, CRED_TYPE_GENERIC, 0, &item)) {
        return {};
    }
    QByteArray proof;
    if (item->CredentialBlobSize == 32 && item->CredentialBlob) {
        proof = QByteArray(reinterpret_cast<const char*>(item->CredentialBlob), 32);
    }
    CredFree(item);
    return proof;
}
#elif defined(Q_OS_MACOS)
#include <Security/Security.h>
namespace aimora::studio {

inline CFMutableDictionaryRef studioQuery() {
    auto q = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
                                       &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(q, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(q, kSecAttrService, CFSTR("AIMORA/Studio/Center/v1"));
    CFDictionarySetValue(q, kSecAttrAccount, CFSTR("Studio"));
    return q;
}
inline void forgetStudio() {
    auto q = studioQuery();
    SecItemDelete(q);
    CFRelease(q);
}
inline bool rememberStudio(const QByteArray& secret) {
    if (secret.size() != 64 || QByteArray::fromHex(secret).toHex() != secret) {
        return false;
    }
    const auto bytes = QByteArray::fromHex(secret);
    const auto* raw = reinterpret_cast<const UInt8*>(bytes.constData());
    auto data = CFDataCreate(nullptr, raw, 32);
    auto q = studioQuery();
    CFDictionarySetValue(q, kSecValueData, data);
    CFDictionarySetValue(q, kSecAttrAccessible, kSecAttrAccessibleWhenUnlockedThisDeviceOnly);
    const auto status = SecItemAdd(q, nullptr);
    CFRelease(q);
    CFRelease(data);
    return status == errSecSuccess;
}
inline QByteArray savedProof() {
    auto q = studioQuery();
    CFDictionarySetValue(q, kSecReturnData, kCFBooleanTrue);
    CFTypeRef result = nullptr;
    const auto status = SecItemCopyMatching(q, &result);
    CFRelease(q);
    QByteArray proof;
    if (status == errSecSuccess && result && CFGetTypeID(result) == CFDataGetTypeID()) {
        auto data = static_cast<CFDataRef>(result);
        if (CFDataGetLength(data) == 32) {
            proof = QByteArray(reinterpret_cast<const char*>(CFDataGetBytePtr(data)), 32);
        }
    }
    if (result) CFRelease(result);
    return proof;
}
#else
#include <QProcess>
namespace aimora::studio {

// Secret Service via the system helper. Tokens never appear in argument lists or files.
inline bool keyring(QStringList args, const QByteArray& input, QByteArray* output) {
    args << QStringLiteral("application") << QStringLiteral("aimora-studio-center-v1");
    QProcess tool;
    tool.start(QStringLiteral("/usr/bin/secret-tool"), args);
    if (!tool.waitForStarted(2000)) return false;
    if (!input.isEmpty()) tool.write(input);
    tool.closeWriteChannel();
    if (!tool.waitForFinished(8000)) {
        tool.kill();
        tool.waitForFinished(1000);
        return false;
    }
    if (tool.exitStatus() != QProcess::NormalExit || tool.exitCode() != 0) return false;
    if (output) *output = tool.read(128).trimmed();
    return true;
}
inline void forgetStudio() {
    keyring({QStringLiteral("clear")}, {}, nullptr);
}
inline bool rememberStudio(const QByteArray& secret) {
    return secret.size() == 64 && QByteArray::fromHex(secret).toHex() == secret &&
           keyring({QStringLiteral("store"), QStringLiteral("--label=AIMORA Studio")},
                   secret, nullptr);
}
inline QByteArray savedProof() {
    QByteArray hex;
    if (!keyring({QStringLiteral("lookup")}, {}, &hex) || hex.size() != 64 ||
        QByteArray::fromHex(hex).toHex() != hex) return {};
    return QByteArray::fromHex(hex);
}
#endif

// Center rechecks the linked session before restoring editor access.
inline bool resumeStudio() {
    const auto proof = savedProof();
    if (proof.size() != 32) {
        return false;
    }
    QNetworkAccessManager network;
    QNetworkRequest request{QUrl{QStringLiteral(
        "https://aimora-access.ahmelkholy.workers.dev/studio/resume")}};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/octet-stream"));
    QEventLoop loop;
    auto* reply = network.post(request, proof);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QTimer::singleShot(8000, &loop, &QEventLoop::quit);
    if (!reply->isFinished()) {
        loop.exec();
    }
    if (!reply->isFinished()) {
        reply->abort();
        return false;
    }
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 403) {
        forgetStudio();
    }
    if (status != 200 || reply->error() != QNetworkReply::NoError) {
        return false;
    }
    const auto response = QJsonDocument::fromJson(reply->read(1024)).object();
    const auto account = response.value(QStringLiteral("account")).toString();
    const QRegularExpression valid{QStringLiteral("^(?:[0-9]+|p[a-f0-9]{64})$")};
    return response.value(QStringLiteral("studio")).toBool() && valid.match(account).hasMatch() &&
           qputenv("AIMORA_STUDIO_ACCOUNT", account.toLatin1());
}

} // namespace aimora::studio
