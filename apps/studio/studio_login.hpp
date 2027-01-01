// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include "remembered_account.hpp"
#include <QCryptographicHash>
#include <QMessageBox>
#include <QDesktopServices>
#include <QDialog>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace aimora::studio {

inline bool signInAttempt(bool& restart) {
    // Only the digest enters the browser. The proof never enters a URL or settings.
    QByteArray proof;
    for (int i = 0; i < 8; ++i) {
        proof.append(QByteArray::number(QRandomGenerator::system()->generate(), 16)
                         .rightJustified(8, '0'));
    }
    proof = QByteArray::fromHex(proof);
    const auto challenge =
        QString::fromLatin1(QCryptographicHash::hash(proof, QCryptographicHash::Sha256).toHex());
    const QString center = QStringLiteral("https://aimora-access.ahmelkholy.workers.dev");
    const QUrl browser{center + QStringLiteral("/account#studio=") + challenge};
    QDialog dialog;
    dialog.setWindowTitle(QObject::tr("Sign in to AIMORA Studio"));
    dialog.setMinimumWidth(420);
    QVBoxLayout layout{&dialog};
    auto* label = new QLabel(QObject::tr("Sign in with your free AIMORA account. Approve only "
                                        "if the code in your browser matches this code."), &dialog);
    label->setWordWrap(true);
    layout.addWidget(label);
    auto* code = new QLabel(challenge.left(8).toUpper(), &dialog);
    auto font = code->font();
    font.setBold(true);
    font.setPointSize(22);
    code->setFont(font);
    code->setAlignment(Qt::AlignCenter);
    layout.addWidget(code);
    auto* open = new QPushButton(QObject::tr("Open AIMORA Center"), &dialog);
    auto* status = new QLabel(QObject::tr("After approval, return here and select Continue."),
        &dialog);
    status->setWordWrap(true);
    auto* next = new QPushButton(QObject::tr("Continue"), &dialog);
    auto* cancel = new QPushButton(QObject::tr("Cancel"), &dialog);
    layout.addWidget(open);
    layout.addWidget(status);
    layout.addWidget(next);
    layout.addWidget(cancel);
    next->setEnabled(false);
    QNetworkAccessManager network;
    QElapsedTimer clock;
    clock.start();
    QByteArray account;
    QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(open, &QPushButton::clicked, &dialog, [&]() {
        if (!QDesktopServices::openUrl(browser)) {
            status->setText(QObject::tr("Could not open your default browser. Please try again."));
            return;
        }
        next->setEnabled(true);
        next->setDefault(true);
        status->setText(QObject::tr("Approve sign-in in your browser, then select Continue."));
    });
    QObject::connect(next, &QPushButton::clicked, &dialog, [&]() {
        next->setEnabled(false);
        open->setEnabled(false);
        status->setText(QObject::tr("Checking approval…"));
        QNetworkRequest request{QUrl{center + QStringLiteral("/studio/exchange")}};
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::ManualRedirectPolicy);
        request.setHeader(QNetworkRequest::ContentTypeHeader,
                          QStringLiteral("application/octet-stream"));
#ifdef Q_OS_WIN
        request.setRawHeader("X-Aimora-Remember", "1");
#endif
        request.setTransferTimeout(15000);
        auto* reply = network.post(request, proof);
        QObject::connect(reply, &QNetworkReply::finished, &dialog, [&, reply]() {
            reply->deleteLater();
            if (clock.elapsed() >= 300000) {
                return;
            }
            const auto response = QJsonDocument::fromJson(reply->read(1024)).object();
            const QString id = response.value(QStringLiteral("account")).toString();
            const QRegularExpression validId{QStringLiteral("^(?:[0-9]+|[ep][a-f0-9]{64})$")};
            if (clock.elapsed() < 300000 && reply->error() == QNetworkReply::NoError &&
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 &&
                response.value(QStringLiteral("studio")).toBool() &&
                response.value(QStringLiteral("challenge")).toString() == challenge &&
                validId.match(id).hasMatch()) {
                account = id.toLatin1();
#ifdef Q_OS_WIN
                const auto token = response.value(QStringLiteral("resume")).toString().toLatin1();
                CredDeleteW(credentialName, CRED_TYPE_GENERIC, 0);
                if (!token.isEmpty() && !rememberStudio(token)) {
                    QMessageBox::information(&dialog, QObject::tr("AIMORA Studio"),
                        QObject::tr("Windows could not save your sign-in. "
                                    "You can continue for this session."));
                }
#endif
                dialog.accept();
                return;
            }
            status->setText(QObject::tr("Sign-in was not confirmed. Check your connection "
                                        "and approve the matching code in AIMORA Center."));
            next->setEnabled(true);
            open->setEnabled(true);
        });
    });
    QTimer::singleShot(300000, &dialog, [&]() {
        status->setText(QObject::tr("The code expired. Request a new code to continue."));
        next->hide();
        open->setEnabled(true);
        open->setText(QObject::tr("Get a new code"));
        open->disconnect(&dialog);
        QObject::connect(open, &QPushButton::clicked, &dialog, [&]() {
            restart = true;
            dialog.reject();
        });
    });
    return dialog.exec() == QDialog::Accepted && !account.isEmpty() &&
           qputenv("AIMORA_STUDIO_ACCOUNT", account);
}

inline bool signIn() {
    bool restart = false;
    do {
        restart = false;
        if (signInAttempt(restart)) {
            return true;
        }
    } while (restart);
    return false;
}

} // namespace aimora::studio
