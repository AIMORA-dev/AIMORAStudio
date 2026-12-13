// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/inspector/schema_inspector_widget.hpp"

#include "aimora/studio/protocol/generated/service_protocol.hpp"
#include "aimora/studio/protocol/service_client.hpp"

#include <QAbstractTableModel>
#include <QCheckBox>
#include <QComboBox>
#include <QFont>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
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

class JsonTableModel final : public QAbstractTableModel {
  public:
    explicit JsonTableModel(QJsonArray rows, QObject* parent = nullptr)
        : QAbstractTableModel{parent}, rows_{std::move(rows)} {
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
    QLabel* identityLabel{nullptr};
    QLabel* statusLabel{nullptr};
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
    state_->statusLabel->setTextInteractionFlags(Qt::TextSelectableByKeyboard);
    state_->statusLabel->setObjectName(QStringLiteral("aimora.inspector.status"));
    rootLayout->addWidget(state_->statusLabel);

    auto* scrollArea = new QScrollArea{this};
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    state_->sectionContainer = new QWidget{scrollArea};
    state_->sectionLayout = new QVBoxLayout{state_->sectionContainer};
    state_->sectionLayout->setContentsMargins(0, 0, 0, 0);
    state_->sectionLayout->addStretch(1);
    scrollArea->setWidget(state_->sectionContainer);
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

SchemaInspectorWidget::~SchemaInspectorWidget() = default;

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

void SchemaInspectorWidget::inspect(const InspectionIdentity& identity) {
    if (!identity.isValid()) {
        setStatus(tr("The selected semantic identity is incomplete."), true);
        return;
    }
    state_->requestedIdentity = identity;
    state_->document.reset();
    state_->draft.clear();
    state_->stale = false;
    renderDocument();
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

void SchemaInspectorWidget::clearPlacementModels() {
    delete std::exchange(state_->placement, nullptr);
}

void SchemaInspectorWidget::showPlacementModels(const QJsonArray& models, const QString& query) {
    clearPlacementModels();
    if (models.isEmpty() || models.size() > 256)
        return;
    auto* box = new QGroupBox(tr("New equipment"), this);
    state_->placement = box;
    box->setLayout(new QVBoxLayout);
    static_cast<QVBoxLayout*>(layout())->insertWidget(0, box);
    auto* selector = new QComboBox(box);
    selector->setObjectName(QStringLiteral("aimora.placement.model"));
    selector->setAccessibleName(tr("Model"));
    auto* label = new QLabel(tr("Model"), box);
    label->setBuddy(selector);
    box->layout()->addWidget(label);
    box->layout()->addWidget(selector);
    const auto term = query.trimmed().toLower();
    int current = 0;
    for (const auto value : models) {
        const auto model = value.toObject();
        const auto title = model.value(QStringLiteral("label")).toString();
        if (title.isEmpty())
            continue;
        selector->addItem(
            state_->iconProvider ? state_->iconProvider(model) : QIcon{}, title, model);
        if (!term.isEmpty() && (title.toLower().startsWith(term) ||
                                model.value(QStringLiteral("aliases")).toArray().contains(term)))
            current = selector->count() - 1;
    }
    if (selector->count() == 0)
        return;
    auto* fields = new QWidget(box);
    box->layout()->addWidget(fields);
    auto* form = new QFormLayout(fields);
    form->setContentsMargins(0, 0, 0, 0);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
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
            const auto choices = field.value(QStringLiteral("choices")).toArray();
            if (!choices.isEmpty()) {
                auto* choice = new QComboBox(fields);
                choice->setObjectName(name);
                choice->addItem(QString{});
                for (const auto item : choices)
                    choice->addItem(item.toString());
                form->addRow(title, choice);
                connect(choice, &QComboBox::currentIndexChanged, fields, updateInputs);
            } else {
                auto* edit = new QLineEdit(fields);
                edit->setObjectName(name);
                edit->setPlaceholderText(tr("Required"));
                form->addRow(title, edit);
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
    state_->modelPreview = nullptr;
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
        return std::any_of(section->fields.cbegin(), section->fields.cend(),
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
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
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
            auto* editorLayout = new QHBoxLayout{editorContainer};
            editorLayout->setContentsMargins(0, 0, 0, 0);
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
                auto* table = new QTableView{editorContainer};
                auto* model = new JsonTableModel{value.value.toArray(), table};
                model->setEditable(!field.readOnly);
                table->setModel(model);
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
            if (field.readOnly && binding.editor->sizeHint().width() > 220) {
                auto* caption = new QLabel{field.label, group};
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
                form->addRow(state_->modelPreview);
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
            if (!applicable && supplied)
                conflicts.append(it->field.label);
            form->setRowVisible(container, applicable || supplied);
            visible[group] |= applicable || supplied;
        }
        for (auto it = visible.cbegin(); it != visible.cend(); ++it)
            it.key()->setVisible(it.value());
        const auto terminals = jsonStringArray(model.value(QStringLiteral("terminals")));
        auto summary =
            tr("%1 · %2").arg(combo->currentText(), terminals.join(QStringLiteral(" · ")));
        if (!conflicts.isEmpty())
            summary += tr("\nClear incompatible values before applying: %1")
                           .arg(conflicts.join(QStringLiteral(", ")));
        state_->modelPreview->setText(summary);
        return;
    }
}

void SchemaInspectorWidget::updateActions() {
    const bool available = state_->document.has_value();
    const bool pending = !state_->pending.isEmpty();
    const bool connected = state_->client != nullptr && state_->client->isReady();
    state_->applyButton->setEnabled(available && connected && state_->draft.isDirty() &&
                                    !state_->stale && !pending);
    state_->revertButton->setEnabled(available && state_->draft.isDirty() && !pending);
    state_->reloadButton->setEnabled(state_->requestedIdentity.has_value() && connected &&
                                     !pending);
    state_->undoButton->setEnabled(available && connected && state_->document->undoAvailable &&
                                   !state_->draft.isDirty() && !pending);
    state_->redoButton->setEnabled(available && connected && state_->document->redoAvailable &&
                                   !state_->draft.isDirty() && !pending);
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
                                    result.value(QStringLiteral("can_redo")).toBool(), result);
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
