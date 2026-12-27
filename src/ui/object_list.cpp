#include "ui/object_list.h"

#include <QAbstractTableModel>
#include <QCache>
#include <QComboBox>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QTableView>
#include <algorithm>
#include <cmath>

#include "ui/icons.h"

namespace cs {
namespace {

constexpr int kMostSelected = 1000;

}  // namespace

class ObjectList::Model : public QAbstractTableModel {
public:
    using QAbstractTableModel::QAbstractTableModel;

    void set(std::shared_ptr<const std::vector<ObjectRow>> rows, std::shared_ptr<const AnnotationStore> store, std::vector<AnnotationPanel::Group> groups, const QString& attribute) {
        beginResetModel();
        rows_ = std::move(rows), store_ = std::move(store), groups_ = std::move(groups), attribute_ = attribute;
        names_.clear();
        endResetModel();
    }
    const std::vector<ObjectRow>& rows() const {
        static const std::vector<ObjectRow> none;
        return rows_ ? *rows_ : none;
    }

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : int(rows().size()); }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : attribute_.isEmpty() ? 2 : 3; }
    QVariant headerData(int section, Qt::Orientation o, int role) const override {
        if (o != Qt::Horizontal || role != Qt::DisplayRole) return {};
        return section == 0 ? ObjectList::tr("Object") : section == 1 ? ObjectList::tr("Group") : attribute_;
    }
    QVariant data(const QModelIndex& index, int role) const override {
        const auto& r = rows()[size_t(index.row())];
        if (index.column() == 0 && (role == Qt::DisplayRole || role == Qt::ToolTipRole)) return nameOf(r.id);
        if (index.column() == 1 && role == Qt::DisplayRole) return groups_[r.group].name;
        if (index.column() == 1 && role == Qt::DecorationRole) return swatch(groups_[r.group].color);
        if (index.column() == 2 && role == Qt::DisplayRole) return std::isnan(r.value) ? QString("–") : QLocale().toString(double(r.value), 'g', 6);
        if (index.column() == 2 && role == Qt::TextAlignmentRole) return int(Qt::AlignRight | Qt::AlignVCenter);
        return {};
    }

private:
    /// Read when a row is first shown.
    QString nameOf(int64_t id) const {
        if (const QString* known = names_.object(id)) return *known;
        QString name = QString::number(id);
        try {
            if (const auto o = store_->object(id); o && o->name && !o->name->empty()) name = QString("%1  (%2)").arg(QString::fromStdString(*o->name)).arg(id);
        } catch (const std::exception&) {
            return name;  // being written to; asked again when painted again
        }
        names_.insert(id, new QString(name));
        return name;
    }

    std::shared_ptr<const std::vector<ObjectRow>> rows_;
    std::shared_ptr<const AnnotationStore> store_;
    std::vector<AnnotationPanel::Group> groups_;
    QString attribute_;
    mutable QCache<int64_t, QString> names_{5000};
};

ObjectList::ObjectList(AnnotationPanel* panel, Editor* editor, Canvas* canvas)
    : panel_(panel), editor_(editor), canvas_(canvas), layer_(new QComboBox), group_(new QComboBox), attribute_(new QComboBox), test_(new QComboBox),
      value_(new QLineEdit), count_(new QLabel), refresh_(new QPushButton(tr("Refresh"))), table_(new QTableView), model_(new Model(this)) {
    layer_->setObjectName("listLayer"), group_->setObjectName("listGroup"), attribute_->setObjectName("listAttribute"), test_->setObjectName("listTest"), value_->setObjectName("listValue");
    table_->setObjectName("objects");
    worker_.setMaxThreadCount(1);
    for (auto* box : {layer_, group_, attribute_}) box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon), box->setMinimumContentsLength(8);
    test_->addItem(tr("any"), int(ObjectFilter::Test::None));
    test_->addItem("≥", int(ObjectFilter::Test::AtLeast));
    test_->addItem("≤", int(ObjectFilter::Test::AtMost));
    test_->addItem("=", int(ObjectFilter::Test::Equal));
    value_->setPlaceholderText(tr("value"));
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(6, 6, 6, 6);
    const auto label = [&](const QString& text, QWidget* of, int row) {
        auto* l = new QLabel(text);
        l->setBuddy(of);
        l->setForegroundRole(QPalette::PlaceholderText);
        grid->addWidget(l, row, 0);
    };
    label(tr("Layer"), layer_, 0), label(tr("Group"), group_, 1), label(tr("Attribute"), attribute_, 2);
    grid->addWidget(layer_, 0, 1, 1, 3), grid->addWidget(group_, 1, 1, 1, 3);
    grid->addWidget(attribute_, 2, 1), grid->addWidget(test_, 2, 2), grid->addWidget(value_, 2, 3);
    grid->setColumnStretch(1, 2), grid->setColumnStretch(3, 1);
    grid->addWidget(table_, 3, 0, 1, 4);
    auto *previous = new QPushButton(tr("Previous")), *next = new QPushButton(tr("Next"));
    previous->setToolTip(tr("Go to the previous object (Shift+F3)")), next->setToolTip(tr("Go to the next object (F3)"));
    auto* below = new QHBoxLayout;
    below->addWidget(count_, 1), below->addWidget(refresh_), below->addWidget(previous), below->addWidget(next);
    grid->addLayout(below, 4, 0, 1, 4);
    refresh_->setToolTip(tr("The objects have changed since they were listed"));
    refresh_->hide();

    table_->setModel(model_);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    table_->verticalHeader()->hide();
    table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table_->verticalHeader()->setDefaultSectionSize(table_->fontMetrics().height() + 8);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table_->setMinimumHeight(220);
    table_->horizontalHeader()->setSectionsClickable(true);
    table_->horizontalHeader()->setSortIndicatorShown(true);
    table_->horizontalHeader()->setSortIndicator(0, Qt::AscendingOrder);
    table_->horizontalHeader()->setHighlightSections(false);

    soon_.setSingleShot(true);
    connect(&soon_, &QTimer::timeout, this, &ObjectList::read);
    connect(editor_, &Editor::changed, this, &ObjectList::follow);
    connect(layer_, &QComboBox::activated, this, [this] { relist(), read(); });
    connect(group_, &QComboBox::activated, this, &ObjectList::read);
    connect(attribute_, &QComboBox::activated, this, &ObjectList::read);
    connect(test_, &QComboBox::activated, this, [this] {
        if (test_->currentIndex() > 0 && value_->text().trimmed().isEmpty()) value_->setFocus();
        else read();
    });
    connect(value_, &QLineEdit::editingFinished, this, [this] {
        if (value_->isModified()) value_->setModified(false), read();
    });
    connect(table_->horizontalHeader(), &QHeaderView::sortIndicatorChanged, this, &ObjectList::read);
    connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, &ObjectList::chosen);
    connect(refresh_, &QPushButton::clicked, this, &ObjectList::read);
    connect(previous, &QPushButton::clicked, this, [this] { step(-1); });
    connect(next, &QPushButton::clicked, this, [this] { step(1); });
    describe();
}

ObjectList::~ObjectList() {
    if (reading_) *reading_ = true;
    worker_.waitForDone();
}

int ObjectList::count() const { return model_->rowCount(); }

void ObjectList::showEvent(QShowEvent*) { follow(); }

ObjectList::State ObjectList::state() const {
    State s;
    if (const auto l = panel_->layer(layer_->currentIndex() < 0 ? -1 : layer_->currentData().toInt())) {
        s.layer = l->key, s.id = l->id, s.revision = l->editable ? editor_->revision(l->source) : 0;
        for (const auto& g : l->groups) s.groups.push_back(g.id);
    }
    return s;
}

/// The boxes as the layers are now, keeping what is chosen.
void ObjectList::relist() {
    const auto fill = [](QComboBox* box, const auto& add) {
        const QVariant was = box->currentData();
        box->clear();
        add();
        if (const int at = box->findData(was); at >= 0) box->setCurrentIndex(at);
        else if (box->count()) box->setCurrentIndex(0);
    };
    fill(layer_, [&] {
        for (const auto& l : panel_->layers()) layer_->addItem(panel_->stores().size() > 1 ? l.storeName + " / " + l.name : l.name, l.key);
    });
    const auto layer = panel_->layer(layer_->currentIndex() < 0 ? -1 : layer_->currentData().toInt());
    fill(group_, [&] {
        group_->addItem(tr("All groups"), -1);
        if (layer)
            for (const auto& g : layer->groups) group_->addItem(swatch(g.color), g.name, g.key);
    });
    fill(attribute_, [&] {
        attribute_->addItem(tr("none"), QString());
        if (!layer) return;
        try {
            for (const auto& a : panel_->storeOfLayer(layer->key)->attributes()) attribute_->addItem(QString::fromStdString(a), QString::fromStdString(a));
        } catch (const std::exception& e) {
            qWarning("%s", e.what());
        }
    });
}

void ObjectList::follow() {
    if (!isVisible()) return;
    const auto layers = panel_->layers();
    bool same = int(layers.size()) == layer_->count();
    for (int i = 0; same && i < layer_->count(); ++i) same = layer_->itemData(i).toInt() == layers[size_t(i)].key && layer_->itemText(i).endsWith(layers[size_t(i)].name);
    if (same && state() == read_) return;
    relist();
    // a long list is not read again after every edit
    if (state().layer != read_.layer || lastMs_ < 700) soon_.start(150);
    else refresh_->show(), describe();
}

void ObjectList::read() {
    soon_.stop();
    if (reading_) *reading_ = true, reading_.reset();
    refresh_->hide();
    read_ = state();
    const auto layer = panel_->layer(read_.layer);
    if (!layer) return filled(nullptr);
    ObjectFilter f;
    std::vector<AnnotationPanel::Group> groups;
    for (const auto& g : layer->groups)
        if (group_->currentIndex() <= 0 || group_->currentData().toInt() == g.key) f.groups.push_back(g.id), groups.push_back(g);
    f.attribute = attribute_->currentData().toString().toStdString();
    test_->setEnabled(!f.attribute.empty()), value_->setEnabled(!f.attribute.empty());
    if (!f.attribute.empty() && test_->currentIndex() > 0 && !value_->text().trimmed().isEmpty()) {
        bool ok = false;
        f.value = QLocale().toDouble(value_->text().trimmed(), &ok);
        if (!ok) f.value = value_->text().trimmed().toDouble(&ok);
        if (ok) f.test = ObjectFilter::Test(test_->currentData().toInt());
        else emit message(tr("“%1” is not a number").arg(value_->text()), true);
    }
    auto* header = table_->horizontalHeader();
    const auto order = header->sortIndicatorSection() == 2 && !f.attribute.empty() ? ObjectOrder::Value : header->sortIndicatorSection() == 1 ? ObjectOrder::Group : ObjectOrder::Id;
    const bool descending = header->sortIndicatorOrder() == Qt::DescendingOrder;
    const auto store = panel_->storeOfLayer(layer->key);
    const auto cancel = reading_ = std::make_shared<std::atomic<bool>>(false);
    describe();
    worker_.start([=, this] {
        QElapsedTimer clock;
        clock.start();
        std::shared_ptr<std::vector<ObjectRow>> rows;
        QString error;
        try {
            rows = std::make_shared<std::vector<ObjectRow>>(scanObjects(store->path(), f, cancel.get()));
            if (order != ObjectOrder::Id || descending) sortObjects(*rows, order, descending);
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        QMetaObject::invokeMethod(this, [=, this, ms = double(clock.nsecsElapsed()) / 1e6] {
            if (*cancel) return;
            reading_.reset();
            lastMs_ = ms;
            if (!rows) return emit message(tr("The objects cannot be listed: %1").arg(error), true);
            quiet_ = true;
            model_->set(rows, store, groups, QString::fromStdString(f.attribute));
            quiet_ = false;
            filled(rows);
        }, Qt::QueuedConnection);
    });
}

void ObjectList::filled(std::shared_ptr<const std::vector<ObjectRow>> rows) {
    if (!rows) {
        quiet_ = true;
        model_->set(nullptr, nullptr, {}, {});
        quiet_ = false;
        row_ = -1, object_ = -1;
        return describe();
    }
    // on with the review where it was
    const auto at = std::find_if(rows->begin(), rows->end(), [&](const ObjectRow& r) { return r.id == object_; });
    if (object_ >= 0 && at != rows->end()) {
        row_ = int(at - rows->begin());
        quiet_ = true;
        table_->selectRow(row_);
        quiet_ = false;
    } else {
        object_ = -1;
        row_ = std::min(row_, int(rows->size()));
    }
    describe();
}

void ObjectList::describe() {
    const QLocale locale;
    const int n = count();
    count_->setText(reading_ ? tr("Reading…") : row_ >= 0 && object_ >= 0 ? tr("%1 of %2").arg(locale.toString(row_ + 1), locale.toString(n)) : tr("%n object(s)", nullptr, n).replace(QString::number(n), locale.toString(n)));
}

void ObjectList::chosen() {
    if (quiet_) return;
    std::vector<ObjectRef> refs;
    const auto layer = panel_->layer(read_.layer);
    if (!layer) return;
    int row = -1;
    for (const auto& range : table_->selectionModel()->selection())
        for (int r = range.top(); r <= range.bottom() && int(refs.size()) < kMostSelected; ++r) refs.push_back({layer->source, model_->rows()[size_t(r)].id}), row = r;
    if (refs.empty()) return;
    if (int(refs.size()) == kMostSelected) emit message(tr("Only the first %1 are selected on the slide").arg(kMostSelected), false);
    if (const auto current = table_->currentIndex(); current.isValid()) row = current.row();
    row_ = row, object_ = model_->rows()[size_t(row)].id;
    editor_->selectAll(refs);
    describe();
    if (refs.size() == 1 && !editor_->selection().empty()) show(editor_->selection()[0]);
}

void ObjectList::step(int by) {
    const int n = count();
    if (n == 0) return;
    int to = row_ + by;
    if (object_ < 0) to = by > 0 ? std::max(row_, 0) : row_ - 1;  // what follows a removed object has its row now
    if (to < 0 || to >= n) return emit message(by > 0 ? tr("This was the last object") : tr("This was the first object"), false);
    table_->selectionModel()->setCurrentIndex(model_->index(to, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    table_->scrollTo(model_->index(to, 0));
}

void ObjectList::show(const Editor::Selected& object) {
    const auto box = object.info.geometry.bounds();
    const View v = canvas_->view();
    double scale = v.scale;
    if (const double side = std::max(box.x1 - box.x0, box.y1 - box.y0); side > 0) {
        const double window = std::min(v.width, v.height);
        // the zoom stays as it is while the object is of a good size
        if (side * scale > 0.7 * window) scale = 0.5 * window / side;
        else if (side * scale < 0.05 * window) scale = std::max(scale, std::min(2., 0.15 * window / side));
    } else {
        scale = std::max(scale, 0.5);
    }
    canvas_->setView((box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2, std::log2(scale));
}

}  // namespace cs
