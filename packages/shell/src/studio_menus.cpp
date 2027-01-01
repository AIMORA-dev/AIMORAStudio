// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/protocol/service_client.hpp"
#include "aimora/studio/shell/compact_window_chrome.hpp"
#include "aimora/studio/shell/interface_scale.hpp"
#include "aimora/studio/shell/studio_shell.hpp"
#include "sheet_dialogs.hpp"

#include <QAction>
#include <QActionGroup>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPair>
#include <QSignalBlocker>
#include <aimora/studio/shell/drawing_layer_dialog.hpp>

namespace aimora::studio::shell {

void StudioMainWindow::createMenus() {
    auto* interfaceSettings = new QSettings{this};
#ifdef Q_OS_MACOS
    setWindowFlag(Qt::WindowFullscreenButtonHint);
    menuBar()->setNativeMenuBar(true);
#else
    auto* chrome = new CompactWindowChrome{*this, *interfaceSettings};
#endif
    const QList<QPair<QString, QString>> menuDefinitions{
        {QStringLiteral("file"), tr("&File")},
        {QStringLiteral("edit"), tr("&Edit")},
        {QStringLiteral("view"), tr("&View")},
        {QStringLiteral("draw"), tr("&Draw")},
        {QStringLiteral("modify"), tr("&Modify")},
        {QStringLiteral("electrical"), tr("&Electrical")},
        {QStringLiteral("studies"), tr("&Studies")},
        {QStringLiteral("results"), tr("&Results")},
        {QStringLiteral("output"), tr("&Output")},
        {QStringLiteral("tools"), tr("&Tools")},
#ifdef Q_OS_MACOS
        {QStringLiteral("window"), tr("&Window")},
#endif
        {QStringLiteral("help"), tr("&Help")},
    };

    for (const auto& [id, title] : menuDefinitions) {
        QMenu* created = menuBar()->addMenu(title);
        created->setObjectName(QStringLiteral("menu.") + id);
        menus_.insert(id, created);
    }

    drawingViewsMenu_ = menu(QStringView{u"view"})->addMenu(tr("Drawing Views"));
    drawingViewsMenu_->setObjectName(QStringLiteral("menu.drawing-views"));
    drawingViewsMenu_->setEnabled(false);

    QAction* newProject = registerAction(
        QStringLiteral("file.new"), tr("New Project"), QStringLiteral("File"), QKeySequence::New);
    newProject->setEnabled(false);
    newProject->setStatusTip(tr("Create a canonical drawing project through the Julia service."));
    connect(newProject, &QAction::triggered, this, [this]() {
        if (projectFileActionHandler_) {
            projectFileActionHandler_(true);
            return;
        }
        const QString path = QFileDialog::getSaveFileName(
            this, tr("New Drawing Project"), {}, tr("AIMORA Projects (*.aimora.yaml)"));
        if (!path.isEmpty()) {
            static_cast<void>(createDrawingProject(path, QFileInfo{path}.completeBaseName()));
        }
    });
    menu(QStringView{u"file"})->addAction(newProject);

    QAction* openProject = registerAction(QStringLiteral("file.open"),
                                          tr("Open Project"),
                                          QStringLiteral("File"),
                                          QKeySequence::Open);
    openProject->setEnabled(false);
    openProject->setStatusTip(tr("Open a canonical drawing project through the Julia service."));
    connect(openProject, &QAction::triggered, this, [this]() {
        if (projectFileActionHandler_) {
            projectFileActionHandler_(false);
            return;
        }
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Open Drawing Project"), {}, tr("AIMORA Projects (*.aimora.yaml)"));
        if (!path.isEmpty()) {
            static_cast<void>(openDrawingProject(path));
        }
    });
    menu(QStringView{u"file"})->addAction(openProject);

    QAction* saveProject = registerAction(QStringLiteral("file.save"),
                                          tr("Save Project"),
                                          QStringLiteral("File"),
                                          QKeySequence::Save);
    saveProject->setEnabled(false);
    saveProject->setStatusTip(tr("Save the current canonical drawing through the Julia service."));
    connect(saveProject, &QAction::triggered, this, [this]() {
        static_cast<void>(saveDrawingProject());
    });
    menu(QStringView{u"file"})->addAction(saveProject);
    auto* exchange = registerAction(
        QStringLiteral("file.export-dxf"), tr("Export DXF..."), QStringLiteral("File"));
    exchange->setEnabled(false);
    exchange->setStatusTip(
        tr("Export editable model-space lines, polylines, circles, arcs, ellipses and unstyled, "
           "unbound single-line ASCII labels, including shared blocks placed by translation. "
           "Electrical networks are excluded."));
    menu(QStringView{u"file"})->addAction(exchange);

#ifdef Q_OS_MACOS
    QAction* closeWindow = registerAction(
        QStringLiteral("file.close"), tr("Close Window"), QStringLiteral("File"),
            QKeySequence::Close);
    connect(closeWindow, &QAction::triggered, this, &QWidget::close);
    menu(QStringView{u"file"})->addAction(closeWindow);

    QAction* minimizeWindow = registerAction(
        QStringLiteral("window.minimize"), tr("Minimize"), QStringLiteral("Window"),
        QKeySequence{Qt::CTRL | Qt::Key_M});
    connect(minimizeWindow, &QAction::triggered, this, &QWidget::showMinimized);
    menu(QStringView{u"window"})->addAction(minimizeWindow);
#endif
    menu(QStringView{u"file"})->addSeparator();
    QAction* quitAction = registerAction(
        QStringLiteral("file.quit"), tr("Quit"), QStringLiteral("File"), QKeySequence::Quit);
    connect(quitAction, &QAction::triggered, this, []() { QCoreApplication::quit(); });
    menu(QStringView{u"file"})->addAction(quitAction);

    QAction* undoAction = registerAction(
        QStringLiteral("edit.undo"), tr("Undo"), QStringLiteral("Edit"), QKeySequence::Undo);
    undoAction->setEnabled(false);
    undoAction->setStatusTip(tr("Undo the last retained canonical drawing transaction."));
    connect(undoAction, &QAction::triggered, drawingWorkspace_, [this]() {
        static_cast<void>(drawingWorkspace_->executeCommandText(QStringView{u"edit.undo"}));
    });
    menu(QStringView{u"edit"})->addAction(undoAction);

    QAction* redoAction = registerAction(
        QStringLiteral("edit.redo"), tr("Redo"), QStringLiteral("Edit"), QKeySequence::Redo);
    redoAction->setEnabled(false);
    redoAction->setStatusTip(tr("Redo the last undone canonical drawing transaction."));
    connect(redoAction, &QAction::triggered, drawingWorkspace_, [this]() {
        static_cast<void>(drawingWorkspace_->executeCommandText(QStringView{u"edit.redo"}));
    });
    menu(QStringView{u"edit"})->addAction(redoAction);

    QAction* selectAllAction = registerAction(QStringLiteral("edit.select-all"),
                                              tr("Select All Drawing Objects (Ctrl+A)"),
                                              QStringLiteral("Edit"));
    selectAllAction->setStatusTip(
        tr("Select all displayed drawing objects; Ctrl+A in text fields selects text instead."));
    connect(selectAllAction, &QAction::triggered, drawingWorkspace_, [this]() {
        static_cast<void>(drawingWorkspace_->selectAllDrawingItems());
    });
    menu(QStringView{u"edit"})->addAction(selectAllAction);

    QMenu* themeMenu = menu(QStringView{u"view"})->addMenu(tr("Theme"));
    setInterfaceScale(
        *qApp,
        *interfaceSettings,
        interfaceSettings->value(QStringLiteral("interface/scalePercent"), 100).toInt());
    QMenu* scaleMenu = menu(QStringView{u"view"})->addMenu(tr("Interface Scale"));
    scaleMenu->setObjectName(QStringLiteral("menu.view.interface-scale"));
#ifndef Q_OS_MACOS
    QMenu* controlsMenu = menu(QStringView{u"view"})->addMenu(tr("Window Controls"));
    for (const QString& side : {QStringLiteral("left"), QStringLiteral("right")}) {
        QAction* placement = controlsMenu->addAction(
            side == QStringLiteral("left") ? tr("Place on Left") : tr("Place on Right"));
        connect(
            placement, &QAction::triggered, chrome, [chrome, side]() { chrome->applySide(side); });
    }
#endif
    const auto addScaleAction = [this, scaleMenu, interfaceSettings](const QString& id,
                                                                     const QString& label,
                                                                     const QString& shortcut,
                                                                     int delta) {
        QAction* action = registerAction(id, label, QStringLiteral("View"), QKeySequence{shortcut});
        action->setStatusTip(
            tr("Resize interface text without changing drawing geometry or zoom."));
        scaleMenu->addAction(action);
        connect(action, &QAction::triggered, this, [interfaceSettings, delta]() {
            const int current = qApp->property("aimoraInterfaceScale").toInt();
            setInterfaceScale(*qApp, *interfaceSettings, delta == 0 ? 100 : current + delta);
        });
    };
    addScaleAction(QStringLiteral("view.interface-larger"),
                   tr("Larger Interface"),
                   QStringLiteral("Ctrl+Alt++"),
                   5);
    addScaleAction(QStringLiteral("view.interface-smaller"),
                   tr("Smaller Interface"),
                   QStringLiteral("Ctrl+Alt+-"),
                   -5);
    addScaleAction(QStringLiteral("view.interface-reset"),
                   tr("Reset Interface Scale"),
                   QStringLiteral("Ctrl+Alt+0"),
                   0);
    themeMenu->setObjectName(QStringLiteral("menu.view.theme"));
    themeActionGroup_ = new QActionGroup{this};
    themeActionGroup_->setExclusive(true);

    const QList<QPair<themes::ThemeMode, QString>> themeDefinitions{
        {themes::ThemeMode::System, tr("Follow System")},
        {themes::ThemeMode::Light, tr("Light")},
        {themes::ThemeMode::Dark, tr("Dark")},
    };
    for (const auto& [mode, label] : themeDefinitions) {
        const QString id = QStringLiteral("view.theme.%1").arg(themes::toString(mode));
        QAction* themeAction = registerAction(id, label, QStringLiteral("View"));
        themeAction->setCheckable(true);
        themeAction->setData(themes::toString(mode));
        themeActionGroup_->addAction(themeAction);
        themeMenu->addAction(themeAction);
        connect(themeAction, &QAction::triggered, this, [this, mode]() {
            themeController_.setRequestedMode(mode);
        });
    }

    menu(QStringView{u"view"})->addSeparator();
    QAction* resetWorkspaceAction = registerAction(QStringLiteral("view.reset-workspace"),
                                                   tr("Reset Workspace"),
                                                   QStringLiteral("View"),
                                                   QKeySequence{QStringLiteral("Ctrl+Shift+0")});
    connect(resetWorkspaceAction, &QAction::triggered, this, &StudioMainWindow::resetWorkspace);
    menu(QStringView{u"view"})->addAction(resetWorkspaceAction);

    QAction* zoomExtentsAction = registerAction(
        QStringLiteral("view.zoom-extents"), tr("Zoom Extents (Z, E)"), QStringLiteral("View"));
    zoomExtentsAction->setStatusTip(
        tr("Fit drawing geometry and annotations without changing the project."));
    connect(zoomExtentsAction, &QAction::triggered, drawingWorkspace_, [this]() {
        static_cast<void>(drawingWorkspace_->zoomToExtents());
    });
    menu(QStringView{u"view"})->addAction(zoomExtentsAction);

    menu(QStringView{u"view"})->addSeparator();
    QAction* gridSnapAction = registerAction(QStringLiteral("view.grid-snap"),
                                             tr("Grid Snap"),
                                             QStringLiteral("View"),
                                             QKeySequence{QStringLiteral("F9")});
    gridSnapAction->setCheckable(true);
    gridSnapAction->setChecked(drawingWorkspace_->gridSnapEnabled());
    connect(gridSnapAction, &QAction::toggled, drawingWorkspace_, [this](bool enabled) {
        drawingWorkspace_->setGridSnapEnabled(enabled);
    });
    menu(QStringView{u"view"})->addAction(gridSnapAction);

    QAction* gridDisplayAction = registerAction(QStringLiteral("view.grid-display"),
                                                tr("Display Grid"),
                                                QStringLiteral("View"),
                                                QKeySequence{QStringLiteral("F7")});
    gridDisplayAction->setCheckable(true);
    gridDisplayAction->setAutoRepeat(false);
    gridDisplayAction->setChecked(drawingWorkspace_->gridVisible());
    gridDisplayAction->setStatusTip(
        tr("Show or hide the drawing grid without changing grid snapping."));
    connect(gridDisplayAction, &QAction::toggled, drawingWorkspace_, [this](bool visible) {
        drawingWorkspace_->setGridVisible(visible);
    });
    menu(QStringView{u"view"})->addAction(gridDisplayAction);

    QAction* objectSnapAction = registerAction(QStringLiteral("view.object-snap"),
                                               tr("Object Snap"),
                                               QStringLiteral("View"),
                                               QKeySequence{QStringLiteral("F3")});
    objectSnapAction->setCheckable(true);
    objectSnapAction->setAutoRepeat(false);
    objectSnapAction->setChecked(drawingWorkspace_->objectSnapEnabled());
    objectSnapAction->setStatusTip(
        tr("Toggle object snapping without changing engineering connectivity."));
    connect(objectSnapAction, &QAction::toggled, drawingWorkspace_, [this](bool enabled) {
        drawingWorkspace_->setObjectSnapEnabled(enabled);
    });
    menu(QStringView{u"view"})->addAction(objectSnapAction);

    QAction* plotLineweightPreview = registerAction(QStringLiteral("view.plot-lineweights"),
                                                    tr("Plot Lineweight Preview"),
                                                    QStringLiteral("View"));
    plotLineweightPreview->setCheckable(true);
    connect(plotLineweightPreview, &QAction::toggled, this, [this](const bool enabled) {
        setPlotLineweightPreview(enabled);
    });
    menu(QStringView{u"view"})->addAction(plotLineweightPreview);

    auto* segmentSnapMenu = menu(QStringView{u"view"})->addMenu(tr("Segment Snap Mode"));
    QAction* automaticSegmentSnap = registerAction(QStringLiteral("view.segment-snap-off"),
                                                   tr("Standard Object Snaps"),
                                                   QStringLiteral("View"));
    QAction* nearestSegmentSnap = registerAction(QStringLiteral("view.segment-snap-nearest"),
                                                 tr("Nearest Point on Segment or Circular Curve"),
                                                 QStringLiteral("View"));
    QAction* perpendicularSegmentSnap =
        registerAction(QStringLiteral("view.segment-snap-perpendicular"),
                       tr("Perpendicular to Straight Segment"),
                       QStringLiteral("View"));
    QAction* tangentCurveSnap = registerAction(QStringLiteral("view.segment-snap-tangent"),
                                               tr("Tangent to Circle, Circular Arc, or Ellipse"),
                                               QStringLiteral("View"));
    QAction* extensionSnap = registerAction(QStringLiteral("view.segment-snap-extension"),
                                            tr("Straight-Line Extension"),
                                            QStringLiteral("View"));
    const auto syncSegmentSnaps = [this,
                                   automaticSegmentSnap,
                                   nearestSegmentSnap,
                                   perpendicularSegmentSnap,
                                   tangentCurveSnap,
                                   extensionSnap] {
        const auto kind = drawingWorkspace_->segmentSnapKind();
        automaticSegmentSnap->setChecked(kind == commands::SnapKind::None);
        nearestSegmentSnap->setChecked(kind == commands::SnapKind::Nearest);
        perpendicularSegmentSnap->setChecked(kind == commands::SnapKind::Perpendicular);
        tangentCurveSnap->setChecked(kind == commands::SnapKind::Tangent);
        extensionSnap->setChecked(kind == commands::SnapKind::Extension);
    };
    for (auto* action : {automaticSegmentSnap,
                         nearestSegmentSnap,
                         perpendicularSegmentSnap,
                         tangentCurveSnap,
                         extensionSnap}) {
        action->setCheckable(true);
        action->setAutoRepeat(false);
        segmentSnapMenu->addAction(action);
    }
    nearestSegmentSnap->setStatusTip(
        tr("Snap to exact straight segments, circles, circular arcs, and ellipses. F3 toggles "
           "object snapping."));
    perpendicularSegmentSnap->setStatusTip(
        tr("After choosing a command base point, snap its perpendicular foot within a straight "
           "segment. Curves and extensions are excluded."));
    tangentCurveSnap->setStatusTip(
        tr("After choosing a command base point outside a circle, circular arc, or ellipse, "
           "snap to the nearest valid analytic tangent point."));
    extensionSnap->setStatusTip(
        tr("Snap just beyond either endpoint of an exact straight line or path edge; "
           "curves and distant extensions are excluded."));
    connect(automaticSegmentSnap, &QAction::triggered, drawingWorkspace_, [this, syncSegmentSnaps] {
        drawingWorkspace_->setSegmentSnapKind(commands::SnapKind::None);
        syncSegmentSnaps();
    });
    connect(nearestSegmentSnap, &QAction::triggered, drawingWorkspace_, [this, syncSegmentSnaps] {
        drawingWorkspace_->setSegmentSnapKind(commands::SnapKind::Nearest);
        syncSegmentSnaps();
    });
    connect(
        perpendicularSegmentSnap, &QAction::triggered, drawingWorkspace_, [this, syncSegmentSnaps] {
            drawingWorkspace_->setSegmentSnapKind(commands::SnapKind::Perpendicular);
            syncSegmentSnaps();
        });
    connect(tangentCurveSnap, &QAction::triggered, drawingWorkspace_, [this, syncSegmentSnaps] {
        drawingWorkspace_->setSegmentSnapKind(commands::SnapKind::Tangent);
        syncSegmentSnaps();
    });
    connect(extensionSnap, &QAction::triggered, drawingWorkspace_, [this, syncSegmentSnaps] {
        drawingWorkspace_->setSegmentSnapKind(commands::SnapKind::Extension);
        syncSegmentSnaps();
    });
    connect(segmentSnapMenu, &QMenu::aboutToShow, drawingWorkspace_, syncSegmentSnaps);
    syncSegmentSnaps();

    QAction* orthoAction = registerAction(QStringLiteral("view.ortho"),
                                          tr("Ortho Constraint"),
                                          QStringLiteral("View"),
                                          QKeySequence{QStringLiteral("F8")});
    orthoAction->setCheckable(true);
    connect(orthoAction, &QAction::toggled, drawingWorkspace_, [this, orthoAction](bool enabled) {
        drawingWorkspace_->setOrthoEnabled(enabled);
        if (enabled) {
            if (QAction* polar = commandAction(QStringView{u"view.polar"}); polar != nullptr) {
                const QSignalBlocker blocker{polar};
                polar->setChecked(false);
            }
        }
        orthoAction->setChecked(drawingWorkspace_->orthoEnabled());
    });
    menu(QStringView{u"view"})->addAction(orthoAction);

    QAction* polarAction = registerAction(QStringLiteral("view.polar"),
                                          tr("Polar Constraint"),
                                          QStringLiteral("View"),
                                          QKeySequence{QStringLiteral("F10")});
    polarAction->setCheckable(true);
    connect(polarAction, &QAction::toggled, drawingWorkspace_, [this, polarAction](bool enabled) {
        drawingWorkspace_->setPolarEnabled(enabled);
        if (enabled) {
            if (QAction* ortho = commandAction(QStringView{u"view.ortho"}); ortho != nullptr) {
                const QSignalBlocker blocker{ortho};
                ortho->setChecked(false);
            }
        }
        polarAction->setChecked(drawingWorkspace_->polarEnabled());
    });
    menu(QStringView{u"view"})->addAction(polarAction);

    const auto addDrawingAction = [this](const QString& id,
                                         const QString& label,
                                         const QString& category,
                                         const QString& menuId) {
        QAction* action = registerAction(id, label, category);
        action->setEnabled(false);
        action->setStatusTip(
            tr("Enter coordinates or pick points; Enter completes and Esc cancels."));
        menu(QStringView{menuId})->addAction(action);
        connect(action, &QAction::triggered, drawingWorkspace_, [this, id]() {
            if (drawingWorkspace_->executeCommandText(QStringView{id})) {
                drawingWorkspace_->interactionSurface()->setFocus(Qt::ShortcutFocusReason);
            }
        });
    };
    addDrawingAction(QStringLiteral("draw.polyline"),
                     tr("Connected Line / Path (PL)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    commandAction(QStringView{u"draw.polyline"})
        ->setStatusTip(
            tr("Pick connected vertices; Enter finishes one editable object. Drag its "
               "body to move the whole path; drag a grip to reshape it. U undoes a "
               "vertex; C closes; Esc cancels. This is drafting, not an electrical wire."));
    addDrawingAction(QStringLiteral("draw.line"),
                     tr("Drafting Line (L)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    commandAction(QStringView{u"draw.line"})
        ->setStatusTip(
            tr("AutoCAD-compatible LINE creates independent segments. Use Connected "
               "Line / Path (PL) for one object, or J to join existing drafting lines."));
    addDrawingAction(QStringLiteral("clipboard.copy"),
                     tr("Copy with Base Point (COPYCLIP)"),
                     QStringLiteral("Edit"),
                     QStringLiteral("edit"));
    addDrawingAction(QStringLiteral("clipboard.cut"),
                     tr("Cut with Base Point (CUTCLIP)"),
                     QStringLiteral("Edit"),
                     QStringLiteral("edit"));
    addDrawingAction(QStringLiteral("clipboard.paste"),
                     tr("Paste at Point (PASTECLIP)"),
                     QStringLiteral("Edit"),
                     QStringLiteral("edit"));
    const QList<QPair<QString, QKeySequence::StandardKey>> clipboardShortcuts{
        {QStringLiteral("clipboard.copy"), QKeySequence::Copy},
        {QStringLiteral("clipboard.cut"), QKeySequence::Cut},
        {QStringLiteral("clipboard.paste"), QKeySequence::Paste},
    };
    for (const auto& [id, shortcut] : clipboardShortcuts) {
        QAction* action = commandAction(QStringView{id});
        action->setShortcut(QKeySequence{shortcut});
        action->setShortcutContext(Qt::WidgetShortcut);
        action->setAutoRepeat(false);
        removeAction(action);
        drawingWorkspace_->interactionSurface()->addAction(action);
        action->setStatusTip(
            tr("Copy/Cut: select drafting objects, specify a base point, then Enter. Paste: "
               "specify an insertion point, then Enter. Electrical bindings are not copied."));
    }
    addDrawingAction(QStringLiteral("draw.rectangle"),
                     tr("Rectangle (REC)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    addDrawingAction(QStringLiteral("draw.text"),
                     tr("Text (T)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    addDrawingAction(QStringLiteral("draw.circle"),
                     tr("Circle (C)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    addDrawingAction(
        QStringLiteral("draw.arc"), tr("Arc (A)"), QStringLiteral("Draw"), QStringLiteral("draw"));
    addDrawingAction(QStringLiteral("draw.ellipse"),
                     tr("Ellipse (EL)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    addDrawingAction(QStringLiteral("draw.dimension"),
                     tr("Aligned Dimension (DIM/DLI)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    addDrawingAction(QStringLiteral("draw.radius_dimension"),
                     tr("Radius Dimension (DRA)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    addDrawingAction(QStringLiteral("draw.diameter_dimension"),
                     tr("Diameter Dimension (DDIA)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    addDrawingAction(QStringLiteral("draw.angle_dimension"),
                     tr("Angular Dimension (DAN)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    addDrawingAction(QStringLiteral("draw.hatch"),
                     tr("Hatch (H/BHATCH)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    addDrawingAction(QStringLiteral("draw.table"),
                     tr("Table (TB/TABLE)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    addDrawingAction(QStringLiteral("draw.leader"),
                     tr("Leader (LE)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    commandAction(QStringView{u"draw.ellipse"})
        ->setStatusTip(tr("Pick or enter opposite bounding corners for an axis-aligned ellipse; "
                          "Enter finishes; Esc cancels."));
    commandAction(QStringView{u"draw.arc"})
        ->setStatusTip(tr("Pick or enter start, through, and end points. U undoes a point; Enter "
                          "finishes; Esc cancels."));
    commandAction(QStringView{u"draw.dimension"})
        ->setStatusTip(tr("Pick two extension origins, then an offset point. Julia stores the "
                          "associative exact dimension; Enter finishes; Esc cancels."));
    commandAction(QStringView{u"draw.radius_dimension"})
        ->setStatusTip(tr("Pick a center and circumference point; Julia stores an exact radius "
                          "dimension."));
    commandAction(QStringView{u"draw.diameter_dimension"})
        ->setStatusTip(tr("Pick a center and circumference point; Julia stores an exact diameter "
                          "dimension."));
    commandAction(QStringView{u"draw.angle_dimension"})
        ->setStatusTip(tr("Pick a vertex and two ray points; Julia stores an exact associative "
                          "angular dimension."));
    commandAction(QStringView{u"draw.hatch"})
        ->setStatusTip(tr("Pick a closed polygon boundary; Julia stores the exact boundary and "
                          "renders bounded deterministic crosshatching."));
    commandAction(QStringView{u"draw.table"})
        ->setStatusTip(tr("Pick an insertion point, enter tab-separated rows and cell dimensions; "
                          "Julia stores editable cell labels and grouped grid geometry."));
    commandAction(QStringView{u"draw.leader"})
        ->setStatusTip(tr("Pick two or more points; the final segment receives a deterministic "
                          "arrowhead. Enter finishes; Esc cancels."));
    commandAction(QStringView{u"draw.circle"})
        ->setStatusTip(tr("Pick or enter the center, then enter a positive radius to finish, or "
                          "pick a circumference point and press Enter."));
    addDrawingAction(QStringLiteral("modify.move"),
                     tr("Move (M)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"modify.move"})
        ->setStatusTip(tr("Shift-drag a selected path segment to move it. Drag a midpoint grip "
                          "without Shift to add a bend."));
    addDrawingAction(QStringLiteral("modify.rotate"),
                     tr("Rotate by Angle (RO)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("block.create"),
                     tr("Create Geometry Block (B)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("block.insert"),
                     tr("Insert Geometry Block (I)"),
                     QStringLiteral("Draw"),
                     QStringLiteral("draw"));
    addDrawingAction(QStringLiteral("measure.distance"),
                     tr("Measure Distance (DI)"),
                     QStringLiteral("Tools"),
                     QStringLiteral("tools"));
    addDrawingAction(QStringLiteral("measure.area"),
                     tr("Measure Polygon Area (AREA)"),
                     QStringLiteral("Tools"),
                     QStringLiteral("tools"));
    commandAction(QStringView{u"measure.distance"})
        ->setStatusTip(tr("Specify two points and press Enter. Julia reports distance and exact "
                          "displacement without editing the drawing."));
    commandAction(QStringView{u"measure.area"})
        ->setStatusTip(tr("Specify a simple polygon in boundary order and press Enter. Julia "
                          "reports exact area; self-intersecting boundaries are rejected."));
    addDrawingAction(QStringLiteral("block.explode"),
                     tr("Explode Geometry Block (BX)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("block.rename"),
                     tr("Rename Geometry Block (BRENAME)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("block.delete"),
                     tr("Remove Unused Block (BPURGE)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("block.rebase"),
                     tr("Change Block Base Point (BBASE)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("block.add"),
                     tr("Add Selected Objects to Block (BADD)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("block.remove"),
                     tr("Detach Selected Block Member (BREMOVE)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("group.create"),
                     tr("Group Selected Objects (GROUP)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("group.rename"),
                     tr("Rename Group (GRENAME)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("group.ungroup"),
                     tr("Ungroup Objects (UNGROUP)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("selection_set.create"),
                     tr("Save Selection Set (SSAVE)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("selection_set.delete"),
                     tr("Delete Selection Set (SDEL)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("selection_set.rename"),
                     tr("Rename Selection Set (SRENAME)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("selection_set.apply"),
                     tr("Apply Selection Set (SSET)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"block.add"})
        ->setStatusTip(tr("Select geometry or unbound text, specify its source base point, then "
                          "choose a shared block. Objects move into the definition and every "
                          "instance updates. Undo restores independent objects."));
    commandAction(QStringView{u"block.remove"})
        ->setStatusTip(
            tr("Select a displayed member of a reusable block and press Enter, then "
               "choose its block. The member detaches at the selected instance; other "
               "instances keep the remaining shared definition. Undo restores sharing."));
    commandAction(QStringView{u"group.create"})
        ->setStatusTip(tr("Select direct drafting objects in one view and press Enter to create a "
                          "named non-electrical group. Grouping never changes topology."));
    commandAction(QStringView{u"group.rename"})
        ->setStatusTip(
            tr("Press Enter to rename a group without changing its members or topology."));
    commandAction(QStringView{u"group.ungroup"})
        ->setStatusTip(tr("Press Enter and choose a named group to remove its grouping without "
                          "deleting the member objects."));
    commandAction(QStringView{u"selection_set.create"})
        ->setStatusTip(tr("Save the current direct drafting selection under a reusable name."));
    commandAction(QStringView{u"selection_set.delete"})
        ->setStatusTip(tr("Remove a saved selection set; its member objects remain unchanged."));
    commandAction(QStringView{u"selection_set.rename"})
        ->setStatusTip(tr("Rename a saved selection set without changing its members."));
    commandAction(QStringView{u"selection_set.apply"})
        ->setStatusTip(tr("Recall a saved selection set into the current drawing selection."));
    commandAction(QStringView{u"block.rebase"})
        ->setStatusTip(
            tr("Enter a new base point in definition coordinates, then choose a block. Existing "
               "direct and nested instances stay fixed; Undo restores the old base."));
    commandAction(QStringView{u"block.rename"})
        ->setStatusTip(tr("Press Enter to rename a shared block definition without changing its "
                          "instances or geometry."));
    commandAction(QStringView{u"block.delete"})
        ->setStatusTip(tr("Press Enter to choose an unused definition to remove. Referenced blocks "
                          "cannot be removed; Undo restores the definition and members."));
    commandAction(QStringView{u"block.create"})
        ->setStatusTip(tr("Select geometry, specify a base point, press Enter and name the "
                          "reusable block. Undo restores the independent members."));
    commandAction(QStringView{u"block.insert"})
        ->setStatusTip(
            tr("Specify an insertion point, press Enter and choose a block from this document."));
    commandAction(QStringView{u"block.explode"})
        ->setStatusTip(tr("Select block instances and press Enter to make their geometry "
                          "independent. Reusable definitions remain available."));
    addDrawingAction(QStringLiteral("layer.create"),
                     tr("New Layer (LAYERNEW)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    QAction* currentLayer = registerAction(
        QStringLiteral("layer.current"), tr("Current Drawing Layer..."), QStringLiteral("Modify"));
    currentLayer->setEnabled(false);
    currentLayer->setStatusTip(
        tr("Choose a visible layer for new drawing objects. Existing objects are unchanged; the "
           "choice resets when opening a project."));
    menu(QStringView{u"modify"})->addAction(currentLayer);
    connect(currentLayer, &QAction::triggered, this, [this]() {
        QJsonArray visibleLayers;
        for (const auto& value : drawingLayers_) {
            if (value.toObject().value(QStringLiteral("visible")).toBool()) {
                visibleLayers.append(value);
            }
        }
        const auto selection = promptDrawingLayerEdit(this,
                                                      QStringView{u"layer.current"},
                                                      visibleLayers,
                                                      QStringView{currentDrawingLayerId_});
        if (selection.has_value()) {
            currentDrawingLayerId_ = selection->value(QStringLiteral("layer_id")).toString();
        }
    });
    addDrawingAction(QStringLiteral("layer.update"),
                     tr("Edit Layers (LA)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("layer.delete"),
                     tr("Delete Empty Layer (LDEL)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"layer.delete"})
        ->setStatusTip(tr("Press Enter to choose an empty layer to delete. The current layer "
                          "cannot be deleted; Undo restores a deleted layer."));
    addDrawingAction(QStringLiteral("modify.layer"),
                     tr("Assign Layer (CHL)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("modify.appearance"),
                     tr("Appearance and Typography (CHPROP)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("modify.link"),
                     tr("Edit External Link (LINK)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("modify.unlink"),
                     tr("Remove External Link (UNLINK)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"modify.link"})
        ->setStatusTip(tr("Select one independent drafting object and press Enter to attach "
                          "or edit its HTTPS reference. Links are never opened automatically."));
    commandAction(QStringView{u"modify.unlink"})
        ->setStatusTip(tr("Select one linked drafting object and press Enter to remove its "
                          "external reference. Undo restores the link."));
    addDrawingAction(QStringLiteral("cross_reference.update"),
                     tr("Associative Annotation (XREF)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("cross_reference.detach"),
                     tr("Detach Annotation Association"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("modify.break_at_point"),
                     tr("Split Line at Point (BREAKATPOINT)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("modify.trim"),
                     tr("Trim Line (TRIM)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"modify.trim"})
        ->setStatusTip(tr("Select two independent lines. Enter their exact intersection, then "
                          "a point on the part to keep; press Enter. "
                          "The other line is unchanged."));
    addDrawingAction(QStringLiteral("modify.extend"),
                     tr("Extend Line to Boundary (EXTEND)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"modify.extend"})
        ->setStatusTip(tr("Select two independent lines. Enter an exact point on the boundary "
                          "beyond the source line, then a point inside the source; press Enter."));
    addDrawingAction(QStringLiteral("modify.offset_through"),
                     tr("Offset Line Through Point (OFFSET)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"modify.offset_through"})
        ->setStatusTip(tr("Select one independent line and enter an off-line point. A parallel "
                          "line of equal length is created through that point."));
    addDrawingAction(QStringLiteral("modify.reverse_path"),
                     tr("Reverse Path Direction (REVERSE)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"modify.reverse_path"})
        ->setStatusTip(tr("Select drafting lines, polylines, or unbound routes and press Enter to "
                          "reverse their direction. Electrical connectivity is unchanged."));
    commandAction(QStringView{u"modify.break_at_point"})
        ->setStatusTip(
            tr("Select drafting lines, enter or snap one exact interior point, and press Enter. "
               "Undo restores the original lines; electrical connections are unchanged."));
    commandAction(QStringView{u"modify.appearance"})
        ->setStatusTip(tr("Select drafting objects and press Enter to edit stroke properties, or "
                          "select unbound labels to edit font family, size, bold, and italic. "
                          "Unspecified properties are preserved."));
    commandAction(QStringView{u"layer.create"})
        ->setStatusTip(tr("Press Enter to create a named drawing layer."));
    commandAction(QStringView{u"layer.update"})
        ->setStatusTip(tr("Press Enter to rename a layer or change its visibility and printing "
                          "flags. Undo restores the previous settings."));
    commandAction(QStringView{u"modify.layer"})
        ->setStatusTip(tr("Select drafting objects and press Enter to choose their layer. Hidden "
                          "layers hide assigned objects without deleting them."));
    addDrawingAction(QStringLiteral("modify.join_lines"),
                     tr("Join Drafting Lines (J)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"modify.join_lines"})
        ->setStatusTip(tr("Select exactly connected drafting lines and press Enter to make one "
                          "polyline. Gaps, branches, duplicate segments and incompatible styles "
                          "are rejected; no electrical connectivity is inferred."));
    addDrawingAction(QStringLiteral("modify.explode_paths"),
                     tr("Explode Drafting Paths (X)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"modify.explode_paths"})
        ->setStatusTip(
            tr("Select polylines or rectangles and press Enter to create independent lines. Blocks "
               "and electrical objects are not supported; Undo restores the original paths."));
    addDrawingAction(QStringLiteral("modify.text"),
                     tr("Edit Text (ED)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"modify.text"})
        ->setStatusTip(
            tr("Select drafting labels and press Enter to replace their text. Positions and "
               "identities stay unchanged; engineering-bound labels cannot be edited here."));
    addDrawingAction(QStringLiteral("modify.align_anchor_x"),
                     tr("Align Anchors X (AX)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("modify.align_anchor_y"),
                     tr("Align Anchors Y (AY)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("modify.distribute_anchor_x"),
                     tr("Distribute Anchors X (DX)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("modify.distribute_anchor_y"),
                     tr("Distribute Anchors Y (DY)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    for (const QString& id :
         {QStringLiteral("modify.align_anchor_x"), QStringLiteral("modify.align_anchor_y")}) {
        commandAction(QStringView{id})
            ->setStatusTip(
                tr("Select at least two drafting objects; pick a target coordinate and press "
                   "Enter. Aligns first defining points or text anchors, not bounding edges."));
    }
    for (const QString& id : {QStringLiteral("modify.distribute_anchor_x"),
                              QStringLiteral("modify.distribute_anchor_y")}) {
        commandAction(QStringView{id})
            ->setStatusTip(
                tr("Select at least three drafting objects and press Enter. Spaces anchors equally "
                   "between fixed extremes; non-decimal spacing is rejected without rounding."));
    }
    addDrawingAction(QStringLiteral("modify.rotate_quarter"),
                     tr("Rotate 90 Degrees (R90)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"modify.rotate_quarter"})
        ->setStatusTip(tr("Select drafting objects, then pick or enter the rotation pivot. Enter "
                          "applies a positive 90-degree turn; text stays upright."));
    addDrawingAction(QStringLiteral("modify.mirror_horizontal"),
                     tr("Mirror Horizontal (MIH)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("modify.mirror_vertical"),
                     tr("Mirror Vertical (MIV)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"modify.mirror_horizontal"})
        ->setStatusTip(tr("Select drafting objects, then pick or enter a point on the horizontal "
                          "mirror line. Enter applies; text stays upright."));
    commandAction(QStringView{u"modify.mirror_vertical"})
        ->setStatusTip(tr("Select drafting objects, then pick or enter a point on the vertical "
                          "mirror line. Enter applies; text stays upright."));
    addDrawingAction(QStringLiteral("modify.copy"),
                     tr("Copy (CO)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    addDrawingAction(QStringLiteral("modify.scale"),
                     tr("Scale Geometry (SC)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    commandAction(QStringView{u"modify.scale"})
        ->setStatusTip(tr("Select drafting geometry, pick a pivot, then type a positive scale "
                          "factor; blank Enter opens the factor dialog."));
    addDrawingAction(QStringLiteral("modify.erase"),
                     tr("Erase (E)"),
                     QStringLiteral("Modify"),
                     QStringLiteral("modify"));
    QAction* equipmentLibraryAction = registerAction(QStringLiteral("electrical.equipment-library"),
                                                     tr("Equipment Library"),
                                                     QStringLiteral("Electrical"),
                                                     QKeySequence{QStringLiteral("Ctrl+Shift+L")});
    equipmentLibraryAction->setCheckable(true);
    menu(QStringView{u"electrical"})->addAction(equipmentLibraryAction);
    addDrawingAction(QStringLiteral("electrical.connect"), tr("Electrical Connection (Wire)"),
                     QStringLiteral("Electrical"), QStringLiteral("electrical"));
    commandAction(QStringView{u"electrical.connect"})
        ->setStatusTip(
            tr("Pick the first pin, add bends, pick the other pin or junction and press Enter."));
    commandAction(QStringView{u"electrical.connect"})->setEnabled(false);
    auto* board = registerAction(QStringLiteral("electrical.board"),
                                 tr("Convert Board or Edit Taps…"),
                                 QStringLiteral("Electrical"));
    board->setEnabled(false);
    board->setStatusTip(
        tr("Select a horizontal board stroke. Confirm a lead, add taps or move one unused tap."));
    menu(QStringView{u"electrical"})->addAction(board);
    connect(board, &QAction::triggered, this, &StudioMainWindow::editBoardSection);
    auto* bayCable = registerAction(QStringLiteral("electrical.bayCable"),
                                     tr("Add Cable to Open Breaker…"),
                                     QStringLiteral("Electrical"));
    bayCable->setEnabled(false);
    bayCable->setStatusTip(tr("Select an open board breaker with an unused outgoing terminal."));
    menu(QStringView{u"electrical"})->addAction(bayCable);
    connect(bayCable, &QAction::triggered, this, [this]() { extendBay(false); });
    auto* bayLoad = registerAction(QStringLiteral("electrical.bayLoad"),
                                   tr("Add Load to Bay Cable…"),
                                   QStringLiteral("Electrical"));
    bayLoad->setEnabled(false);
    bayLoad->setStatusTip(tr("Select the free-ended cable of an open board breaker."));
    menu(QStringView{u"electrical"})->addAction(bayLoad);
    connect(bayLoad, &QAction::triggered, this, [this]() { extendBay(true); });
    for (const auto& entry : {qMakePair(QStringLiteral("network.cable"), tr("Power Cable")),
                              qMakePair(QStringLiteral("network.overhead_line"),
                                  tr("Overhead Line"))}) {
        QAction* action = registerAction(QStringLiteral("equipment.") + entry.first,
                                         entry.second, QStringLiteral("Electrical"));
        menu(QStringView{u"electrical"})->addAction(action);
        connect(action, &QAction::triggered, this, [this, key = entry.first]() {
            if (auto* library =
                panel(QStringView{u"panel.equipment-library"}); library != nullptr) {
                library->show();
                library->raise();
            }
            catalogLibrary_->setSearchQuery({});
            catalogLibrary_->setScopeFilter({});
            catalogLibrary_->setCategoryFilter({});
            static_cast<void>(catalogLibrary_->selectEntry(
                QStringLiteral("aimora://catalog/system/") + key + QStringLiteral("@1.0.0")));
        });
    }
    auto* draft = registerAction(QStringLiteral("calculator.draft"),
                                 tr("Standalone Cable Calculator…"),
                                 QStringLiteral("Studies"));
    draft->setEnabled(false);
    menu(QStringView{u"studies"})->addAction(draft);
    auto* demand = registerAction(QStringLiteral("calculator.load-draft"),
                                  tr("Standalone Load Calculator…"),
                                  QStringLiteral("Studies"));
    demand->setEnabled(false);
    menu(QStringView{u"studies"})->addAction(demand);
    QAction* calculator = registerAction(
        QStringLiteral("calculator.cable"), tr("Series Calculator…"), QStringLiteral("Studies"));
    calculator->setEnabled(false);
    menu(QStringView{u"studies"})->addAction(calculator);
    connect(calculator, &QAction::triggered, this, &StudioMainWindow::showSeriesCalculator);
    QAction* transient = registerAction(QStringLiteral("study.run-transient"),
                                        tr("Run Transient Study"),
                                        QStringLiteral("Studies"));
    transient->setEnabled(false);
    menu(QStringView{u"studies"})->addAction(transient);
    connect(transient, &QAction::triggered, this, &StudioMainWindow::runTransientStudy);
    auto* switching = registerAction(QStringLiteral("study.switch-link"),
                                     tr("Cable Switching State…"),
                                     QStringLiteral("Studies"));
    switching->setEnabled(false);
    menu(QStringView{u"studies"})->insertAction(transient, switching);
    connect(switching, &QAction::triggered, this, &StudioMainWindow::switchFeederLink);
    QAction* setup = registerAction(QStringLiteral("study.transient-setup"),
                                    tr("Series RLC Transient Setup"), QStringLiteral("Studies"));
    setup->setEnabled(false);
    menu(QStringView{u"studies"})->insertAction(transient, setup);
    connect(setup, &QAction::triggered, this, &StudioMainWindow::showTransientSetup);
    QAction* results = registerAction(QStringLiteral("results.last-transient"),
                                      tr("Last Transient Result"), QStringLiteral("Results"));
    results->setEnabled(false);
    menu(QStringView{u"results"})->addAction(results);
    connect(results, &QAction::triggered, this,
            [this]() { showTransientStudy(lastTransientResult_); });
    auto* preview = registerAction(
        QStringLiteral("output.preview"), tr("Print Preview..."), QStringLiteral("Output"));
    menu(QStringView{u"output"})->addAction(preview);
    auto* sheets = registerAction(QStringLiteral("output.sheets"),
                                  tr("Export Sheet Set as PDF..."),
                                  QStringLiteral("Output"));
    sheets->setEnabled(false);
    menu(QStringView{u"output"})->addAction(sheets);
    enum class Output { Preview, Sheets, Dxf };
    const auto plot = [this, sheets](Output target) {
        const auto revision = semanticRevision_;
        const auto project = semanticProjectId_;
        const auto view = semanticDrawingViewId_;
        const auto current = [this, revision, project, view]() {
            return projectClient_ && projectClient_->isReady() && pendingProjectOpen_.isEmpty() &&
                   pendingSemanticRequests_.isEmpty() && !revision.isEmpty() && !view.isEmpty() &&
                   semanticRevision_ == revision && semanticDrawingViewId_ == view &&
                   semanticProjectId_ == project;
        };
        if (!current()) {
            QMessageBox::warning(
                this,
                tr("Drawing Output"),
                tr("Wait for the project service to finish the current operation."));
            return;
        }
        if (target == Output::Dxf) {
            exportDxf(this, *projectClient_, project, revision, view, current);
            return;
        }
        const bool single = target == Output::Preview;
        if (single && !activeDrawingScenePayload_.contains(QStringLiteral("paper"))) {
            plotModel(this, *projectClient_, project, revision, view, current);
            return;
        }
        plotSheets(this,
                   *projectClient_,
                   project,
                   revision,
                   sheets->data().toJsonArray(),
                   single ? view : QString{},
                   current);
    };
    connect(preview, &QAction::triggered, this, [plot]() { plot(Output::Preview); });
    connect(sheets, &QAction::triggered, this, [plot]() { plot(Output::Sheets); });
    connect(exchange, &QAction::triggered, this, [plot]() { plot(Output::Dxf); });
    QAction* aliasesAction = registerAction(
        QStringLiteral("tools.command-aliases"), tr("Command Aliases..."), QStringLiteral("Tools"));
    connect(aliasesAction, &QAction::triggered, this, &StudioMainWindow::showCommandAliases);
    menu(QStringView{u"tools"})->addAction(aliasesAction);

    QAction* aboutAction = registerAction(QStringLiteral("help.about"),
                                          tr("About AIMORAStudio"),
                                          QStringLiteral("Help"),
                                          QKeySequence::HelpContents);
    connect(aboutAction, &QAction::triggered, this, &StudioMainWindow::showAboutDialog);
    menu(QStringView{u"help"})->addAction(aboutAction);
}

} // namespace aimora::studio::shell
