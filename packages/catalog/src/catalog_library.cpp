// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/catalog/catalog_library.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFrame>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMimeData>
#include <QPainter>
#include <QPixmap>
#include <QPolygonF>
#include <QPushButton>
#include <QResource>
#include <QScreen>
#include <QScrollArea>
#include <QSet>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>
#include <utility>

static void initializeEquipmentCatalogResource() {
    Q_INIT_RESOURCE(equipment_catalog);
}

namespace aimora::studio::catalog {
namespace {

constexpr qsizetype maximumEntries = 10'000;
constexpr qsizetype maximumKeywords = 256;
constexpr qsizetype maximumParts = 1'000;
constexpr auto catalogMimeType = "application/vnd.aimora.catalog-entry+json";

enum CatalogRole {
    IdRole = Qt::UserRole + 1,
    ScopeRole,
    CategoryRole,
    KindRole,
    SearchRole,
    ModelSearchRole,
    KeywordRole,
    PlacementAvailableRole,
    GroupRole,
    LabelRole,
};

qreal previewScale(const QRectF& extent) {
    return std::min(36.0 / extent.width(), 24.0 / extent.height());
}

[[nodiscard]] QIcon symbolPreview(const QJsonObject& placement, const QColor& color) {
    const QJsonArray bounds = placement.value(QStringLiteral("bounds")).toArray();
    const QJsonArray geometry = placement.value(QStringLiteral("geometry")).toArray();
    if (bounds.size() != 4 || geometry.isEmpty() || geometry.size() > 128) {
        return {};
    }
    const QRectF extent{QPointF{bounds.at(0).toDouble(), bounds.at(2).toDouble()},
                        QPointF{bounds.at(1).toDouble(), bounds.at(3).toDouble()}};
    if (extent.isEmpty()) {
        return {};
    }
    QPixmap pixmap{42, 30};
    pixmap.fill(Qt::transparent);
    QPainter painter{&pixmap};
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(21, 15);
    const qreal scale = previewScale(extent);
    painter.scale(scale, scale);
    painter.translate(-extent.center());
    QPen pen{color};
    pen.setCosmetic(true);
    pen.setWidthF(1.5);
    painter.setPen(pen);
    for (const QJsonValue value : geometry) {
        const QJsonObject primitive = value.toObject();
        const QString kind = primitive.value(QStringLiteral("kind")).toString();
        QPolygonF points;
        for (const QJsonValue point : primitive.value(QStringLiteral("points")).toArray()) {
            const QJsonArray coords = point.toArray();
            if (coords.size() == 2) {
                points.append(QPointF{coords.at(0).toDouble(), coords.at(1).toDouble()});
            }
        }
        if (kind == QStringLiteral("line") || kind == QStringLiteral("polyline")) {
            painter.drawPolyline(points);
        } else if (kind == QStringLiteral("polygon")) {
            painter.drawPolygon(points);
        } else if (points.size() == 1) {
            const QJsonArray radii = primitive.value(QStringLiteral("radii")).toArray();
            if (radii.isEmpty()) {
                continue;
            }
            const qreal radius = radii.at(0).toDouble();
            const qreal ry = radii.size() == 2 ? radii.at(1).toDouble() : radius;
            const QPointF center = points.first();
            const QRectF oval{center.x() - radius, center.y() - ry, radius * 2, ry * 2};
            const QJsonArray angles = primitive.value(QStringLiteral("angles")).toArray();
            if (kind == QStringLiteral("arc") && angles.size() == 2) {
                painter.drawArc(oval, -angles.at(0).toInt() * 16, -angles.at(1).toInt() * 16);
            } else if (kind == QStringLiteral("circle") || kind == QStringLiteral("ellipse")) {
                painter.drawEllipse(oval);
            }
        }
    }
    for (const auto point : placement.value(QStringLiteral("terminal_points")).toArray()) {
        const auto xy = point.toArray();
        if (xy.size() == 2 && xy.at(0).isDouble() && xy.at(1).isDouble())
            painter.drawEllipse(QPointF(xy.at(0).toDouble(), xy.at(1).toDouble()), 1.5, 1.5);
    }
    return QIcon{pixmap};
}

void setError(QString* errorMessage, const QString& message) {
    if(errorMessage != nullptr) {
        *errorMessage = message;
    }
}

[[nodiscard]] bool requiredString(
    const QJsonObject& object,
    const QString& key,
    QString* destination,
    QString* errorMessage
) {
    const QJsonValue value = object.value(key);
    if(!value.isString() || value.toString().trimmed().isEmpty()) {
        setError(errorMessage, QStringLiteral("Catalog field '%1' is missing.").arg(key));
        return false;
    }
    *destination = value.toString();
    return true;
}

[[nodiscard]] bool stringArray(
    const QJsonValue& value,
    QStringList* destination,
    QString* errorMessage
) {
    if(!value.isArray() || value.toArray().size() > maximumKeywords) {
        setError(errorMessage, QStringLiteral("Catalog string array is invalid."));
        return false;
    }
    QSet<QString> unique;
    for(const QJsonValue item : value.toArray()) {
        if(!item.isString() || item.toString().trimmed().isEmpty()
           || unique.contains(item.toString())) {
            setError(errorMessage, QStringLiteral("Catalog string array contains invalid data."));
            return false;
        }
        unique.insert(item.toString());
        destination->push_back(item.toString());
    }
    return true;
}

[[nodiscard]] std::optional<CatalogPart>
parsePart(const QJsonObject& object, QString* errorMessage) {
    CatalogPart part;
    if(!requiredString(object, QStringLiteral("number"), &part.number, errorMessage)
       || !requiredString(
           object,
           QStringLiteral("description"),
           &part.description,
           errorMessage
       )
       || !requiredString(object, QStringLiteral("unit"), &part.unit, errorMessage)) {
        return std::nullopt;
    }
    const QJsonValue quantity = object.value(QStringLiteral("quantity"));
    if(!quantity.isDouble() || quantity.toInteger() <= 0
       || quantity.toInteger() > 1'000'000) {
        setError(errorMessage, QStringLiteral("Catalog part quantity is invalid."));
        return std::nullopt;
    }
    part.quantity = static_cast<int>(quantity.toInteger());
    return part;
}

[[nodiscard]] std::optional<CatalogEntry>
parseEntry(const QJsonObject& object, QString* errorMessage) {
    CatalogEntry entry;
    if(!requiredString(object, QStringLiteral("kind"), &entry.kind, errorMessage)
       || !requiredString(object, QStringLiteral("id"), &entry.id, errorMessage)
       || !requiredString(object, QStringLiteral("scope"), &entry.scope, errorMessage)
       || !requiredString(object, QStringLiteral("category"), &entry.category, errorMessage)
       || !requiredString(object, QStringLiteral("label"), &entry.label, errorMessage)
       || !requiredString(
           object,
           QStringLiteral("description"),
           &entry.description,
           errorMessage
       )) {
        return std::nullopt;
    }
    if(entry.kind != QStringLiteral("equipment")
       && entry.kind != QStringLiteral("assembly")) {
        setError(errorMessage, QStringLiteral("Catalog entry kind is unsupported."));
        return std::nullopt;
    }
    if(entry.scope != QStringLiteral("system") && entry.scope != QStringLiteral("user")
       && entry.scope != QStringLiteral("project")) {
        setError(errorMessage, QStringLiteral("Catalog entry scope is unsupported."));
        return std::nullopt;
    }
    entry.equipmentClass =
        object.value(QStringLiteral("equipment_class")).toString();
    entry.symbolId = object.value(QStringLiteral("symbol_id")).toString();
    entry.designatorPrefix =
        object.value(QStringLiteral("designator_prefix")).toString();
    if(entry.kind == QStringLiteral("equipment")
       && (entry.equipmentClass.isEmpty() || entry.symbolId.isEmpty()
           || entry.designatorPrefix.isEmpty())) {
        setError(errorMessage, QStringLiteral("Equipment display metadata is incomplete."));
        return std::nullopt;
    }
    if(!stringArray(
           object.value(QStringLiteral("keywords")),
           &entry.keywords,
           errorMessage
       )) {
        return std::nullopt;
    }
    const QJsonArray parts = object.value(QStringLiteral("parts")).toArray();
    if(parts.isEmpty() || parts.size() > maximumParts) {
        setError(errorMessage, QStringLiteral("Catalog parts-list data is invalid."));
        return std::nullopt;
    }
    for(const QJsonValue value : parts) {
        if(!value.isObject()) {
            setError(errorMessage, QStringLiteral("Catalog part is not an object."));
            return std::nullopt;
        }
        const auto part = parsePart(value.toObject(), errorMessage);
        if(!part.has_value()) {
            return std::nullopt;
        }
        entry.parts.push_back(*part);
    }
    const QJsonValue memberCount = object.value(QStringLiteral("member_count"));
    if(!memberCount.isDouble() || memberCount.toInteger() < 0
       || memberCount.toInteger() > 1'000) {
        setError(errorMessage, QStringLiteral("Catalog member count is invalid."));
        return std::nullopt;
    }
    entry.memberCount = memberCount.toInteger();
    if((entry.kind == QStringLiteral("assembly")) != (entry.memberCount > 0)) {
        setError(errorMessage, QStringLiteral("Catalog assembly member count is inconsistent."));
        return std::nullopt;
    }
    return entry;
}

class CatalogEntryModel final : public QStandardItemModel {
  public:
    using QStandardItemModel::QStandardItemModel;

    void setEntries(const QVector<CatalogEntry>& entries) {
        clear();
        for(const CatalogEntry& entry : entries) {
            auto* item = new QStandardItem{
                QStringLiteral("%1\n%2").arg(entry.label, entry.category)
            };
            item->setEditable(false);
            item->setData(entry.id, IdRole);
            item->setData(entry.scope, ScopeRole);
            item->setData(entry.keywords, KeywordRole);
            item->setData(entry.label.toLower(), LabelRole);
            item->setData(entry.category, CategoryRole);
            item->setData(entry.category + QLatin1Char(' ') + entry.label, GroupRole);
            item->setData(entry.kind, KindRole);
            item->setData(QStringLiteral("%1 %2 %3 %4 %5 %6")
                              .arg(entry.id,
                                   entry.label,
                                   entry.description,
                                   entry.equipmentClass,
                                   entry.category,
                                   entry.keywords.join(QLatin1Char(' ')))
                              .toLower(),
                          SearchRole);
            appendRow(item);
        }
    }

    [[nodiscard]] QStringList mimeTypes() const override {
        return {QString::fromLatin1(catalogMimeType)};
    }

    [[nodiscard]] QMimeData* mimeData(const QModelIndexList& indexes) const override {
        auto* data = new QMimeData;
        if(indexes.isEmpty() || (indexes.front().data(PlacementAvailableRole).isValid() &&
            !indexes.front().data(PlacementAvailableRole).toBool())) {
            return data;
        }
        const QModelIndex index = indexes.front();
        const QJsonObject payload{
            {QStringLiteral("catalog_id"), index.data(IdRole).toString()},
            {QStringLiteral("kind"), index.data(KindRole).toString()},
        };
        data->setData(
            QString::fromLatin1(catalogMimeType),
            QJsonDocument{payload}.toJson(QJsonDocument::Compact)
        );
        return data;
    }

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override {
        return QStandardItemModel::flags(index) | Qt::ItemIsDragEnabled;
    }
};

class CatalogFilterModel final : public QSortFilterProxyModel {
  public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

    void showVariant(const QModelIndex& current, const QIcon& icon) {
        const QModelIndex previous = previewIndex_;
        previewIndex_ = current;
        previewIcon_ = icon;
        if (previous.isValid() && previous != current)
            emit dataChanged(previous, previous, {Qt::DecorationRole});
        if (current.isValid())
            emit dataChanged(current, current, {Qt::DecorationRole});
    }

    QVariant data(const QModelIndex& index, int role) const override {
        if (role == Qt::DecorationRole && index == previewIndex_ && !previewIcon_.isNull())
            return previewIcon_;
        return QSortFilterProxyModel::data(index, role);
    }

    void setAvailableOnly(bool enabled) {
        beginFilterChange();
        availableOnly_ = enabled;
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
    }

    void setSearch(const QString& search) {
        phrase_ = search.simplified().toLower();
        searchTerms_ = phrase_.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        invalidate();
    }

    bool lessThan(const QModelIndex& left, const QModelIndex& right) const override {
        if (!phrase_.isEmpty()) {
            const auto rank = [this](const QModelIndex& index) {
                const auto label = index.data(LabelRole).toString();
                if (label == phrase_)
                    return 0;
                if (index.data(ModelSearchRole)
                        .toStringList()
                        .contains(phrase_, Qt::CaseInsensitive))
                    return 1;
                // Shared keywords also describe associated parts. Prefer the
                // named family (Feeder bay over a cable tagged "feeder").
                if (index.data(KeywordRole).toStringList().contains(phrase_, Qt::CaseInsensitive))
                    return label.split(QLatin1Char(' ')).contains(phrase_) ? 2 : 3;
                return label.split(QLatin1Char(' ')).contains(phrase_) ? 4 : 5;
            };
            const auto a = rank(left);
            const auto b = rank(right);
            if (a != b)
                return a < b;
        }
        const bool available = left.data(PlacementAvailableRole).toBool();
        if (available != right.data(PlacementAvailableRole).toBool())
            return available;
        if (!phrase_.isEmpty()) {
            const auto rank = [this](const QModelIndex& index) {
                const auto label = index.data(LabelRole).toString();
                if (label == phrase_)
                    return 0;
                if (label.startsWith(phrase_))
                    return 1;
                return label.contains(phrase_) ? 2 : 3;
            };
            const int a = rank(left);
            const int b = rank(right);
            if (a != b)
                return a < b;
        }
        return QSortFilterProxyModel::lessThan(left, right);
    }

    void setScope(QString scope) {
        beginFilterChange();
        scope_ = std::move(scope);
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
    }

    void setCategory(QString category) {
        beginFilterChange();
        category_ = std::move(category);
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
    }

  protected:
    [[nodiscard]] bool filterAcceptsRow(
        int sourceRow,
        const QModelIndex& sourceParent
    ) const override {
        const QModelIndex index = sourceModel()->index(sourceRow, 0, sourceParent);
        if (availableOnly_ && !index.data(PlacementAvailableRole).toBool())
            return false;
        if(!scope_.isEmpty() && index.data(ScopeRole).toString() != scope_) {
            return false;
        }
        if(!category_.isEmpty()
           && index.data(CategoryRole).toString() != category_) {
            return false;
        }
        const QString searchText =
            index.data(SearchRole).toString() + QLatin1Char(' ') +
            index.data(ModelSearchRole).toStringList().join(QLatin1Char(' '));
        return std::all_of(
            searchTerms_.cbegin(),
            searchTerms_.cend(),
            [&searchText](const QString& term) {
                return searchText.contains(term, Qt::CaseInsensitive);
            }
        );
    }

  private:
    QPersistentModelIndex previewIndex_;
    QIcon previewIcon_;
    QString phrase_;
    bool availableOnly_{false};
    QStringList searchTerms_;
    QString scope_;
    QString category_;
};

} // namespace

std::optional<CatalogDocument>
CatalogDocument::fromJson(const QJsonObject& object, QString* errorMessage) {
    CatalogDocument document;
    if(!requiredString(object, QStringLiteral("schema"), &document.schema, errorMessage)
       || !requiredString(object, QStringLiteral("version"), &document.version, errorMessage)
       || !requiredString(
           object,
           QStringLiteral("source_owner"),
           &document.sourceOwner,
           errorMessage
       )) {
        return std::nullopt;
    }
    if(document.schema != QStringLiteral("aimora-equipment-library-v1")
       || document.version != QStringLiteral("1.0.0")
       || document.sourceOwner != QStringLiteral("AIMORAResources/AIMORACatalogs")) {
        setError(errorMessage, QStringLiteral("Catalog identity is unsupported."));
        return std::nullopt;
    }
    const QJsonArray collections =
        object.value(QStringLiteral("collections")).toArray();
    if(collections.size() != 3) {
        setError(errorMessage, QStringLiteral("Catalog collection set is incomplete."));
        return std::nullopt;
    }
    QSet<QString> scopes;
    for(const QJsonValue value : collections) {
        const QJsonObject collectionObject = value.toObject();
        CatalogCollection collection;
        if(!requiredString(
               collectionObject,
               QStringLiteral("scope"),
               &collection.scope,
               errorMessage
           )) {
            return std::nullopt;
        }
        const QJsonValue mutableValue =
            collectionObject.value(QStringLiteral("mutable"));
        const QJsonValue countValue =
            collectionObject.value(QStringLiteral("count"));
        if(!mutableValue.isBool() || !countValue.isDouble()
           || countValue.toInteger() < 0 || scopes.contains(collection.scope)) {
            setError(errorMessage, QStringLiteral("Catalog collection is invalid."));
            return std::nullopt;
        }
        collection.mutableCollection = mutableValue.toBool();
        collection.count = countValue.toInteger();
        scopes.insert(collection.scope);
        document.collections.push_back(collection);
    }
    const QSet<QString> requiredScopes{
        QStringLiteral("system"),
        QStringLiteral("user"),
        QStringLiteral("project"),
    };
    if(scopes != requiredScopes) {
        setError(errorMessage, QStringLiteral("Catalog collection scopes are incomplete."));
        return std::nullopt;
    }
    const QJsonArray entries = object.value(QStringLiteral("entries")).toArray();
    if(entries.isEmpty() || entries.size() > maximumEntries) {
        setError(errorMessage, QStringLiteral("Catalog entry count is invalid."));
        return std::nullopt;
    }
    QSet<QString> identifiers;
    for(const QJsonValue value : entries) {
        if(!value.isObject()) {
            setError(errorMessage, QStringLiteral("Catalog entry is not an object."));
            return std::nullopt;
        }
        const auto entry = parseEntry(value.toObject(), errorMessage);
        if(!entry.has_value()) {
            return std::nullopt;
        }
        if(identifiers.contains(entry->id)) {
            setError(errorMessage, QStringLiteral("Catalog entry ID is duplicated."));
            return std::nullopt;
        }
        identifiers.insert(entry->id);
        document.entries.push_back(*entry);
    }
    for(const CatalogCollection& collection : document.collections) {
        const qsizetype actualCount = std::count_if(
            document.entries.cbegin(),
            document.entries.cend(),
            [&collection](const CatalogEntry& entry) {
                return entry.scope == collection.scope;
            }
        );
        if(actualCount != collection.count
           || collection.mutableCollection
               == (collection.scope == QStringLiteral("system"))) {
            setError(errorMessage, QStringLiteral("Catalog collection count is inconsistent."));
            return std::nullopt;
        }
    }
    return document;
}

QJsonObject bundledCatalogDocument(QString* errorMessage) {
    initializeEquipmentCatalogResource();
    QFile resource{QStringLiteral(":/aimora/catalog/equipment_catalog.json")};
    if(!resource.open(QIODevice::ReadOnly)) {
        setError(errorMessage, QStringLiteral("Bundled equipment catalog is unavailable."));
        return {};
    }
    QJsonParseError parseError;
    const QJsonDocument document =
        QJsonDocument::fromJson(resource.readAll(), &parseError);
    if(parseError.error != QJsonParseError::NoError || !document.isObject()) {
        setError(errorMessage, QStringLiteral("Bundled equipment catalog is malformed."));
        return {};
    }
    return document.object();
}

struct CatalogLibraryWidget::State {
    std::optional<CatalogDocument> document;
    CatalogEntryModel* sourceModel{nullptr};
    std::optional<QJsonObject> placement;
    QString placementQuery;
    CatalogFilterModel* filterModel{nullptr};
    QLineEdit* search{nullptr};
    QComboBox* scope{nullptr};
    QComboBox* category{nullptr};
    QCheckBox* availableOnly{nullptr};
    QListView* entries{nullptr};
    QLabel* details{nullptr};
    QLabel* status{nullptr};
    QPushButton* place{nullptr};
};

CatalogLibraryWidget::CatalogLibraryWidget(QWidget* parent)
    : QWidget{parent},
      state_{std::make_unique<State>()} {
    setObjectName(QStringLiteral("aimora.catalog.library"));
    setAccessibleName(tr("Equipment library"));

    auto* layout = new QVBoxLayout{this};
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    state_->search = new QLineEdit{this};
    state_->search->setObjectName(QStringLiteral("aimora.catalog.search"));
    state_->search->setPlaceholderText(tr("Search equipment, assemblies, or IDs"));
    state_->search->setClearButtonEnabled(true);
    state_->search->setAccessibleName(tr("Search equipment library"));
    layout->addWidget(state_->search);

    auto* filters = new QHBoxLayout;
    state_->scope = new QComboBox{this};
    state_->scope->setObjectName(QStringLiteral("aimora.catalog.scope"));
    state_->scope->setAccessibleName(tr("Collection scope"));
    state_->category = new QComboBox{this};
    state_->category->setObjectName(QStringLiteral("aimora.catalog.category"));
    state_->category->setAccessibleName(tr("Equipment category"));
    filters->addWidget(state_->scope);
    filters->addWidget(state_->category);
    layout->addLayout(filters);

    state_->sourceModel = new CatalogEntryModel{this};
    state_->filterModel = new CatalogFilterModel{this};
    state_->filterModel->setSourceModel(state_->sourceModel);
    state_->filterModel->setSortCaseSensitivity(Qt::CaseInsensitive);
    state_->filterModel->setSortRole(GroupRole);
    state_->filterModel->sort(0);
    state_->availableOnly = new QCheckBox{tr("Available to place here"), this};
    state_->availableOnly->setEnabled(false);
    layout->addWidget(state_->availableOnly);
    connect(state_->availableOnly, &QCheckBox::toggled, this, [this](bool checked) {
        state_->filterModel->setAvailableOnly(checked);
        updateStatus();
    });

    state_->status = new QLabel{this};
    state_->status->setObjectName(QStringLiteral("aimora.catalog.status"));
    state_->status->setTextFormat(Qt::PlainText);
    state_->status->setWordWrap(true);
    layout->addWidget(state_->status);

    state_->entries = new QListView{this};
    state_->entries->setObjectName(QStringLiteral("aimora.catalog.entries"));
    state_->entries->setModel(state_->filterModel);
    state_->entries->setMinimumHeight(7 * fontMetrics().height());
    state_->entries->setIconSize(QSize{42, 30});
    state_->entries->setSelectionMode(QAbstractItemView::SingleSelection);
    state_->entries->setDragEnabled(true);
    state_->entries->setDragDropMode(QAbstractItemView::DragOnly);
    state_->entries->setAccessibleName(tr("Equipment and reusable assemblies"));
    layout->addWidget(state_->entries, 1);

    state_->details = new QLabel{this};
    state_->details->setObjectName(QStringLiteral("aimora.catalog.details"));
    state_->details->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    state_->details->setTextFormat(Qt::PlainText);
    state_->details->setWordWrap(true);
    state_->details->setTextInteractionFlags(Qt::TextSelectableByKeyboard);
    state_->details->setAccessibleName(tr("Selected catalog entry details"));
    auto* description = new QScrollArea{this};
    description->setFrameShape(QFrame::NoFrame);
    description->setWidgetResizable(true);
    description->setMinimumHeight(4 * fontMetrics().lineSpacing());
    description->setMaximumHeight(7 * fontMetrics().lineSpacing());
    description->setWidget(state_->details);
    layout->addWidget(description);

    state_->place = new QPushButton{tr("Place in drawing"), this};
    state_->place->setObjectName(QStringLiteral("aimora.catalog.place"));
    state_->place->setEnabled(false);
    state_->place->setAccessibleDescription(
        tr("Requests placement using the selected stable Julia catalog ID.")
    );
    layout->addWidget(state_->place);

    connect(state_->search, &QLineEdit::textChanged, this, [this](const QString& text) {
        state_->filterModel->setSearch(text);
        state_->entries->setCurrentIndex(state_->filterModel->index(0, 0));
        state_->entries->scrollToTop();
        updateStatus();
    });
    connect(
        state_->scope,
        &QComboBox::currentIndexChanged,
        this,
        [this](int) {
            state_->filterModel->setScope(state_->scope->currentData().toString());
            updateStatus();
        }
    );
    connect(
        state_->category,
        &QComboBox::currentIndexChanged,
        this,
        [this](int) {
            state_->filterModel->setCategory(
                state_->category->currentData().toString()
            );
            updateStatus();
        }
    );
    connect(
        state_->entries->selectionModel(),
        &QItemSelectionModel::currentChanged,
        this,
        [this](const QModelIndex&, const QModelIndex&) {
            updateSelection();
        }
    );
    connect(
        state_->entries,
        &QListView::doubleClicked,
        this,
        [this](const QModelIndex&) {
            requestSelectedPlacement();
        }
    );
    connect(state_->place, &QPushButton::clicked, this, [this]() {
        requestSelectedPlacement();
    });

    QString error;
    const QJsonObject bundled = bundledCatalogDocument(&error);
    if(bundled.isEmpty() || !setDocument(bundled)) {
        state_->status->setText(
            error.isEmpty() ? tr("Equipment catalog could not be loaded.") : error
        );
    }
}

CatalogLibraryWidget::~CatalogLibraryWidget() = default;

bool CatalogLibraryWidget::setDocument(const QJsonObject& object) {
    QString error;
    const auto document = CatalogDocument::fromJson(object, &error);
    if(!document.has_value()) {
        state_->document.reset();
        state_->sourceModel->clear();
        state_->details->clear();
        state_->place->setEnabled(false);
        state_->status->setText(error);
        return false;
    }
    state_->document = *document;
    state_->sourceModel->setEntries(document->entries);
    {
        const QSignalBlocker blocker{state_->scope};
        state_->scope->clear();
        state_->scope->addItem(tr("All collections"), QString{});
        for(const CatalogCollection& collection : document->collections) {
            state_->scope->addItem(
                tr("%1 (%2)").arg(collection.scope).arg(collection.count),
                collection.scope
            );
        }
    }
    {
        const QSignalBlocker blocker{state_->category};
        state_->category->clear();
        state_->category->addItem(tr("All categories"), QString{});
        QSet<QString> categories;
        for(const CatalogEntry& entry : document->entries) {
            categories.insert(entry.category);
        }
        QStringList orderedCategories = categories.values();
        orderedCategories.sort(Qt::CaseInsensitive);
        for(const QString& category : orderedCategories) {
            state_->category->addItem(category, category);
        }
    }
    state_->filterModel->setScope({});
    state_->filterModel->setCategory({});
    state_->filterModel->setSearch(state_->search->text());
    updateSelection();
    updateStatus();
    return true;
}

qsizetype CatalogLibraryWidget::entryCount() const noexcept {
    return state_->document.has_value() ? state_->document->entries.size() : 0;
}

QStringList CatalogLibraryWidget::visibleEntryIds() const {
    QStringList result;
    result.reserve(state_->filterModel->rowCount());
    for(int row = 0; row < state_->filterModel->rowCount(); ++row) {
        result.push_back(
            state_->filterModel->index(row, 0).data(IdRole).toString()
        );
    }
    return result;
}

QString CatalogLibraryWidget::selectedEntryId() const {
    return state_->entries->currentIndex().data(IdRole).toString();
}

QString CatalogLibraryWidget::statusMessage() const {
    return state_->status->text();
}

void CatalogLibraryWidget::setSearchQuery(const QString& query) {
    if (query.isEmpty())
        state_->availableOnly->setChecked(false);
    state_->search->setText(query);
}

void CatalogLibraryWidget::setScopeFilter(const QString& scope) {
    const int index = state_->scope->findData(scope);
    if(index >= 0) {
        state_->scope->setCurrentIndex(index);
    }
}

void CatalogLibraryWidget::setCategoryFilter(const QString& category) {
    const int index = state_->category->findData(category);
    if(index >= 0) {
        state_->category->setCurrentIndex(index);
    }
}

bool CatalogLibraryWidget::selectEntry(const QString& catalogId) {
    for(int row = 0; row < state_->filterModel->rowCount(); ++row) {
        const QModelIndex index = state_->filterModel->index(row, 0);
        if(index.data(IdRole).toString() == catalogId) {
            state_->entries->setCurrentIndex(index);
            state_->entries->scrollTo(index);
            return true;
        }
    }
    return false;
}

void CatalogLibraryWidget::setPlacementContext(const QJsonObject& equipment) {
    if (auto* popup = findChild<QFrame*>(QStringLiteral("aimora.catalog.quick")))
        popup->close();
    state_->placement = equipment;
    state_->availableOnly->setEnabled(!equipment.isEmpty());
    if (equipment.isEmpty())
        state_->availableOnly->setChecked(false);
    for (int row = 0; row < state_->sourceModel->rowCount(); ++row) {
        QStandardItem* item = state_->sourceModel->item(row);
        const QJsonObject entry = equipment.value(item->data(IdRole).toString()).toObject();
        const bool available = entry.value(QStringLiteral("available")).toBool();
        const QColor color = palette().color(available ? QPalette::Active : QPalette::Disabled,
            QPalette::Text);
        QStringList terms;
        for (const auto& model : entry.value(QStringLiteral("models")).toArray()) {
            const auto variant = model.toObject();
            terms.append(variant.value(QStringLiteral("label")).toString());
            for (const auto& alias : variant.value(QStringLiteral("aliases")).toArray())
                terms.append(alias.toString());
        }
        item->setData(terms, ModelSearchRole);
        item->setData(available, PlacementAvailableRole);
        item->setDragEnabled(available);
        const auto& definition = state_->document->entries.at(row);
        const auto category = definition.category;
        const auto availability = available ? tr("Place") : tr("View only");
        item->setText(QStringLiteral("%1\n%2 · %3").arg(definition.label, category, availability));
        item->setData(
            QStringLiteral("%1 %2 %3").arg(available ? 0 : 1).arg(category, definition.label),
            GroupRole);
        item->setIcon(symbolPreview(entry, color));
        item->setToolTip(entry.value(QStringLiteral("reason")).toString());
    }
    updateSelection();
    updateStatus();
}

void CatalogLibraryWidget::updateSelection() {
    const QString id = selectedEntryId();
    if(!state_->document.has_value()) {
        state_->details->setText(tr("Select equipment or a reusable assembly."));
        state_->place->setEnabled(false);
        return;
    }
    const auto found = std::find_if(
        state_->document->entries.cbegin(),
        state_->document->entries.cend(),
        [&id](const CatalogEntry& entry) {
            return entry.id == id;
        }
    );
    if(found == state_->document->entries.cend()) {
        state_->details->setText(tr("Select equipment or a reusable assembly."));
        state_->place->setEnabled(false);
        return;
    }
    const QString itemKind = found->kind == QStringLiteral("assembly")
        ? tr("Reusable assembly, %1 members").arg(found->memberCount)
        : tr("Equipment, designator %1").arg(found->designatorPrefix);
    state_->details->setText(
        tr("%1\n%2\n%3\nParts lines: %4")
            .arg(found->label, itemKind, found->description)
            .arg(found->parts.size())
    );
    const QJsonObject placement = state_->placement.has_value()
        ? state_->placement->value(found->id).toObject() : QJsonObject{};
    const bool available = !state_->placement.has_value() ||
        placement.value(QStringLiteral("available")).toBool();
    if (!available) {
        const QString reason = placement.value(QStringLiteral("reason")).toString();
        state_->details->setText((reason.isEmpty()
                                      ? tr("Open a compatible circuit drawing to place equipment.")
                                      : reason) +
                                 QLatin1Char('\n') + state_->details->text());
    }
    state_->place->setEnabled(available);
}

void CatalogLibraryWidget::updateStatus() {
    const int count = state_->filterModel->rowCount();
    if (state_->availableOnly->isChecked() && count == 0) {
        state_->status->setText(tr("No matches. Clear the placement filter to see all models."));
        return;
    }
    if (count > 0 && state_->placement.has_value()) {
        bool viewOnly = true;
        QString reason;
        for (int row = 0; row < count; ++row) {
            const auto index = state_->filterModel->index(row, 0);
            if (index.data(PlacementAvailableRole).toBool()) {
                viewOnly = false;
                break;
            }
            const auto detail = index.data(Qt::ToolTipRole).toString();
            if (row == 0) {
                reason = detail;
            } else if (reason != detail) {
                reason.clear();
            }
        }
        if (viewOnly) {
            if (reason.isEmpty()) {
                reason = tr("These models cannot be placed in this drawing.");
            }
            state_->status->setText(
                tr("View only (%1). %2 Select a result for details.").arg(count).arg(reason));
            return;
        }
    }
    state_->status->setText(
        tr("%1 of %2 entries").arg(state_->filterModel->rowCount()).arg(entryCount()));
}

QPointF previewPinOffset(const QJsonObject& placement) {
    const auto bounds = placement.value(QStringLiteral("bounds")).toArray();
    const auto points = placement.value(QStringLiteral("terminal_points")).toArray();
    const auto roles = placement.value(QStringLiteral("terminals")).toArray();
    const auto role = placement.value(QStringLiteral("snap_role"));
    if (bounds.size() != 4 || points.size() != roles.size() || !role.isString())
        return {};
    const QRectF extent{QPointF{bounds.at(0).toDouble(), bounds.at(2).toDouble()},
                        QPointF{bounds.at(1).toDouble(), bounds.at(3).toDouble()}};
    if (extent.isEmpty())
        return {};
    for (qsizetype i = 0; i < roles.size(); ++i) {
        if (roles.at(i) != role)
            continue;
        const auto xy = points.at(i).toArray();
        if (xy.size() != 2 || !xy.at(0).isDouble() || !xy.at(1).isDouble())
            return {};
        const QPointF point{xy.at(0).toDouble(), xy.at(1).toDouble()};
        if (extent.contains(point))
            return (point - extent.center()) * previewScale(extent);
    }
    return {};
}

QIcon CatalogLibraryWidget::placementIcon(const QString& catalogId) const {
    for (int row = 0; row < state_->sourceModel->rowCount(); ++row) {
        const auto* item = state_->sourceModel->item(row);
        if (item->data(IdRole).toString() == catalogId)
            return item->icon();
    }
    return {};
}

QJsonArray CatalogLibraryWidget::placementModels(const QString& catalogId) const {
    if (!state_->placement)
        return {};
    return state_->placement->value(catalogId).toObject().value(QStringLiteral("models")).toArray();
}

QString CatalogLibraryWidget::placementQuery() const {
    return state_->placementQuery;
}

QIcon CatalogLibraryWidget::modelPreview(const QJsonObject& model) const {
    return symbolPreview(model, palette().color(QPalette::Text));
}

namespace {
class InsertPopup final : public QFrame {
  public:
    using QFrame::QFrame;
    std::function<void()> dismiss;
    void hideEvent(QHideEvent* event) override {
        QFrame::hideEvent(event);
        if (dismiss)
            dismiss();
    }
};
class InsertSearch final : public QLineEdit {
  public:
    using QLineEdit::QLineEdit;
    void keyPressEvent(QKeyEvent* event) override {
        if (event->isAutoRepeat() &&
            (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
            event->accept();
            return;
        }
        QLineEdit::keyPressEvent(event);
    }
};
} // namespace

void CatalogLibraryWidget::showQuickInsert(const QPoint& globalPosition,
                                           const QString& seed,
                                           const QStringList& commands) {
    auto* popup = new InsertPopup(this, Qt::Popup);
    popup->setAttribute(Qt::WA_NoMouseReplay);
    popup->dismiss = [this] { emit quickInsertClosed(); };
    popup->setObjectName(QStringLiteral("aimora.catalog.quick"));
    popup->setAttribute(Qt::WA_DeleteOnClose);
    popup->setFrameShape(QFrame::StyledPanel);
    auto* layout = new QVBoxLayout(popup);
    auto* search = new InsertSearch(popup);
    search->setObjectName(QStringLiteral("aimora.catalog.quick.search"));
    search->setAccessibleName(tr("Quick insert equipment"));
    search->setPlaceholderText(tr("Add Equipment · type a name or alias"));
    auto* results = new QListView(popup);
    results->setObjectName(QStringLiteral("aimora.catalog.quick.results"));
    results->setAccessibleName(tr("Matching equipment"));
    results->setFocusPolicy(Qt::NoFocus);
    results->setIconSize(QSize(42, 30));
    auto* model = new CatalogFilterModel(popup);
    model->setSourceModel(state_->sourceModel);
    model->setSortRole(GroupRole);
    model->sort(0);
    results->setModel(model);
    auto* hint = new QLabel(popup);
    hint->setObjectName(QStringLiteral("aimora.catalog.quick.hint"));
    hint->setTextFormat(Qt::PlainText);
    hint->setWordWrap(true);
    layout->addWidget(search);
    layout->addWidget(results);
    auto* models = new QComboBox(popup);
    models->setObjectName(QStringLiteral("aimora.catalog.quick.model"));
    models->setAccessibleName(tr("Equipment model and terminal count"));
    models->setIconSize(QSize(42, 30));
    models->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    layout->addWidget(models);
    layout->addWidget(hint);
    const auto isCommand = [search, commands] {
        return commands.contains(search->text().trimmed(), Qt::CaseInsensitive);
    };
    const auto detailed = [models] {
        return models->currentIndex() > 0 ? models->currentData().toJsonObject() : QJsonObject{};
    };
    const auto explain = [this, results, model, hint, isCommand, detailed] {
        const auto current = results->currentIndex();
        const auto id = current.data(IdRole).toString();
        const bool available = current.data(PlacementAvailableRole).toBool();
        const auto variant = detailed();
        const auto preview = variant.isEmpty() ? placementIcon(id) : modelPreview(variant);
        const auto details = variant.isEmpty() && state_->placement
                                 ? state_->placement->value(id).toObject()
                                 : variant;
        model->showVariant(current, available ? preview : QIcon{});
        emit quickPreviewChanged(available && !isCommand() ? preview : QIcon{},
                                 previewPinOffset(details));
        if (isCommand())
            hint->setText(tr("Enter to run the drawing command · Esc to cancel"));
        else if (!current.isValid())
            hint->setText(tr("No matches. Try breaker, cable or load."));
        else if (!available) {
            const auto reason = current.data(Qt::ToolTipRole).toString();
            hint->setText(reason.isEmpty() ? tr("View only. Choose a result marked Place.")
                                           : reason);
        } else
            hint->setText(
                variant.value(QStringLiteral("required")).toArray().isEmpty()
                    ? tr("Enter or click to place · Shift+Enter to repeat · Esc to cancel")
                    : tr("Enter to set required inputs for this model"));
    };
    const auto populate = [this, models, results, search, explain] {
        const QSignalBlocker blocker(models);
        models->clear();
        const auto current = results->currentIndex();
        const auto variants = placementModels(current.data(IdRole).toString());
        const auto term = search->text().simplified().toLower();
        int match = 0;
        for (const auto& value : variants) {
            const auto variant = value.toObject();
            const auto label = variant.value(QStringLiteral("label")).toString();
            const auto count = variant.value(QStringLiteral("terminals")).toArray().size();
            const auto caption = count == 1 ? tr("%1 · 1 terminal").arg(label)
                                            : tr("%1 · %2 terminals").arg(label).arg(count);
            if (!term.isEmpty() &&
                (label.toLower() == term ||
                 variant.value(QStringLiteral("aliases")).toArray().contains(term)))
                match = models->count();
            models->addItem(modelPreview(variant), caption, variant);
        }
        models->setCurrentIndex(match);
        models->setVisible(variants.size() > 1 && current.data(PlacementAvailableRole).toBool());
        explain();
    };
    connect(models, &QComboBox::currentIndexChanged, popup, explain);
    connect(models, &QComboBox::activated, search, [search] { search->setFocus(); });
    connect(results->selectionModel(), &QItemSelectionModel::currentChanged, popup, populate);
    const auto filter = [results, model, populate](const QString& text) {
        model->setSearch(text);
        results->setCurrentIndex(model->index(0, 0));
        populate();
    };
    connect(search, &QLineEdit::textChanged, popup, filter);
    search->setText(seed);
    filter(seed);
    const auto navigate = [search, results, model](Qt::Key key, int step) {
        auto* shortcut = new QShortcut(QKeySequence(key), search, [results, model, step] {
            if (model->rowCount() > 0) {
                const int row =
                    std::clamp(results->currentIndex().row() + step, 0, model->rowCount() - 1);
                results->setCurrentIndex(model->index(row, 0));
            }
        });
        shortcut->setContext(Qt::WidgetShortcut);
    };
    navigate(Qt::Key_Up, -1);
    navigate(Qt::Key_Down, 1);
    auto* cancel = new QShortcut(QKeySequence(Qt::Key_Escape), popup);
    connect(cancel, &QShortcut::activated, popup, &QWidget::close);
    const auto choose = [this, popup, results, detailed](const QModelIndex& index) {
        if (!popup->isVisible() || !index.data(PlacementAvailableRole).toBool())
            return;
        const QString id = index.data(IdRole).toString();
        const bool assembly = index.data(KindRole).toString() == QStringLiteral("assembly");
        results->setCurrentIndex(index);
        const auto modelVariant = detailed();
        state_->placementQuery = modelVariant.isEmpty()
                                     ? QString{}
                                     : modelVariant.value(QStringLiteral("label")).toString();
        const bool needsInputs =
            !modelVariant.value(QStringLiteral("required")).toArray().isEmpty();
        popup->close();
        if (needsInputs)
            emit placementRequested(id, assembly);
        else
            emit quickPlacementRequested(id, assembly, modelVariant);
    };
    connect(search,
            &QLineEdit::returnPressed,
            popup,
            [this, popup, results, search, choose, isCommand] {
                if (isCommand()) {
                    const auto text = search->text();
                    popup->close();
                    emit canvasCommandRequested(text);
                } else
                    choose(results->currentIndex());
            });
    connect(results, &QListView::clicked, popup, choose);
    const auto area = screen()->availableGeometry();
    popup->resize(QSize(360, 312).boundedTo(area.size()));
    const int gap = 42;
    const int x = globalPosition.x() + gap + popup->width() <= area.right() + 1
                      ? globalPosition.x() + gap
                      : globalPosition.x() - gap - popup->width();
    popup->move(
        std::clamp(x, area.left(), area.right() + 1 - popup->width()),
        std::clamp(globalPosition.y() - 48, area.top(), area.bottom() + 1 - popup->height()));
    popup->show();
    search->setFocus(Qt::PopupFocusReason);
    search->deselect();
    search->setCursorPosition(static_cast<int>(seed.size()));
}

bool CatalogLibraryWidget::previewDroppedModel(const QString& catalogId) {
    if (placementModels(catalogId).isEmpty())
        return false;
    state_->placementQuery = state_->search->text();
    emit placementRequested(catalogId, false);
    return true;
}

void CatalogLibraryWidget::requestSelectedPlacement() {
    const QModelIndex index = state_->entries->currentIndex();
    if(!index.isValid() || !state_->place->isEnabled()) {
        return;
    }
    state_->placementQuery = state_->search->text();
    emit placementRequested(
        index.data(IdRole).toString(),
        index.data(KindRole).toString() == QStringLiteral("assembly")
    );
}

} // namespace aimora::studio::catalog
