// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/inspector/schema_inspector_widget.hpp"

#include "aimora/studio/protocol/generated/service_protocol.hpp"
#include "aimora/studio/protocol/service_client.hpp"

#include <QAbstractTableModel>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QFont>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QStyle>
#include <QTableView>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>
#include <cstdint>
#include <utility>

namespace aimora::studio::inspector {
namespace {

class InspectionTable final : public QTableView {
  public:
    using QTableView::QTableView;

  protected:
    bool event(QEvent* event) override {
        if ((event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) &&
            currentIndex().flags().testFlag(Qt::ItemIsEditable)) {
            const auto* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_F2 && key->modifiers() == Qt::NoModifier) {
                // Claim the window history shortcut only within an editable table cell.
                event->accept();
                if (event->type() == QEvent::KeyPress && !key->isAutoRepeat() &&
                    state() != EditingState)
                    edit(currentIndex());
                return true;
            }
        }
        return QTableView::event(event);
    }
};

class JsonTableModel final : public QAbstractTableModel {
  public:
    explicit JsonTableModel(QJsonArray rows, QObject* parent = nullptr)
        : QAbstractTableModel{parent}, rows_(std::move(rows)) {
        QSet<QString> names;
        for (const QJsonValue row : rows_) {
            const QJsonObject object = row.toObject();
            for (auto iterator = object.constBegin(); iterator != object.constEnd(); ++iterator) {
                names.insert(iterator.key());
            }
        }
        names.remove(QStringLiteral("row_id"));
        columns_ = names.values();
        std::sort(columns_.begin(), columns_.end());
        columns_.prepend(QStringLiteral("row_id"));
    }

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : static_cast<int>(rows_.size());
    }

    [[nodiscard]] int columnCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : static_cast<int>(columns_.size());
    }

    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid() || index.row() >= rows_.size() || index.column() >= columns_.size()) {
            return {};
        }
        const QJsonValue value =
            rows_.at(index.row()).toObject().value(columns_.at(index.column()));
        if (role == Qt::DisplayRole || role == Qt::EditRole) {
            return inspectionJsonText(value);
        }
        if (role == Qt::ToolTipRole && index.column() == 0) {
            return tr("Stable Julia-owned row identity");
        }
        return {};
    }

    [[nodiscard]] QVariant
    headerData(int section, Qt::Orientation orientation, int role) const override {
        if (role != Qt::DisplayRole) {
            return {};
        }
        if (orientation == Qt::Vertical) {
            return section + 1;
        }
        return section >= 0 && section < columns_.size() ? columns_.at(section) : QVariant{};
    }

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override {
        Qt::ItemFlags result = QAbstractTableModel::flags(index);
        if (index.isValid() && index.column() != 0 && editable_) {
            result |= Qt::ItemIsEditable;
        }
        return result;
    }

    bool setData(const QModelIndex& index, const QVariant& value, int role) override {
        if (role != Qt::EditRole || !index.isValid() || index.column() == 0 || !editable_) {
            return false;
        }
        QJsonObject row = rows_.at(index.row()).toObject();
        const QString column = columns_.at(index.column());
        const auto parsed = inspectionJsonValue(value.toString(), row.value(column));
        if (!parsed.has_value()) {
            return false;
        }
        row.insert(column, *parsed);
        rows_.replace(index.row(), row);
        emit dataChanged(index, index, {Qt::DisplayRole, Qt::EditRole});
        return true;
    }

    void setEditable(bool editable) {
        editable_ = editable;
    }

    void appendRow() {
        if (!editable_) {
            return;
        }
        QJsonObject row;
        row.insert(
            QStringLiteral("row_id"),
            QStringLiteral("draft-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
        for (const QString& column : columns_) {
            if (column != QStringLiteral("row_id")) {
                row.insert(column, QString{});
            }
        }
        const int position = static_cast<int>(rows_.size());
        beginInsertRows({}, position, position);
        rows_.push_back(row);
        endInsertRows();
    }

    void removeRowAt(int row) {
        if (!editable_ || row < 0 || row >= rows_.size()) {
            return;
        }
        beginRemoveRows({}, row, row);
        rows_.removeAt(row);
        endRemoveRows();
    }

    [[nodiscard]] QJsonArray rows() const {
        return rows_;
    }

  private:
    QJsonArray rows_;
    QStringList columns_;
    bool editable_{true};
};

enum class RequestOperation : std::uint8_t {
    Describe,
    Commit,
    Undo,
    Redo,
};

struct EditorBinding final {
    InspectionField field;
    QWidget* editor{nullptr};
    QComboBox* unit{nullptr};
    JsonTableModel* table{nullptr};
};

[[nodiscard]] QStringList jsonStringArray(const QJsonValue& value) {
    QStringList result;
    for (const QJsonValue item : value.toArray()) {
        if (item.isString()) {
            result.push_back(item.toString());
        }
    }
    return result;
}

void clearLayout(QLayout* layout) {
    while (QLayoutItem* item = layout->takeAt(0)) {
        if (item->layout() != nullptr) {
            clearLayout(item->layout());
            delete item->layout();
        }
        delete item->widget();
        delete item;
    }
}

[[nodiscard]] QString issueText(const InspectionValue& value) {
    QStringList lines;
    if (!value.provenance.trimmed().isEmpty()) {
        lines.push_back(QObject::tr("Source: %1").arg(value.provenance));
    }
    for (const QJsonValue issueValue : value.issues) {
        const QJsonObject issue = issueValue.toObject();
        const QString message = issue.value(QStringLiteral("message")).toString();
        if (!message.isEmpty()) {
            lines.push_back(message);
        }
    }
    return lines.join(QLatin1Char('\n'));
}

} // namespace

struct SchemaInspectorWidget::State final {
    protocol::ServiceClient* client{nullptr};
    QMetaObject::Connection responseConnection;
    QMetaObject::Connection detailsConnection;
    QMetaObject::Connection destroyedConnection;
    QHash<QString, RequestOperation> pending;
    QHash<QString, QJsonObject> failureDetails;
    std::optional<InspectionIdentity> requestedIdentity;
    std::optional<InspectionDocument> document;
    InspectionDraft draft;
    QHash<QString, EditorBinding> editors;
    QGroupBox* placement{nullptr};
    QJsonArray models;
    std::function<QIcon(const QJsonObject&)> iconProvider;
    QLabel* modelPreview{nullptr};
    QLabel* previewIcon{nullptr};
    QString previewId;
    QString transformBlocker;
    QSet<QString> changedEditors;
    QLabel* identityLabel{nullptr};
    QLabel* statusLabel{nullptr};
    QComboBox* jumpToField{nullptr};
    QWidget* sectionContainer{nullptr};
    QVBoxLayout* sectionLayout{nullptr};
    QPushButton* applyButton{nullptr};
    QPushButton* revertButton{nullptr};
    QPushButton* reloadButton{nullptr};
    QPushButton* undoButton{nullptr};
    QPushButton* redoButton{nullptr};
    bool stale{false};
};

SchemaInspectorWidget::SchemaInspectorWidget(QWidget* parent)
    : QWidget{parent}, state_{std::make_unique<State>()} {
    setObjectName(QStringLiteral("aimora.schema-inspector"));
    setAccessibleName(tr("Equipment inspector"));
    setProperty("aimoraPanel", true);

    auto* rootLayout = new QVBoxLayout{this};
    rootLayout->setContentsMargins(12, 12, 12, 12);
    rootLayout->setSpacing(8);

    state_->identityLabel = new QLabel{tr("No Selection"), this};
    state_->identityLabel->setTextFormat(Qt::PlainText);
    state_->identityLabel->setWordWrap(true);
    state_->identityLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    QFont identityFont = state_->identityLabel->font();
    identityFont.setBold(true);
    state_->identityLabel->setFont(identityFont);
    state_->identityLabel->setObjectName(QStringLiteral("aimora.inspector.identity"));
    rootLayout->addWidget(state_->identityLabel);

    state_->statusLabel =
        new QLabel{tr("Select a semantic symbol to request its Julia-owned schema."), this};
    state_->statusLabel->setWordWrap(true);
    state_->statusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    state_->statusLabel->setTextInteractionFlags(Qt::TextSelectableByKeyboard);
    state_->statusLabel->setObjectName(QStringLiteral("aimora.inspector.status"));
    rootLayout->addWidget(state_->statusLabel);
    rootLayout->addWidget(createContactBar(this, false));

    auto* scrollArea = new QScrollArea{this};
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    state_->sectionContainer = new QWidget{scrollArea};
    state_->sectionLayout = new QVBoxLayout{state_->sectionContainer};
    state_->sectionLayout->setContentsMargins(0, 0, 0, 0);
    state_->sectionLayout->addStretch(1);
    scrollArea->setWidget(state_->sectionContainer);
    auto* jump = new QComboBox(this);
    state_->jumpToField = jump;
    jump->setObjectName(QStringLiteral("aimora.inspector.jump"));
    jump->setAccessibleName(tr("Find a model input"));
    jump->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    jump->setMinimumContentsLength(12);
    jump->setEditable(true);
    jump->setInsertPolicy(QComboBox::NoInsert);
    jump->lineEdit()->setPlaceholderText(tr("Find input by name or unit…"));
    jump->completer()->setFilterMode(Qt::MatchContains);
    jump->completer()->setCaseSensitivity(Qt::CaseInsensitive);
    jump->hide();
    connect(jump, &QComboBox::activated, this, [this, jump, scrollArea](int index) {
        auto* editor = state_->editors.value(jump->itemData(index).toString()).editor;
        jump->setCurrentIndex(-1);
        if (editor && editor->isVisible()) {
            scrollArea->ensureWidgetVisible(editor);
            editor->setFocus(Qt::ShortcutFocusReason);
        }
    });
    rootLayout->addWidget(jump);
    rootLayout->addWidget(scrollArea, 1);

    auto* actions = new QGridLayout;
    state_->applyButton = new QPushButton{tr("Apply"), this};
    state_->revertButton = new QPushButton{tr("Revert"), this};
    state_->reloadButton = new QPushButton{tr("Reload"), this};
    state_->undoButton = new QPushButton{tr("Undo"), this};
    state_->redoButton = new QPushButton{tr("Redo"), this};
    state_->applyButton->setObjectName(QStringLiteral("aimora.inspector.apply"));
    state_->revertButton->setObjectName(QStringLiteral("aimora.inspector.revert"));
    state_->reloadButton->setObjectName(QStringLiteral("aimora.inspector.reload"));
    state_->undoButton->setObjectName(QStringLiteral("aimora.inspector.undo"));
    state_->redoButton->setObjectName(QStringLiteral("aimora.inspector.redo"));
    actions->addWidget(state_->undoButton, 0, 0);
    actions->addWidget(state_->redoButton, 0, 1);
    actions->addWidget(state_->reloadButton, 0, 2);
    actions->addWidget(state_->revertButton, 1, 0);
    actions->addWidget(state_->applyButton, 1, 1, 1, 2);
    rootLayout->addLayout(actions);

    connect(state_->applyButton, &QPushButton::clicked, this, &SchemaInspectorWidget::submitCommit);
    connect(state_->revertButton, &QPushButton::clicked, this, [this]() {
        if (state_->document.has_value()) {
            state_->draft.reset(*state_->document);
            state_->stale = false;
            renderDocument();
            setStatus(tr("Local changes were reverted."));
        }
    });
    connect(state_->reloadButton,
            &QPushButton::clicked,
            this,
            &SchemaInspectorWidget::reloadAuthoritative);
    connect(state_->undoButton, &QPushButton::clicked, this, [this]() { submitHistory(true); });
    connect(state_->redoButton, &QPushButton::clicked, this, [this]() { submitHistory(false); });
    updateActions();
}

SchemaInspectorWidget::~SchemaInspectorWidget() {
    // QWidget releases focus after the derived state is gone. A line edit or
    // table delegate can still emit a final edit while losing focus.
    for (auto* child : findChildren<QObject*>())
        QObject::disconnect(child, nullptr, this, nullptr);
}

void SchemaInspectorWidget::bindServiceClient(protocol::ServiceClient* client) {
    if (state_->client == client) {
        return;
    }
    QObject::disconnect(state_->responseConnection);
    QObject::disconnect(state_->detailsConnection);
    QObject::disconnect(state_->destroyedConnection);
    state_->client = client;
    state_->pending.clear();
    state_->failureDetails.clear();
    if (client == nullptr) {
        setStatus(tr("The Julia inspection service is disconnected."), true);
        updateActions();
        return;
    }
    state_->detailsConnection =
        connect(client,
                &protocol::ServiceClient::responseFailureDetailsReceived,
                this,
                [this](const QString& requestId, const QJsonObject& details) {
                    if (state_->pending.contains(requestId)) {
                        state_->failureDetails.insert(requestId, details);
                    }
                });
    state_->destroyedConnection = connect(client, &QObject::destroyed, this, [this]() {
        state_->client = nullptr;
        state_->pending.clear();
        setStatus(tr("The Julia inspection service was closed."), true);
        updateActions();
    });
    state_->responseConnection =
        connect(client,
                &protocol::ServiceClient::responseReceived,
                this,
                [this](const QString& requestId,
                       bool ok,
                       const QJsonObject& result,
                       const QString& errorCode,
                       const QString& errorMessage) {
                    handleResponse(requestId, ok, result, errorCode, errorMessage);
                });
    setStatus(client->isReady() ? tr("Julia inspection service is ready.")
                                : tr("Waiting for the Julia inspection service."));
    updateActions();
}

void SchemaInspectorWidget::inspect(const InspectionIdentity& identity, const QString& designator) {
    if (!identity.isValid()) {
        setStatus(tr("The selected semantic identity is incomplete."), true);
        return;
    }
    state_->requestedIdentity = identity;
    state_->document.reset();
    state_->draft.clear();
    state_->stale = false;
    renderDocument();
    state_->identityLabel->setText(
        tr("%1 · Refreshing…").arg(designator.isEmpty() ? identity.assetId : designator));
    state_->identityLabel->setToolTip(identity.assetId);
    reloadAuthoritative();
}

bool SchemaInspectorWidget::setDocument(const QJsonObject& object) {
    QString errorMessage;
    auto parsed = InspectionDocument::fromJson(object, &errorMessage);
    if (!parsed.has_value()) {
        setStatus(errorMessage, true);
        return false;
    }
    const auto models = object.value(QStringLiteral("model_options")).toArray();
    if (models.size() > 256)
        return false;
    state_->models = models;
    state_->document = std::move(*parsed);
    state_->requestedIdentity = state_->document->identity;
    state_->draft.reset(*state_->document);
    state_->stale = false;
    renderDocument();
    setStatus(tr("Authoritative revision %1 loaded.").arg(state_->document->revision));
    return true;
}

void SchemaInspectorWidget::clearInspection() {
    state_->pending.removeIf(
        [](auto request) { return request.value() == RequestOperation::Describe; });
    state_->requestedIdentity.reset();
    state_->document.reset();
    state_->draft.clear();
    state_->stale = false;
    renderDocument();
    setStatus(tr("Select a semantic symbol to request its Julia-owned schema."));
}

const InspectionDocument* SchemaInspectorWidget::document() const noexcept {
    return state_->document.has_value() ? &*state_->document : nullptr;
}

bool SchemaInspectorWidget::hasLocalEdits() const noexcept {
    return state_->draft.isDirty();
}

QJsonObject SchemaInspectorWidget::pendingCommitRequest() const {
    return state_->draft.commitRequest();
}

QString SchemaInspectorWidget::statusMessage() const {
    return state_->statusLabel != nullptr ? state_->statusLabel->text() : QString{};
}

void SchemaInspectorWidget::setModelIconProvider(
    std::function<QIcon(const QJsonObject&)> provider) {
    state_->iconProvider = std::move(provider);
}

void SchemaInspectorWidget::refreshModelIcons() {
    if (!state_->iconProvider)
        return;
    auto* combo =
        qobject_cast<QComboBox*>(state_->editors.value(QStringLiteral("model.id")).editor);
    if (!combo)
        return;
    for (const auto option : std::as_const(state_->models)) {
        const auto model = option.toObject();
        const auto index = combo->findData(model.value(QStringLiteral("id")).toVariant());
        if (index >= 0)
            combo->setItemIcon(index, state_->iconProvider(model));
    }
    previewSelectedModel();
}

void SchemaInspectorWidget::clearPlacementModels() {
    if (!state_->placement)
        return;
    delete std::exchange(state_->placement, nullptr);
    state_->identityLabel->show();
    state_->statusLabel->show();
    state_->applyButton->show();
    state_->revertButton->show();
}

void SchemaInspectorWidget::showPlacementModels(const QJsonArray& models, const QString& query) {
    clearPlacementModels();
    if (models.isEmpty() || models.size() > 256)
        return;
    auto* box = new QGroupBox(tr("New equipment"), this);
    // A longer placement hint must not resize the canvas between preview and selection.
    box->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    state_->placement = box;
    state_->identityLabel->hide();
    state_->statusLabel->hide();
    state_->applyButton->hide();
    state_->revertButton->hide();
    box->setLayout(new QVBoxLayout);
    static_cast<QVBoxLayout*>(layout())->insertWidget(0, box);
    auto* selector = new QComboBox(box);
    selector->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    selector->setMinimumContentsLength(12);
    selector->setObjectName(QStringLiteral("aimora.placement.model"));
    selector->setAccessibleName(tr("Model"));
    auto* label = new QLabel(tr("Model"), box);
    label->setBuddy(selector);
    box->layout()->addWidget(label);
    box->layout()->addWidget(selector);
    auto* placementHelp =
        new QLabel(tr("Click the drawing to place · R rotates · Esc cancels."), box);
    placementHelp->setWordWrap(true);
    box->layout()->addWidget(placementHelp);
    const auto term = query.trimmed().toLower();
    int current = 0;
    int bestMatch = 0;
    for (const auto value : models) {
        const auto model = value.toObject();
        const auto title = model.value(QStringLiteral("label")).toString();
        if (title.isEmpty())
            continue;
        selector->addItem(
            state_->iconProvider ? state_->iconProvider(model) : QIcon{}, title, model);
        if (term.isEmpty())
            continue;
        const bool exact = title.toLower() == term ||
                           model.value(QStringLiteral("aliases")).toArray().contains(term);
        const int rank = exact ? 2 : int(title.toLower().startsWith(term));
        if (rank > bestMatch) {
            bestMatch = rank;
            current = selector->count() - 1;
        }
    }
    if (selector->count() == 0)
        return;
    auto* fields = new QWidget(box);
    box->layout()->addWidget(fields);
    auto* form = new QFormLayout(fields);
    form->setContentsMargins(0, 0, 0, 0);
    form->setRowWrapPolicy(QFormLayout::WrapAllRows);
    auto* terminals = new QLabel(box);
    terminals->setWordWrap(true);
    terminals->setTextFormat(Qt::PlainText);
    box->layout()->addWidget(terminals);
    const auto refresh = [this, selector, fields, form, terminals] {
        while (form->rowCount() > 0)
            form->removeRow(0);
        const auto model = selector->currentData().toJsonObject();
        QStringList roles;
        for (const auto role : model.value(QStringLiteral("terminals")).toArray())
            roles.append(role.toString());
        terminals->setText(roles.join(QStringLiteral(" · ")) + QLatin1Char('\n') +
                           model.value(QStringLiteral("study")).toString());
        const auto updateInputs = [this, model, fields] {
            QJsonObject inputs;
            for (const auto* edit : fields->findChildren<QLineEdit*>())
                inputs.insert(edit->objectName(), edit->text().trimmed());
            for (const auto* choice : fields->findChildren<QComboBox*>())
                inputs.insert(choice->objectName(), choice->currentText());
            emit placementModelChanged(model, inputs);
        };
        for (const auto value : model.value(QStringLiteral("required")).toArray()) {
            const auto field = value.toObject();
            const auto name =
                QStringLiteral("nameplate.") + field.value(QStringLiteral("field")).toString();
            auto title = field.value(QStringLiteral("label")).toString();
            const auto unit = field.value(QStringLiteral("unit")).toString();
            if (!unit.isEmpty())
                title += QStringLiteral(" (%1)").arg(unit);
            auto* caption = new QLabel(title, fields);
            caption->setWordWrap(true);
            caption->setTextFormat(Qt::PlainText);
            const auto choices = field.value(QStringLiteral("choices")).toArray();
            if (!choices.isEmpty()) {
                auto* choice = new QComboBox(fields);
                choice->setObjectName(name);
                choice->addItem(QString{});
                for (const auto item : choices)
                    choice->addItem(item.toString());
                caption->setBuddy(choice);
                form->addRow(caption, choice);
                connect(choice, &QComboBox::currentIndexChanged, fields, updateInputs);
            } else {
                auto* edit = new QLineEdit(fields);
                edit->setObjectName(name);
                edit->setText(field.value(QStringLiteral("default")).toString());
                edit->setPlaceholderText(tr("Required"));
                caption->setBuddy(edit);
                form->addRow(caption, edit);
                connect(edit, &QLineEdit::textChanged, fields, updateInputs);
            }
        }
        updateInputs();
    };
    selector->setCurrentIndex(current);
    connect(selector, &QComboBox::currentIndexChanged, box, refresh);
    refresh();
    box->show();
}

void SchemaInspectorWidget::renderDocument() {
    if (!state_->previewId.isEmpty())
        emit pendingModelChanged({}, {});
    state_->previewId.clear();
    state_->changedEditors.clear();
    state_->jumpToField->clear();
    state_->jumpToField->hide();
    state_->modelPreview = nullptr;
    state_->previewIcon = nullptr;
    state_->editors.clear();
    clearLayout(state_->sectionLayout);
    if (!state_->document.has_value()) {
        state_->identityLabel->setText(tr("No Selection"));
        state_->identityLabel->setToolTip({});
        state_->sectionLayout->addStretch(1);
        updateActions();
        return;
    }
    const InspectionDocument& document = *state_->document;
    const auto name = document.values.value(QStringLiteral("asset.name")).value.toString();
    state_->identityLabel->setToolTip(document.identity.assetId);
    state_->identityLabel->setText(
        document.selectionCount > 1
            ? tr("%1 items - %2").arg(document.selectionCount).arg(document.identity.equipmentClass)
            : tr("%1 · %2").arg(name.isEmpty() ? document.identity.assetId : name,
                                document.identity.equipmentClass));

    QList<const InspectionSection*> sections;
    for (const InspectionSection& section : document.sections) {
        if (section.available || state_->models.isEmpty())
            sections.append(&section);
    }
    const auto hasEditable = [](const InspectionSection* section) {
        return std::any_of(section->fields.cbegin(),
                           section->fields.cend(),
                           [](const InspectionField& field) { return !field.readOnly; });
    };
    std::stable_partition(sections.begin(), sections.end(), hasEditable);
    for (const InspectionSection* available : sections) {
        const InspectionSection& section = *available;
        auto* group = new QGroupBox{section.title, state_->sectionContainer};
        group->setObjectName(QStringLiteral("aimora.inspector.section.%1").arg(section.id));
        group->setAccessibleName(section.title);
        auto* form = new QFormLayout{group};
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setRowWrapPolicy(QFormLayout::WrapAllRows);
        if (!section.available) {
            group->setCheckable(true);
            group->setChecked(false);
            auto* reason = new QLabel{section.unavailableReason, group};
            reason->setWordWrap(true);
            reason->setProperty("aimoraUnavailable", true);
            form->addRow(reason);
            reason->hide();
            connect(group, &QGroupBox::toggled, reason, &QLabel::setVisible);
        }
        for (const InspectionField& field : section.fields) {
            const InspectionValue value = document.values.value(field.path);
            auto* editorContainer = new QWidget{group};
            // Keep a wrapped caption and its editor in one spanning row so the
            // form cannot size the caption wider than the Inspector viewport.
            auto* editorLayout = new QHBoxLayout;
            editorLayout->setContentsMargins(0, 0, 0, 0);
            QLabel* caption = nullptr;
            const bool appliedVersion = field.readOnly &&
                                        field.path == QStringLiteral("model.version") &&
                                        !state_->models.isEmpty();
            if (!appliedVersion && field.label.size() > 20) {
                auto* column = new QVBoxLayout{editorContainer};
                column->setContentsMargins(0, 0, 0, 0);
                caption = new QLabel{field.label, editorContainer};
                caption->setWordWrap(true);
                caption->setTextFormat(Qt::PlainText);
                column->addWidget(caption);
                column->addLayout(editorLayout);
            } else {
                editorContainer->setLayout(editorLayout);
            }
            EditorBinding binding{
                .field = field,
                .editor = nullptr,
                .unit = nullptr,
                .table = nullptr,
            };

            if (field.kind == QStringLiteral("boolean")) {
                auto* editor = new QCheckBox{editorContainer};
                editor->setChecked(value.value.toBool());
                editor->setTristate(value.mixed);
                if (value.mixed) {
                    editor->setCheckState(Qt::PartiallyChecked);
                }
                binding.editor = editor;
                editorLayout->addWidget(editor);
                connect(editor,
                        &QCheckBox::checkStateChanged,
                        this,
                        [this, path = field.path](Qt::CheckState) { stageScalar(path); });
            } else if (field.kind == QStringLiteral("choice")) {
                auto* editor = new QComboBox{editorContainer};
                editor->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
                editor->setMinimumContentsLength(10);
                if (value.mixed) {
                    editor->addItem(tr("Mixed values"), QVariant{});
                }
                for (const InspectionChoice& choice : field.choices) {
                    QIcon icon;
                    if (field.path == QStringLiteral("model.id") && state_->iconProvider) {
                        for (const auto option : std::as_const(state_->models)) {
                            if (option.toObject().value(QStringLiteral("id")) == choice.value)
                                icon = state_->iconProvider(option.toObject());
                        }
                    }
                    editor->addItem(icon, choice.label, choice.value.toVariant());
                    if (!value.mixed && choice.value == value.value) {
                        editor->setCurrentIndex(editor->count() - 1);
                    }
                }
                binding.editor = editor;
                editorLayout->addWidget(editor, 1);
                connect(editor,
                        &QComboBox::currentIndexChanged,
                        this,
                        [this, path = field.path](int) { stageScalar(path); });
            } else if (field.kind == QStringLiteral("table") ||
                       field.kind == QStringLiteral("curve")) {
                auto* table = new InspectionTable{editorContainer};
                auto* model = new JsonTableModel{value.value.toArray(), table};
                model->setEditable(!field.readOnly);
                table->setModel(model);
                // Keep the stable row key in the model without displacing editable columns.
                table->setColumnHidden(0, true);
                table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
                table->setSelectionBehavior(QAbstractItemView::SelectRows);
                table->setSelectionMode(QAbstractItemView::SingleSelection);
                table->horizontalHeader()->setStretchLastSection(true);
                table->verticalHeader()->setVisible(false);
                table->setMinimumHeight(150);
                binding.editor = table;
                binding.table = model;
                auto* tableColumn = new QVBoxLayout;
                tableColumn->addWidget(table);
                if (!field.readOnly) {
                    auto* rowActions = new QHBoxLayout;
                    auto* addRow = new QPushButton{tr("Add row"), editorContainer};
                    auto* removeRow = new QPushButton{tr("Remove row"), editorContainer};
                    addRow->setAccessibleName(tr("Add row to %1").arg(field.label));
                    removeRow->setAccessibleName(
                        tr("Remove selected row from %1").arg(field.label));
                    rowActions->addWidget(addRow);
                    rowActions->addWidget(removeRow);
                    rowActions->addStretch(1);
                    tableColumn->addLayout(rowActions);
                    connect(
                        addRow, &QPushButton::clicked, this, [this, model, path = field.path]() {
                            model->appendRow();
                            stageTable(path);
                        });
                    connect(removeRow,
                            &QPushButton::clicked,
                            this,
                            [this, model, table, path = field.path]() {
                                model->removeRowAt(table->currentIndex().row());
                                stageTable(path);
                            });
                }
                editorLayout->addLayout(tableColumn, 1);
                connect(model, &QAbstractItemModel::dataChanged, this, [this, path = field.path]() {
                    stageTable(path);
                });
            } else if (field.readOnly) {
                auto* valueLabel = new QLabel{editorContainer};
                valueLabel->setTextFormat(Qt::PlainText);
                valueLabel->setWordWrap(true);
                valueLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                valueLabel->setText(value.mixed ? tr("Mixed values")
                                                : inspectionJsonText(value.value));
                valueLabel->setTextInteractionFlags(Qt::TextSelectableByMouse |
                                                    Qt::TextSelectableByKeyboard);
                valueLabel->setAccessibleName(tr("%1: %2").arg(field.label, valueLabel->text()));
                binding.editor = valueLabel;
                editorLayout->addWidget(valueLabel, 1);
            } else {
                auto* editor = new QLineEdit{editorContainer};
                editor->setText(value.mixed ? QString{} : inspectionJsonText(value.value));
                if (value.mixed) {
                    editor->setPlaceholderText(tr("Mixed values"));
                }
                binding.editor = editor;
                editorLayout->addWidget(editor, 1);
                connect(editor, &QLineEdit::textChanged, this, [this, path = field.path]() {
                    state_->changedEditors.insert(path);
                    stageScalar(path);
                });
                connect(editor, &QLineEdit::editingFinished, this, [this, path = field.path]() {
                    stageScalar(path);
                });
            }

            if (!field.canonicalUnit.isEmpty()) {
                auto* unit = new QComboBox{editorContainer};
                QSet<QString> symbols;
                unit->addItem(field.canonicalUnit);
                symbols.insert(field.canonicalUnit);
                for (const InspectionUnit& candidate : field.displayUnits) {
                    if (!symbols.contains(candidate.symbol)) {
                        unit->addItem(candidate.symbol);
                        symbols.insert(candidate.symbol);
                    }
                }
                unit->setAccessibleName(tr("Display unit for %1").arg(field.label));
                binding.unit = unit;
                unit->setEnabled(!field.readOnly);
                editorLayout->addWidget(unit);
                connect(unit,
                        &QComboBox::currentIndexChanged,
                        this,
                        [this, path = field.path](int) { stageScalar(path); });
            }

            binding.editor->setObjectName(
                QStringLiteral("aimora.inspector.field.%1").arg(field.path));
            if (qobject_cast<QLabel*>(binding.editor) == nullptr) {
                binding.editor->setAccessibleName(field.label);
                binding.editor->setEnabled(!field.readOnly);
            }
            const QString details = issueText(value);
            if (!details.isEmpty()) {
                binding.editor->setToolTip(details);
                binding.editor->setAccessibleDescription(details);
            }
            state_->editors.insert(field.path, binding);
            if (field.readOnly &&
                (field.path == QStringLiteral("calculator.branch") ||
                 field.path == QStringLiteral("calculator.load")) &&
                document.selectionCount == 1) {
                auto* calculate = new QPushButton(tr("Calculate…"), group);
                calculate->setObjectName(QStringLiteral("aimora.inspector.calculate"));
                connect(calculate, &QPushButton::clicked, this, [this, path = field.path]() {
                    emit calculationRequested(path);
                });
                form->addRow(calculate, editorContainer);
            } else if (appliedVersion) {
                form->addRow(tr("Applied version"), editorContainer);
            } else if (caption) {
                caption->setBuddy(binding.editor);
                form->addRow(editorContainer);
            } else if (field.readOnly && binding.editor->sizeHint().width() > 220) {
                caption = new QLabel{field.label, group};
                caption->setBuddy(binding.editor);
                form->addRow(caption);
                form->addRow(editorContainer);
            } else {
                form->addRow(field.label, editorContainer);
            }
            if (field.path == QStringLiteral("model.id") && !state_->models.isEmpty()) {
                state_->modelPreview = new QLabel(group);
                state_->modelPreview->setWordWrap(true);
                state_->modelPreview->setTextFormat(Qt::PlainText);
                state_->modelPreview->setObjectName(
                    QStringLiteral("aimora.inspector.model.preview"));
                state_->previewIcon = new QLabel(group);
                state_->previewIcon->setObjectName(QStringLiteral("aimora.inspector.model.symbol"));
                form->addRow(state_->previewIcon, state_->modelPreview);
            }
            if ((field.path == QStringLiteral("model.id") && !state_->models.isEmpty()) ||
                (state_->models.isEmpty() && field.path == QStringLiteral("asset.name") &&
                 !field.readOnly && document.selectionCount == 1 &&
                 !document.identity.projectionId.isEmpty())) {
                auto* move = new QPushButton(tr("Move by…"), group);
                auto* size = new QPushButton(tr("Symbol size…"), group);
                move->setObjectName(QStringLiteral("aimora.inspector.moveBy"));
                size->setObjectName(QStringLiteral("aimora.inspector.symbolSize"));
                move->setToolTip(tr("Enter horizontal and vertical displacement in drawing units"));
                size->setToolTip(
                    tr("Scale the selected symbol about its center without changing zoom"));
                connect(move, &QPushButton::clicked, this, [this] {
                    emit equipmentTransformRequested(false);
                });
                connect(size, &QPushButton::clicked, this, [this] {
                    emit equipmentTransformRequested(true);
                });
                form->addRow(move, size);
            }
        }
        state_->sectionLayout->addWidget(group);
    }
    state_->sectionLayout->addStretch(1);
    previewSelectedModel();
    updateActions();
}

void SchemaInspectorWidget::previewSelectedModel() {
    if (!state_->modelPreview || !state_->document)
        return;
    const auto selector = state_->editors.value(QStringLiteral("model.id")).editor;
    const auto* combo = qobject_cast<QComboBox*>(selector);
    if (!combo)
        return;
    const auto id = combo->currentData().toString();
    for (const auto option : std::as_const(state_->models)) {
        const auto model = option.toObject();
        if (model.value(QStringLiteral("id")).toString() != id)
            continue;
        const bool pending =
            state_->document->values.value(QStringLiteral("model.id")).value.toString() != id;
        const auto pendingId = pending ? id : QString{};
        if (state_->previewId != pendingId) {
            state_->previewId = pendingId;
            emit pendingModelChanged(state_->document->identity.projectionId,
                                     pending ? model : QJsonObject{});
        }
        const auto name =
            state_->document->values.value(QStringLiteral("asset.name")).value.toString();
        state_->identityLabel->setText(tr("%1 · %2").arg(name, combo->currentText()));
        state_->previewIcon->setPixmap(combo->itemIcon(combo->currentIndex()).pixmap(84, 60));
        state_->previewIcon->setAccessibleName(combo->currentText());
        const auto paths = jsonStringArray(model.value(QStringLiteral("paths")));
        QStringList conflicts;
        QHash<QString, QJsonValue> staged;
        for (const auto& change : state_->draft.edits())
            staged.insert(change.path, change.value);
        QHash<QGroupBox*, bool> visible;
        for (auto it = state_->editors.cbegin(); it != state_->editors.cend(); ++it) {
            auto* container = it->editor->parentWidget();
            auto* group = qobject_cast<QGroupBox*>(container->parentWidget());
            auto* form = group ? qobject_cast<QFormLayout*>(group->layout()) : nullptr;
            if (!form)
                continue;
            if (!it.key().startsWith(QStringLiteral("nameplate."))) {
                visible[group] = true;
                continue;
            }
            const auto value =
                staged.value(it.key(), state_->document->values.value(it.key()).value);
            bool supplied = !value.toString().isEmpty();
            for (const auto row : value.toArray()) {
                const auto cells = row.toObject();
                for (auto cell = cells.begin(); cell != cells.end(); ++cell)
                    supplied |= cell.key() != QStringLiteral("row_id") &&
                                !cell.value().toString().isEmpty();
            }
            const bool applicable = paths.contains(it.key());
            const auto choices =
                model.value(QStringLiteral("choices")).toObject().value(it.key()).toArray();
            if (supplied && (!applicable || (!choices.isEmpty() && !choices.contains(value))))
                conflicts.append(it->field.label);
            form->setRowVisible(container, applicable || supplied);
            visible[group] |= applicable || supplied;
        }
        for (auto it = visible.cbegin(); it != visible.cend(); ++it)
            it.key()->setVisible(it.value());
        auto* jump = state_->jumpToField;
        if (jump->property("modelId").toString() != id || jump->count() == 0) {
            jump->clear();
            jump->setProperty("modelId", id);
            for (const auto& path : paths) {
                const auto binding = state_->editors.value(path);
                if (binding.editor && !binding.field.readOnly)
                    jump->addItem(binding.field.label, path);
            }
            jump->setCurrentIndex(-1);
            jump->setVisible(jump->count() > 8);
        }
        const auto terminals = jsonStringArray(model.value(QStringLiteral("terminals")));
        auto summary = tr("%1 · %2").arg(pending ? tr("Pending model") : tr("Applied model"),
                                         terminals.join(QStringLiteral(" · ")));
        if (pending)
            summary += tr("\nPending version %1 · Applied version %2")
                           .arg(model.value(QStringLiteral("version")).toString(),
                                state_->document->values.value(QStringLiteral("model.version"))
                                    .value.toString());
        if (!conflicts.isEmpty())
            summary += tr("\nClear incompatible values before applying: %1")
                           .arg(conflicts.join(QStringLiteral(", ")));
        state_->modelPreview->setText(summary);
        return;
    }
}

void SchemaInspectorWidget::setTransformBlocker(const QString& reason) {
    if (state_->transformBlocker != reason) {
        state_->transformBlocker = reason;
        updateActions();
    }
}

QWidget* SchemaInspectorWidget::createContactBar(QWidget* parent, bool onDrawing) {
    auto* bar = new QWidget(parent);
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(0, 0, 0, 0);
    auto* position = new QLabel(bar);
    position->setTextFormat(Qt::PlainText);
    auto* open = new QPushButton(tr("Open"), bar);
    auto* close = new QPushButton(tr("Close"), bar);
    const auto prefix = onDrawing ? QStringLiteral("aimora.canvas.contact.")
                                  : QStringLiteral("aimora.inspector.contact.");
    open->setObjectName(prefix + QStringLiteral("open"));
    close->setObjectName(prefix + QStringLiteral("close"));
    position->setObjectName(prefix + QStringLiteral("state"));
    row->addWidget(position);
    row->addWidget(open);
    row->addWidget(close);
    bar->hide();
    connect(open, &QPushButton::clicked, this, [this] { emit contactRequested(false); });
    connect(close, &QPushButton::clicked, this, [this] { emit contactRequested(true); });
    connect(this,
            &SchemaInspectorWidget::contactAvailabilityChanged,
            bar,
            [bar, position, open, close, onDrawing](
                const QString& owner, const QString& state, bool available) {
                position->setText(onDrawing ? owner + QStringLiteral(" · ") + state : state);
                open->setEnabled(available && state == QStringLiteral("CLOSED"));
                close->setEnabled(available && state == QStringLiteral("OPEN"));
                bar->setVisible(!state.isEmpty());
                if (onDrawing) {
                    bar->adjustSize();
                    bar->raise();
                }
            });
    return bar;
}

bool SchemaInspectorWidget::hasOutstandingWork() const noexcept {
    return hasLocalEdits() || !state_->changedEditors.isEmpty() || !state_->pending.isEmpty();
}

void SchemaInspectorWidget::operateContact(bool close) {
    if (state_->stale || !state_->pending.isEmpty() || hasLocalEdits() ||
        !state_->changedEditors.isEmpty() || !state_->client || !state_->client->isReady())
        return;
    const auto* selected = document();
    if (!selected || selected->selectionCount != 1)
        return;
    const bool breaker = selected->values.contains(QStringLiteral("contact.position"));
    const auto path = breaker ? QStringLiteral("model.id") : QStringLiteral("terminal.closed");
    const auto binding = state_->editors.value(path);
    auto* selector = qobject_cast<QComboBox*>(binding.editor);
    if (!selector || binding.field.readOnly || !selector->isEnabled())
        return;
    const auto prefix = breaker ? QStringLiteral("breaker.rated_") : QString{};
    const auto target = prefix + (close ? QStringLiteral("closed") : QStringLiteral("open"));
    const auto previous = prefix + (close ? QStringLiteral("open") : QStringLiteral("closed"));
    const int index = selector->findData(target);
    if (index < 0 || selector->currentData().toString() != previous ||
        selected->values.value(path).value.toString() != previous)
        return;
    selector->setCurrentIndex(index);
    submitCommit();
}

void SchemaInspectorWidget::updateActions() {
    const bool pending = !state_->pending.isEmpty();
    const bool connected = state_->client != nullptr && state_->client->isReady();
    QString position;
    QString owner;
    if (const auto* selected = document(); selected && selected->selectionCount == 1) {
        const auto key = QStringLiteral("terminal.closed");
        if (selected->values.contains(QStringLiteral("contact.position")))
            position =
                selected->values.value(QStringLiteral("contact.position")).value.toString();
        else if (state_->editors.contains(key) && !state_->editors.value(key).field.readOnly)
            position = selected->values.value(key).value.toString().toUpper();
        owner = selected->identity.assetId;
    }
    emit contactAvailabilityChanged(owner,
                                    position,
                                    connected && !pending && !state_->stale && !hasLocalEdits() &&
                                        state_->changedEditors.isEmpty());
    const bool available = state_->document.has_value();
    QString reason = state_->transformBlocker;
    if (!connected || !available || state_->stale)
        reason = tr("Reload the selected equipment from the project service.");
    else if (pending)
        reason = tr("Wait for the current edit to finish.");
    else if (state_->draft.isDirty())
        reason = tr("Apply or revert your changes before moving or sizing the symbol.");
    for (const auto& id :
         {QStringLiteral("aimora.inspector.moveBy"), QStringLiteral("aimora.inspector.symbolSize")})
        if (auto* control = findChild<QPushButton*>(id)) {
            if (!control->property("enabledTip").isValid())
                control->setProperty("enabledTip", control->toolTip());
            control->setEnabled(reason.isEmpty());
            control->setToolTip(reason.isEmpty() ? control->property("enabledTip").toString()
                                                 : reason);
            control->setAccessibleDescription(control->toolTip());
        }
    state_->applyButton->setEnabled(available && connected && state_->draft.isDirty() &&
                                    !state_->stale && !pending);
    state_->revertButton->setEnabled(available && state_->draft.isDirty() && !pending);
    state_->reloadButton->setEnabled(state_->requestedIdentity.has_value() && connected &&
                                     !pending);
    state_->undoButton->setEnabled(connected && !pending && !state_->draft.isDirty() &&
                                   state_->document && state_->document->undoAvailable);
    state_->redoButton->setEnabled(connected && !pending && !state_->draft.isDirty() &&
                                   state_->document && state_->document->redoAvailable);
}

void SchemaInspectorWidget::setStatus(const QString& message, bool error) {
    state_->statusLabel->setText(message);
    state_->statusLabel->setProperty("aimoraError", error);
    state_->statusLabel->setAccessibleDescription(message);
    state_->statusLabel->style()->unpolish(state_->statusLabel);
    state_->statusLabel->style()->polish(state_->statusLabel);
}

void SchemaInspectorWidget::stageScalar(const QString& path) {
    const auto iterator = state_->editors.constFind(path);
    if (iterator == state_->editors.cend() || iterator->field.readOnly ||
        !state_->document.has_value()) {
        return;
    }
    QJsonValue edited;
    if (auto* checkBox = qobject_cast<QCheckBox*>(iterator->editor)) {
        if (checkBox->checkState() == Qt::PartiallyChecked) {
            return;
        }
        edited = checkBox->isChecked();
    } else if (auto* combo = qobject_cast<QComboBox*>(iterator->editor)) {
        if (!combo->currentData().isValid()) {
            return;
        }
        edited = QJsonValue::fromVariant(combo->currentData());
    } else if (auto* lineEdit = qobject_cast<QLineEdit*>(iterator->editor)) {
        const QJsonValue reference = state_->document->values.value(path).value;
        const auto parsed = inspectionJsonValue(lineEdit->text(), reference);
        if (!parsed.has_value()) {
            setStatus(tr("%1 contains an invalid value.").arg(iterator->field.label), true);
            return;
        }
        edited = *parsed;
    } else {
        return;
    }
    const QString unit = iterator->unit != nullptr ? iterator->unit->currentText() : QString{};
    state_->draft.setEdit(path, edited, unit);
    if (path == QStringLiteral("model.id") || path.startsWith(QStringLiteral("nameplate.")))
        previewSelectedModel();
    setStatus(tr("%1 local change(s) pending Julia validation.").arg(state_->draft.size()));
    updateActions();
}

void SchemaInspectorWidget::stageTable(const QString& path) {
    const auto iterator = state_->editors.constFind(path);
    if (iterator == state_->editors.cend() || iterator->table == nullptr ||
        iterator->field.readOnly) {
        return;
    }
    state_->draft.setEdit(path, iterator->table->rows());
    previewSelectedModel();
    setStatus(tr("%1 local change(s) pending Julia validation.").arg(state_->draft.size()));
    updateActions();
}

void SchemaInspectorWidget::submitCommit() {
    if (state_->client == nullptr || !state_->client->isReady() || state_->stale) {
        return;
    }
    // A native Apply click need not move focus on every platform. Commit a
    // live table delegate before taking the snapshot, including on macOS.
    if (auto* focused = QApplication::focusWidget(); focused && isAncestorOf(focused))
        focused->clearFocus();
    for (const auto& path : std::as_const(state_->changedEditors)) {
        const auto binding = state_->editors.value(path);
        if (!binding.editor || binding.editor->parentWidget()->isHidden())
            continue;
        const auto* line = qobject_cast<QLineEdit*>(binding.editor);
        if (!line ||
            !inspectionJsonValue(line->text(), state_->document->values.value(path).value)) {
            setStatus(tr("Check %1 before applying.").arg(binding.field.label), true);
            binding.editor->setFocus();
            return;
        }
        stageScalar(path);
    }
    if (auto* message = findChild<QLabel*>(QStringLiteral("aimora.inspector.fieldError"));
        message && message->parentWidget()) {
        auto* form = qobject_cast<QFormLayout*>(message->parentWidget()->layout());
        if (form)
            form->removeRow(message);
    }
    const QJsonObject request = state_->draft.commitRequest();
    if (request.isEmpty()) {
        return;
    }
    const QString requestId =
        state_->client->sendRequest(protocol::generated::Method::InspectorCommit, request);
    if (requestId.isEmpty()) {
        setStatus(tr("The inspector transaction could not be sent."), true);
        return;
    }
    state_->pending.insert(requestId, RequestOperation::Commit);
    setStatus(tr("Validating transaction in Julia..."));
    updateActions();
}

void SchemaInspectorWidget::submitHistory(bool undo) {
    if (state_->client == nullptr || !state_->client->isReady() || !state_->document.has_value() ||
        state_->draft.isDirty()) {
        return;
    }
    QJsonObject request = state_->document->identity.toRequest();
    request.remove(QStringLiteral("projection_id"));
    request.remove(QStringLiteral("view_id"));
    request.insert(QStringLiteral("base_revision"), state_->document->revision);
    const auto method = undo ? protocol::generated::Method::InspectorUndo
                             : protocol::generated::Method::InspectorRedo;
    const QString requestId = state_->client->sendRequest(method, request);
    if (requestId.isEmpty()) {
        setStatus(tr("The inspector history request could not be sent."), true);
        return;
    }
    state_->pending.insert(requestId, undo ? RequestOperation::Undo : RequestOperation::Redo);
    setStatus(undo ? tr("Undoing in Julia...") : tr("Redoing in Julia..."));
    updateActions();
}

void SchemaInspectorWidget::reloadAuthoritative() {
    if (state_->client == nullptr || !state_->client->isReady() ||
        !state_->requestedIdentity.has_value()) {
        setStatus(tr("The Julia inspection service is not ready."), true);
        return;
    }
    state_->pending.removeIf(
        [](auto request) { return request.value() == RequestOperation::Describe; });
    const QString requestId = state_->client->sendRequest(
        protocol::generated::Method::InspectorDescribe, state_->requestedIdentity->toRequest());
    if (requestId.isEmpty()) {
        setStatus(tr("The inspector schema request could not be sent."), true);
        return;
    }
    state_->pending.insert(requestId, RequestOperation::Describe);
    setStatus(tr("Loading authoritative inspector schema..."));
    updateActions();
}

void SchemaInspectorWidget::handleResponse(const QString& requestId,
                                           bool ok,
                                           const QJsonObject& result,
                                           const QString& errorCode,
                                           const QString& errorMessage) {
    const auto iterator = state_->pending.find(requestId);
    if (iterator == state_->pending.end()) {
        return;
    }
    const RequestOperation operation = iterator.value();
    state_->pending.erase(iterator);
    const QJsonObject details = state_->failureDetails.take(requestId);
    if (!ok) {
        if (!state_->previewId.isEmpty()) {
            state_->previewId.clear();
            emit pendingModelChanged({}, {});
        }
        QString message = errorMessage;
        const QJsonArray issues = details.value(QStringLiteral("issues")).toArray();
        for (const QJsonValue issueValue : issues) {
            const QString issue = issueValue.toObject().value(QStringLiteral("message")).toString();
            if (!issue.isEmpty()) {
                message += QStringLiteral("\n") + issue;
            }
        }
        if (errorCode == QStringLiteral("REVISION_CONFLICT")) {
            state_->stale = true;
            message += tr("\nLocal edits were preserved. Reload before applying again.");
        }
        for (auto it = state_->editors.cbegin(); it != state_->editors.cend(); ++it) {
            if (it->field.readOnly || it->editor->parentWidget()->isHidden())
                continue;
            const auto key =
                it.key().startsWith(QStringLiteral("nameplate.")) ? it.key().mid(10) : it.key();
            if (!message.contains(key) &&
                !message.contains(it->field.label.section(QStringLiteral(" ("), 0, 0)))
                continue;
            auto* fieldRow = it->editor->parentWidget();
            auto* group = fieldRow->parentWidget();
            if (auto* form = qobject_cast<QFormLayout*>(group->layout())) {
                int row = -1;
                QFormLayout::ItemRole role{};
                form->getWidgetPosition(fieldRow, &row, &role);
                if (row >= 0) {
                    auto* issue = new QLabel(group);
                    issue->setObjectName(QStringLiteral("aimora.inspector.fieldError"));
                    issue->setTextFormat(Qt::PlainText);
                    issue->setWordWrap(true);
                    issue->setProperty("aimoraError", true);
                    issue->setText(message);
                    issue->setBuddy(it->editor);
                    form->insertRow(row + 1, issue);
                }
            }
            it->editor->setAccessibleDescription(message);
            it->editor->setFocus();
            if (auto* scroll = findChild<QScrollArea*>())
                scroll->ensureWidgetVisible(it->editor);
            if (auto* line = qobject_cast<QLineEdit*>(it->editor))
                line->setPlaceholderText(tr("Required · check input"));
            break;
        }
        setStatus(QStringLiteral("%1: %2").arg(errorCode, message), true);
        updateActions();
        return;
    }
    if (operation == RequestOperation::Describe) {
        const bool loaded = setDocument(result);
        Q_UNUSED(loaded);
        return;
    }
    const QString status = result.value(QStringLiteral("status")).toString();
    if (status != QStringLiteral("accepted")) {
        setStatus(tr("Julia returned inspector status '%1'.").arg(status), true);
        updateActions();
        return;
    }
    const auto drawingRevision = result.value(QStringLiteral("drawing_revision")).toString();
    if (!drawingRevision.isEmpty()) {
        emit canonicalProjectEdited(result.value(QStringLiteral("project_id")).toString(),
                                    drawingRevision,
                                    result.value(QStringLiteral("modified")).toBool(),
                                    result.value(QStringLiteral("can_undo")).toBool(),
                                    result.value(QStringLiteral("can_redo")).toBool(),
                                    result);
    }
    emit affectedViewsChanged(
        jsonStringArray(result.value(QStringLiteral("affected_model_paths"))),
        jsonStringArray(result.value(QStringLiteral("affected_view_ids"))),
        jsonStringArray(result.value(QStringLiteral("invalidated_result_ids"))));
    state_->draft.clear();
    state_->stale = false;
    reloadAuthoritative();
}

} // namespace aimora::studio::inspector
