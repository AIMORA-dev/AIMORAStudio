// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include "aimora/studio/themes/interface_typography.hpp"

#include <QApplication>
#include <QFont>
#include <QProxyStyle>
#include <QSettings>
#include <QVariant>
#include <algorithm>
#include <memory>

namespace aimora::studio::shell {

class InterfaceScaleStyle final : public QProxyStyle {
  public:
    int pixelMetric(PixelMetric metric,
                    const QStyleOption* option = nullptr,
                    const QWidget* widget = nullptr) const override {
        const int value = QProxyStyle::pixelMetric(metric, option, widget);
        switch (metric) {
        case PM_ButtonMargin:
        case PM_MenuButtonIndicator:
        case PM_ButtonShiftHorizontal:
        case PM_ButtonShiftVertical:
        case PM_DefaultFrameWidth:
        case PM_ScrollBarExtent:
        case PM_ScrollBarSliderMin:
        case PM_SliderThickness:
        case PM_SliderLength:
        case PM_SplitterWidth:
        case PM_SmallIconSize:
        case PM_LargeIconSize:
        case PM_ButtonIconSize:
        case PM_ToolBarIconSize:
        case PM_ToolBarItemMargin:
        case PM_ToolBarItemSpacing:
        case PM_ToolBarFrameWidth:
        case PM_ToolBarHandleExtent:
        case PM_ToolBarSeparatorExtent:
        case PM_TabBarTabHSpace:
        case PM_TabBarTabVSpace:
        case PM_TabBarScrollButtonWidth:
        case PM_TabCloseIndicatorWidth:
        case PM_TabCloseIndicatorHeight:
        case PM_HeaderMargin:
        case PM_HeaderMarkSize:
        case PM_HeaderGripMargin:
        case PM_FocusFrameHMargin:
        case PM_FocusFrameVMargin:
        case PM_ToolTipLabelFrameWidth:
        case PM_ProgressBarChunkWidth:
        case PM_IndicatorWidth:
        case PM_IndicatorHeight:
        case PM_ExclusiveIndicatorWidth:
        case PM_ExclusiveIndicatorHeight:
        case PM_LayoutLeftMargin:
        case PM_LayoutTopMargin:
        case PM_LayoutRightMargin:
        case PM_LayoutBottomMargin:
        case PM_LayoutHorizontalSpacing:
        case PM_LayoutVerticalSpacing:
        case PM_MenuHMargin:
        case PM_MenuVMargin:
        case PM_MenuPanelWidth:
        case PM_MenuBarHMargin:
        case PM_MenuBarVMargin:
        case PM_DockWidgetSeparatorExtent:
        case PM_DockWidgetTitleMargin:
        case PM_DockWidgetTitleBarButtonMargin:
            return scaledMetric(value);
        default:
            return value;
        }
    }

    int layoutSpacing(QSizePolicy::ControlType first,
                      QSizePolicy::ControlType second,
                      Qt::Orientation orientation,
                      const QStyleOption* option = nullptr,
                      const QWidget* widget = nullptr) const override {
        return scaledMetric(QProxyStyle::layoutSpacing(first, second, orientation, option, widget));
    }

  private:
    static int scaledMetric(int value) {
        const QVariant configured = qApp->property("aimoraInterfaceScale");
        const int percent = configured.isValid() ? std::clamp(configured.toInt(), 75, 200) : 100;
        return value <= 0 ? value : std::max(1, (value * percent + 50) / 100);
    }
};

inline void setInterfaceScale(QApplication& application, QSettings& settings, int percent) {
    percent = std::clamp(percent, 75, 200);
    if (!application.property("aimoraInterfaceMetricStyleInstalled").toBool()) {
        // QApplication owns the style; the proxy owns its native platform base style.
        // Qt's external ownership transfer is not modeled by the Clang analyzer.
        // https://doc.qt.io/qt-6/qapplication.html#setStyle
        // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
        auto style = std::make_unique<InterfaceScaleStyle>();
        application.setStyle(style.release());
        application.setProperty("aimoraInterfaceMetricStyleInstalled", true);
        // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
    }
    constexpr auto baseFontProperty = "aimoraInterfaceBaseFont";
    if (!application.property(baseFontProperty).isValid()) {
        application.setProperty(baseFontProperty, application.font());
    }
    QFont font = application.property(baseFontProperty).value<QFont>();
    if (font.pointSizeF() > 0.0) {
        font.setPointSizeF(font.pointSizeF() * percent / 100.0);
    } else if (font.pixelSize() > 0) {
        font.setPixelSize(std::max(1, (font.pixelSize() * percent + 50) / 100));
    }
    application.setProperty("aimoraInterfaceScale", percent);
    application.setFont(font);
    application.setStyleSheet(themes::interfaceFontStyleSheet(application.styleSheet(), font));
    for (QWidget* widget : QApplication::allWidgets()) {
        widget->updateGeometry();
        widget->update();
    }
    settings.setValue(QStringLiteral("interface/scalePercent"), percent);
}

} // namespace aimora::studio::shell
