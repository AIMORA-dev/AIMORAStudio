// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QApplication>
#include <QHBoxLayout>
#include <QMainWindow>
#include <QMenuBar>
#include <QMouseEvent>
#include <QSettings>
#include <QStyle>
#include <QToolButton>
#include <QWindow>

namespace aimora::studio::shell {

class WindowMenuBar final : public QMenuBar {
  public:
    explicit WindowMenuBar(QMainWindow& window) : QMenuBar{&window}, window_{window} {
        setNativeMenuBar(false);
        setObjectName(QStringLiteral("aimora.compact-menu-bar"));
        setAccessibleName(tr("Menus and window controls"));
    }

  protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && actionAt(event->position().toPoint()) == nullptr &&
            window_.windowHandle() != nullptr && window_.windowHandle()->startSystemMove()) {
            event->accept();
            return;
        }
        QMenuBar::mousePressEvent(event);
    }
    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && actionAt(event->position().toPoint()) == nullptr) {
            window_.isMaximized() ? window_.showNormal() : window_.showMaximized();
            event->accept();
            return;
        }
        QMenuBar::mouseDoubleClickEvent(event);
    }

  private:
    QMainWindow& window_;
};

class CompactWindowChrome final : public QObject {
  public:
    CompactWindowChrome(QMainWindow& window, QSettings& settings)
        : QObject{&window}, window_{window}, settings_{settings} {
        window_.setWindowFlag(Qt::FramelessWindowHint);
        menu_ = new WindowMenuBar{window_};
        window_.setMenuBar(menu_);
        controls_ = new QWidget{menu_};
        controls_->setObjectName(QStringLiteral("aimora.window-controls"));
        auto* layout = new QHBoxLayout{controls_};
        const int controlMargin =
            std::max(1, window_.style()->pixelMetric(QStyle::PM_ButtonMargin));
        layout->setContentsMargins(controlMargin, 0, controlMargin, 0);
        layout->setSpacing(0);
        const auto button =
            [this, layout](const QString& name, const QString& label, QStyle::StandardPixmap icon) {
                auto* control = new QToolButton{controls_};
                control->setObjectName(name);
                control->setAccessibleName(label);
                control->setToolTip(label);
                control->setIcon(window_.style()->standardIcon(icon));
                control->setAutoRaise(true);
                control->setFocusPolicy(Qt::StrongFocus);
                layout->addWidget(control);
                return control;
            };
        minimize_ =
            button(QStringLiteral("window.minimize"), tr("Minimize"), QStyle::SP_TitleBarMinButton);
        maximize_ =
            button(QStringLiteral("window.maximize"), tr("Maximize"), QStyle::SP_TitleBarMaxButton);
        close_ =
            button(QStringLiteral("window.close"), tr("Close"), QStyle::SP_TitleBarCloseButton);
        connect(minimize_, &QToolButton::clicked, &window_, &QWidget::showMinimized);
        connect(maximize_, &QToolButton::clicked, this, [this]() {
            window_.isMaximized() ? window_.showNormal() : window_.showMaximized();
        });
        connect(close_, &QToolButton::clicked, &window_, &QWidget::close);
        applySide(
            settings_.value(QStringLiteral("interface/windowControlsSide"), defaultControlsSide())
                .toString());
        qApp->installEventFilter(this);
    }

    [[nodiscard]] static QString defaultControlsSide() {
#if defined(Q_OS_MACOS)
        return QStringLiteral("left");
#else
        return QStringLiteral("right");
#endif
    }

    void applySide(const QString& side) {
        const bool left = side == QStringLiteral("left");
        auto* layout = qobject_cast<QHBoxLayout*>(controls_->layout());
        if (layout != nullptr) {
            layout->removeWidget(minimize_);
            layout->removeWidget(maximize_);
            layout->removeWidget(close_);
            layout->addWidget(left ? close_ : minimize_);
            layout->addWidget(left ? minimize_ : maximize_);
            layout->addWidget(left ? maximize_ : close_);
        }
        menu_->setCornerWidget(nullptr, left ? Qt::TopRightCorner : Qt::TopLeftCorner);
        menu_->setCornerWidget(controls_, left ? Qt::TopLeftCorner : Qt::TopRightCorner);
        settings_.setValue(QStringLiteral("interface/windowControlsSide"),
                           left ? QStringLiteral("left") : QStringLiteral("right"));
    }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == &window_ &&
            (event->type() == QEvent::WindowStateChange || event->type() == QEvent::StyleChange ||
             event->type() == QEvent::PaletteChange || event->type() == QEvent::FontChange)) {
            const int margin = std::max(1, window_.style()->pixelMetric(QStyle::PM_ButtonMargin));
            controls_->layout()->setContentsMargins(margin, 0, margin, 0);
            const int iconSize = window_.style()->pixelMetric(QStyle::PM_SmallIconSize);
            for (auto* button : {minimize_, maximize_, close_}) {
                button->setIconSize(QSize{iconSize, iconSize});
            }
            minimize_->setIcon(window_.style()->standardIcon(QStyle::SP_TitleBarMinButton));
            close_->setIcon(window_.style()->standardIcon(QStyle::SP_TitleBarCloseButton));
            maximize_->setIcon(window_.style()->standardIcon(window_.isMaximized()
                                                                 ? QStyle::SP_TitleBarNormalButton
                                                                 : QStyle::SP_TitleBarMaxButton));
            const QString maximizeLabel = window_.isMaximized() ? tr("Restore") : tr("Maximize");
            maximize_->setAccessibleName(maximizeLabel);
            maximize_->setToolTip(maximizeLabel);
        }
        if (event->type() != QEvent::MouseButtonPress || window_.isMaximized() ||
            window_.isFullScreen()) {
            return QObject::eventFilter(watched, event);
        }
        const auto* widget = qobject_cast<QWidget*>(watched);
        if (widget == nullptr || widget->window() != &window_) {
            return QObject::eventFilter(watched, event);
        }
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton || window_.windowHandle() == nullptr) {
            return QObject::eventFilter(watched, event);
        }
        const QPoint point = window_.mapFromGlobal(mouse->globalPosition().toPoint());
        Qt::Edges edges;
        constexpr int resizeMargin = 4;
        if (point.x() < resizeMargin) {
            edges |= Qt::LeftEdge;
        } else if (point.x() >= window_.width() - resizeMargin) {
            edges |= Qt::RightEdge;
        }
        if (point.y() < resizeMargin) {
            edges |= Qt::TopEdge;
        } else if (point.y() >= window_.height() - resizeMargin) {
            edges |= Qt::BottomEdge;
        }
        if (edges != Qt::Edges{} && window_.windowHandle()->startSystemResize(edges)) {
            event->accept();
            return true;
        }
        return QObject::eventFilter(watched, event);
    }

  private:
    QMainWindow& window_;
    QSettings& settings_;
    WindowMenuBar* menu_{nullptr};
    QWidget* controls_{nullptr};
    QToolButton* minimize_{nullptr};
    QToolButton* maximize_{nullptr};
    QToolButton* close_{nullptr};
};

} // namespace aimora::studio::shell
