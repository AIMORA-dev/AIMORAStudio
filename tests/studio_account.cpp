// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "../apps/studio/studio_login.hpp"
#include "../apps/studio/activation.hpp"
#include <QApplication>

namespace {
void clickChoice(const QString& text) {
    QTimer::singleShot(0, [text]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box) {
            QApplication::exit(2);
            return;
        }
        for (auto* button : box->buttons()) {
            if (button->text() == text) {
                button->click();
                return;
            }
        }
        box->reject();
    });
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    int attempts = 0;
    bool requestedRenewal = false;
    int logins = 0;
    clickChoice(QStringLiteral("Activate AIMORA"));
    const bool authorized = aimora::studio::chooseAccess([&](bool renew) {
        ++attempts;
        requestedRenewal = renew;
        clickChoice(QStringLiteral("Sign in"));
        return false;
    }, [&]() {
        ++logins;
        return true;
    });
    if (!authorized || requestedRenewal || attempts != 1 || logins != 1) {
        return 3;
    }
    clickChoice(QStringLiteral("Activate AIMORA"));
    if (aimora::studio::chooseAccess([](bool) {
        clickChoice(QStringLiteral("Sign in"));
        return false;
    }, [] { return false; })) {
        return 4;
    }
    clickChoice(QStringLiteral("Install renewal"));
    if (!aimora::studio::chooseAccess([](bool renew) { return renew; }, [] { return false; })) {
        return 5;
    }
    qputenv("AIMORA_STUDIO_ACCOUNT", "123");
    bool checked = false;
    QTimer::singleShot(0, [&checked]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) {
            QApplication::exit(2);
            return;
        }
        for (auto* button : dialog->findChildren<QPushButton*>()) {
            if (button->text() == QStringLiteral("Continue")) {
                checked = !button->isEnabled();
            }
        }
        // Even a forced dialog acceptance cannot replace a server-issued confirmation.
        dialog->accept();
    });
    return !aimora::studio::signIn() && checked ? 0 : 1;
}
