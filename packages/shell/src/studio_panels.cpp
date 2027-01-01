// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/shell/command_completion.hpp"
#include "aimora/studio/shell/command_input_focus.hpp"
#include "aimora/studio/shell/equipment_browser.hpp"
#include "aimora/studio/shell/studio_shell.hpp"

#include <QAction>
#include <QDynamicPropertyChangeEvent>
#include <QEvent>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPair>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>

namespace aimora::studio::shell {
namespace {

class BlockContentsTree final : public QTreeWidget {
  public:
    explicit BlockContentsTree(QWidget* parent = nullptr) : QTreeWidget{parent} {
        setObjectName(QStringLiteral("aimora.block-contents"));
        setAccessibleName(tr("Block contents"));
        setColumnCount(5);
        setHeaderLabels({tr("Block / Member"),
                         tr("Kind"),
                         tr("Layer ID"),
                         tr("Member count"),
                         tr("Canonical ID")});
        setAlternatingRowColors(true);
    }

    void setBlocks(const QVariantList& blocks) {
        clear();
        for (const QVariant& value : blocks) {
            const QVariantMap block = value.toMap();
            const QVariantList members = block.value(QStringLiteral("member_details")).toList();
            auto* blockItem = new QTreeWidgetItem(this);
            blockItem->setText(0, block.value(QStringLiteral("name")).toString());
            blockItem->setText(3, block.value(QStringLiteral("member_count")).toString());
            blockItem->setText(4, block.value(QStringLiteral("id")).toString());
            blockItem->setExpanded(true);
            for (const QVariant& member : members) {
                const QVariantMap detail = member.toMap();
                auto* memberItem = new QTreeWidgetItem(blockItem);
                const QString text = detail.value(QStringLiteral("text")).toString();
                memberItem->setText(0, text.isEmpty() ? tr("Member") : text);
                memberItem->setText(1, detail.value(QStringLiteral("kind")).toString());
                memberItem->setText(2, detail.value(QStringLiteral("layer_id")).toString());
                memberItem->setText(4, detail.value(QStringLiteral("id")).toString());
            }
        }
        if (blocks.isEmpty()) {
            auto* emptyItem = new QTreeWidgetItem(this);
            emptyItem->setText(0, tr("No blocks in this drawing"));
        }
        resizeColumnToContents(0);
        resizeColumnToContents(1);
        resizeColumnToContents(2);
    }
};

class BlockContentsPropertyFilter final : public QObject {
  public:
    BlockContentsPropertyFilter(BlockContentsTree* tree, QObject* parent)
        : QObject{parent}, tree_{tree} {}

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::DynamicPropertyChange) {
            const auto* propertyEvent = static_cast<QDynamicPropertyChangeEvent*>(event);
            if (propertyEvent->propertyName() == QByteArrayLiteral("aimoraDrawingBlocks")) {
                tree_->setBlocks(watched->property("aimoraDrawingBlocks").toList());
            }
        }
        return QObject::eventFilter(watched, event);
    }

  private:
    BlockContentsTree* tree_;
};

} // namespace


void StudioMainWindow::createPanels() {
    QMenu* viewMenu = menu(QStringView{u"view"});
    QAction* panelInsertionAnchor = viewMenu->actions().front();

    projectBrowser_ = new QTreeWidget;
    populateEquipmentBrowser(*projectBrowser_, {});
    projectBrowser_->setAccessibleName(tr("Canonical project equipment"));
    auto* browser = new QWidget;
    auto* tools = new QGridLayout{browser};
    tools->setContentsMargins(6, 6, 6, 6);
    tools->addWidget(projectBrowser_, 1, 0, 1, 3);
    tools->setRowStretch(1, 1);
    StudioDockWidget* projectPanel = addPanel(QStringLiteral("panel.project-browser"),
                                              tr("Project Browser"),
                                              Qt::LeftDockWidgetArea,
                                              browser);
    connect(projectBrowser_, &QTreeWidget::currentItemChanged, this,
        [this](QTreeWidgetItem* item, QTreeWidgetItem*) {
            if (item == nullptr) {
                return;
            }
            const QString owner = item->data(0, Qt::UserRole).toString();
            if (!owner.isEmpty()) {
                static_cast<void>(drawingWorkspace_->replaceSelectionForSemanticIds({owner}));
            }
        });
    QAction* projectAction = registerAction(
        QStringLiteral("view.project-browser"),
        tr("Project Browser"),
        QStringLiteral("View"),
        QKeySequence{QStringLiteral("Ctrl+Shift+E")}
    );
    projectAction->setCheckable(true);
    viewMenu->insertAction(panelInsertionAnchor, projectAction);

    catalogLibrary_ = new catalog::CatalogLibraryWidget;
    StudioDockWidget* catalogPanel = addPanel(
        QStringLiteral("panel.equipment-library"),
        tr("Equipment Library"),
        Qt::LeftDockWidgetArea,
        catalogLibrary_
    );
    QAction* catalogAction =
        commandAction(QStringView{u"electrical.equipment-library"});
    viewMenu->insertAction(panelInsertionAnchor, catalogAction);

    schemaInspector_ = new inspector::SchemaInspectorWidget;
    StudioDockWidget* inspectorPanel = addPanel(
        QStringLiteral("panel.inspector"),
        tr("Inspector"),
        Qt::RightDockWidgetArea,
        schemaInspector_
    );
    QAction* inspectorAction = registerAction(
        QStringLiteral("view.inspector"),
        tr("Inspector"),
        QStringLiteral("View"),
        QKeySequence{QStringLiteral("F4")}
    );
    inspectorAction->setCheckable(true);
    viewMenu->insertAction(panelInsertionAnchor, inspectorAction);

    const auto button =
        [tools,
         browser](QAction* action, const QString& caption, int row, int column, int span = 1) {
            auto* control = new QToolButton{browser};
            action->setIconText(caption);
            control->setDefaultAction(action);
            control->setToolButtonStyle(Qt::ToolButtonTextOnly);
            control->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            tools->addWidget(control, row, column, 1, span);
        };
    button(catalogAction, tr("Equipment Library"), 0, 0, 2);
    button(inspectorAction, tr("Inspector"), 0, 2);
    button(this->commandAction(u"electrical.connect"), tr("Wire"), 2, 0);
    button(this->commandAction(u"draw.line"), tr("Guide"), 2, 1);
    button(this->commandAction(u"output.preview"), tr("Plot"), 2, 2);
    auto* study = new QLabel{browser};
    QFont heading = study->font();
    heading.setBold(true);
    study->setFont(heading);
    tools->addWidget(study, 3, 0, 1, 3);
    auto* state = new QLabel{browser};
    state->setTextFormat(Qt::PlainText);
    state->setWordWrap(true);
    state->setAccessibleName(tr("Transient study readiness"));
    tools->addWidget(state, 4, 0, 1, 3);
    auto* run = this->commandAction(u"study.run-transient");
    auto* results = this->commandAction(u"results.last-transient");
    button(this->commandAction(u"study.transient-setup"), tr("Setup"), 5, 0);
    button(run, tr("Run"), 5, 1);
    button(results, tr("Results"), 5, 2);
    const auto refresh = [state, run, study, this]() {
        state->setAccessibleName(tr("Study readiness"));
        study->setText(hasConductorStudy() ? tr("Unbalanced power flow") :
            !feederScenarios().isEmpty()
                           ? tr("Balanced power flow")
                           : transientSetup_.value(QStringLiteral("can_run_transient")).toBool()
                           ? tr("Series RLC transient")
                           : tr("Study"));
        state->setText(run->toolTip());
        state->setAccessibleDescription(run->toolTip());
    };
    connect(run, &QAction::changed, state, refresh);
    refresh();

    auto* blockContents = new BlockContentsTree;
    blockContents->setAccessibleName(tr("Shared Block Contents"));
    blockContents->setAccessibleDescription(
        tr("Choose reusable block members, then use the context menu to edit every instance."));
    blockContents->setBlocks(property("aimoraDrawingBlocks").toList());
    blockContents->setSelectionMode(QAbstractItemView::ExtendedSelection);
    blockContents->setContextMenuPolicy(Qt::ActionsContextMenu);
    auto* editMemberText = new QAction{tr("Edit Shared Member Text..."), blockContents};
    editMemberText->setObjectName(QStringLiteral("block-contents.edit-text"));
    auto* editMemberAppearance =
        new QAction{tr("Edit Shared Member Appearance..."), blockContents};
    editMemberAppearance->setObjectName(QStringLiteral("block-contents.edit-appearance"));
    auto* editMemberLayer = new QAction{tr("Assign Shared Member Layer..."), blockContents};
    editMemberLayer->setObjectName(QStringLiteral("block-contents.assign-layer"));
    auto* moveMember = new QAction{tr("Move Shared Members"), blockContents};
    moveMember->setObjectName(QStringLiteral("block-contents.move"));
    auto* rotateMember = new QAction{tr("Rotate Shared Geometry"), blockContents};
    rotateMember->setObjectName(QStringLiteral("block-contents.rotate"));
    auto* scaleMember = new QAction{tr("Scale Shared Members"), blockContents};
    scaleMember->setObjectName(QStringLiteral("block-contents.scale"));
    auto* turnMember = new QAction{tr("Quarter-Turn Shared Members"), blockContents};
    turnMember->setObjectName(QStringLiteral("block-contents.quarter-turn"));
    auto* mirrorMemberHorizontal =
        new QAction{tr("Mirror Shared Members Horizontally"), blockContents};
    mirrorMemberHorizontal->setObjectName(QStringLiteral("block-contents.mirror-horizontal"));
    auto* mirrorMemberVertical =
        new QAction{tr("Mirror Shared Members Vertically"), blockContents};
    mirrorMemberVertical->setObjectName(QStringLiteral("block-contents.mirror-vertical"));
    auto* editMemberLink = new QAction{tr("Edit Shared Member Link..."), blockContents};
    editMemberLink->setObjectName(QStringLiteral("block-contents.edit-link"));
    auto* removeMemberLink = new QAction{tr("Remove Shared Member Link"), blockContents};
    removeMemberLink->setObjectName(QStringLiteral("block-contents.remove-link"));
    blockContents->addAction(editMemberText);
    blockContents->addAction(editMemberAppearance);
    blockContents->addAction(editMemberLayer);
    blockContents->addAction(moveMember);
    blockContents->addAction(rotateMember);
    blockContents->addAction(scaleMember);
    blockContents->addAction(turnMember);
    blockContents->addAction(mirrorMemberHorizontal);
    blockContents->addAction(mirrorMemberVertical);
    blockContents->addAction(editMemberLink);
    blockContents->addAction(removeMemberLink);
    const auto updateMemberActions =
        [blockContents, editMemberText, editMemberAppearance, editMemberLayer, moveMember,
         rotateMember, scaleMember, turnMember, mirrorMemberHorizontal, mirrorMemberVertical,
         editMemberLink, removeMemberLink] {
        const auto selected = blockContents->selectedItems();
        bool membersOnly = !selected.isEmpty();
        bool textOnly = membersOnly;
        for (const auto* item : selected) {
            membersOnly = membersOnly && item->parent() != nullptr && !item->text(4).isEmpty();
            textOnly = textOnly && item->text(1) == QStringLiteral("text");
        }
        editMemberText->setEnabled(membersOnly && textOnly);
        editMemberAppearance->setEnabled(membersOnly);
        editMemberLayer->setEnabled(membersOnly);
        moveMember->setEnabled(membersOnly);
        rotateMember->setEnabled(membersOnly);
        scaleMember->setEnabled(membersOnly);
        turnMember->setEnabled(membersOnly);
        mirrorMemberHorizontal->setEnabled(membersOnly);
        mirrorMemberVertical->setEnabled(membersOnly);
        editMemberLink->setEnabled(membersOnly && selected.size() == 1);
        removeMemberLink->setEnabled(membersOnly && selected.size() == 1);
    };
    connect(blockContents, &QTreeWidget::itemSelectionChanged, this, updateMemberActions);
    updateMemberActions();
    const auto editMembers = [this, blockContents](const QString& command) {
        QStringList memberIds;
        for (const auto* item : blockContents->selectedItems()) {
            if (item->parent() == nullptr || item->text(4).isEmpty()) {
                return;
            }
            memberIds.append(item->text(4));
        }
        memberIds.removeDuplicates();
        if (command == QStringLiteral("modify.link") ||
            command == QStringLiteral("modify.unlink")) {
            commands::CanonicalEditRequest request;
            request.commandId = command;
            request.semanticIds = memberIds;
            if (!dispatchSemanticEdit(request)) {
                statusBar()->showMessage(tr("Connect the drawing service to edit member links."));
            }
            return;
        }
        if (command == QStringLiteral("modify.move") ||
            command == QStringLiteral("modify.rotate") ||
            command == QStringLiteral("modify.scale") ||
            command == QStringLiteral("modify.rotate_quarter") ||
            command == QStringLiteral("modify.mirror_horizontal") ||
            command == QStringLiteral("modify.mirror_vertical")) {
            if (!drawingWorkspace_->beginSemanticCommand(QStringView{command}, memberIds)) {
                statusBar()->showMessage(
                    tr("Finish or cancel the active command before transforming block contents."));
            } else {
                QString prompt = tr("Enter pivot or mirror-line point, then press Enter.");
                if (command == QStringLiteral("modify.move")) {
                    prompt = tr("Enter base point, then destination point.");
                } else if (command == QStringLiteral("modify.rotate")) {
                    prompt = tr("Enter pivot point, then rotation angle.");
                } else if (command == QStringLiteral("modify.scale")) {
                    prompt = tr("Enter pivot point, then scale factor.");
                }
                statusBar()->showMessage(prompt);
                if (commandLine_ != nullptr) {
                    commandLine_->setPlaceholderText(prompt);
                    commandLine_->setAccessibleDescription(prompt);
                    commandLine_->setFocus(Qt::ShortcutFocusReason);
                }
            }
            return;
        }
        if (!drawingWorkspace_->replaceSelectionForSemanticIds(memberIds, true)) {
            commands::CanonicalEditRequest request;
            request.commandId = command;
            request.semanticIds = memberIds;
            if (!dispatchSemanticEdit(request)) {
                statusBar()->showMessage(
                    tr("Connect the drawing service before editing block contents."));
            }
            return;
        }
        if (!drawingWorkspace_->executeCommandText(QStringView{command}) ||
            !drawingWorkspace_->executeCommandText(QStringView{})) {
            statusBar()->showMessage(
                tr("Finish or cancel the active command and connect the drawing service "
                   "before editing."));
        }
    };
    connect(editMemberText, &QAction::triggered, this, [editMembers] {
        editMembers(QStringLiteral("modify.text"));
    });
    connect(editMemberAppearance, &QAction::triggered, this, [editMembers] {
        editMembers(QStringLiteral("modify.appearance"));
    });
    connect(editMemberLayer, &QAction::triggered, this, [editMembers] {
        editMembers(QStringLiteral("modify.layer"));
    });
    connect(moveMember, &QAction::triggered, this, [editMembers] {
        editMembers(QStringLiteral("modify.move"));
    });
    connect(rotateMember, &QAction::triggered, this, [editMembers] {
        editMembers(QStringLiteral("modify.rotate"));
    });
    connect(scaleMember, &QAction::triggered, this, [editMembers] {
        editMembers(QStringLiteral("modify.scale"));
    });
    connect(turnMember, &QAction::triggered, this, [editMembers] {
        editMembers(QStringLiteral("modify.rotate_quarter"));
    });
    connect(mirrorMemberHorizontal, &QAction::triggered, this, [editMembers] {
        editMembers(QStringLiteral("modify.mirror_horizontal"));
    });
    connect(mirrorMemberVertical, &QAction::triggered, this, [editMembers] {
        editMembers(QStringLiteral("modify.mirror_vertical"));
    });
    connect(editMemberLink, &QAction::triggered, this, [editMembers] {
        editMembers(QStringLiteral("modify.link"));
    });
    connect(removeMemberLink, &QAction::triggered, this, [editMembers] {
        editMembers(QStringLiteral("modify.unlink"));
    });
    installEventFilter(new BlockContentsPropertyFilter{blockContents, this});
    StudioDockWidget* blockContentsPanel = addPanel(
        QStringLiteral("panel.block-contents"),
        tr("Block Contents"),
        Qt::RightDockWidgetArea,
        blockContents
    );
    QAction* blockContentsAction = registerAction(
        QStringLiteral("view.block-contents"),
        tr("Block Contents"),
        QStringLiteral("View"),
        QKeySequence{}
    );
    blockContentsAction->setCheckable(true);
    viewMenu->insertAction(panelInsertionAnchor, blockContentsAction);

    StudioDockWidget* commandPanel = addPanel(
        QStringLiteral("panel.command-line"),
        tr("Command Line"),
        Qt::BottomDockWidgetArea,
        createCommandPanel()
    );
    QAction* commandAction = registerAction(
        QStringLiteral("view.command-line"),
        tr("Command Line"),
        QStringLiteral("View"),
        QKeySequence{QStringLiteral("Ctrl+9")}
    );
    commandAction->setCheckable(true);
    if (commandLine_ != nullptr) {
        new CommandInputFocus{*commandLine_};
        new CommandCompletion{
            *commandLine_,
            [this]() {
                const auto aliases = drawingWorkspace_->commandAliases();
                QStringList words = aliases.keys();
                words.append(aliases.values());
                return words;
            },
            [this](const QString& prefix) {
                const auto aliases = drawingWorkspace_->commandAliases();
                const QString expansion = aliases.value(prefix.toLower());
                const QString readable = expansion.mid(expansion.lastIndexOf(QLatin1Char('.')) + 1);
                return aliases.value(readable) == expansion ? readable : expansion;
            }};
    }
    viewMenu->insertAction(panelInsertionAnchor, commandAction);
    connect(commandPanel, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible && commandLine_ != nullptr) {
            commandLine_->setFocus();
        }
    });
    viewMenu->insertSeparator(panelInsertionAnchor);

    const QList<QPair<QAction*, StudioDockWidget*>> panelBindings{
        {projectAction, projectPanel},
        {catalogAction, catalogPanel},
        {inspectorAction, inspectorPanel},
        {blockContentsAction, blockContentsPanel},
        {commandAction, commandPanel},
    };
    for(const auto& [toggleAction, dock] : panelBindings) {
        connect(toggleAction, &QAction::toggled, this, [dock, toggleAction](bool visible) {
            if(!visible && dock->isPinned()) {
                const QSignalBlocker blocker{toggleAction};
                toggleAction->setChecked(true);
                dock->show();
                dock->raise();
                return;
            }

            dock->setVisible(visible);
            if(visible) {
                dock->raise();
            }
        });
        connect(dock, &QDockWidget::visibilityChanged, this, [toggleAction](bool visible) {
            if(toggleAction->isChecked() != visible) {
                const QSignalBlocker blocker{toggleAction};
                toggleAction->setChecked(visible);
            }
        });
    }
}

} // namespace aimora::studio::shell
