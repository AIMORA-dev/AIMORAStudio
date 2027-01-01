// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QtGlobal>
#ifdef Q_OS_WIN
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>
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

// The credential is scoped to Studio. Center rechecks the linked session on every launch.
inline bool resumeStudio() {
    PCREDENTIALW item = nullptr;
    if (!CredReadW(credentialName, CRED_TYPE_GENERIC, 0, &item)) {
        return false;
    }
    QByteArray proof;
    if (item->CredentialBlobSize == 32 && item->CredentialBlob) {
        proof = QByteArray(reinterpret_cast<const char*>(item->CredentialBlob), 32);
    }
    CredFree(item);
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
        CredDeleteW(credentialName, CRED_TYPE_GENERIC, 0);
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
#else
namespace aimora::studio {
inline bool resumeStudio() {
    return false;
}
} // namespace aimora::studio
#endif
