// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "../apps/studio/studio_login.hpp"
#include <QApplication>

int main(int argc, char** argv) {
    QApplication app(argc, argv);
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
