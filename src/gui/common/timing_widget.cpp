// SPDX-License-Identifier: BSD-2-Clause
#include "timing_widget.h"

#include <QFileInfo>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPalette>
#include <QTabWidget>
#include <QTextEdit>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {
constexpr int NumericRole = Qt::UserRole;
constexpr int SignalsRole = Qt::UserRole + 1;
constexpr int PinsRole = Qt::UserRole + 2;

class TimingItem : public QTreeWidgetItem {
public:
    explicit TimingItem(QTreeWidget *tree, const QStringList &columns)
        : QTreeWidgetItem(tree, columns) {}

    bool operator<(const QTreeWidgetItem &other) const override {
        const int column = treeWidget()->sortColumn();
        const QVariant a = data(column, NumericRole);
        const QVariant b = other.data(column, NumericRole);
        if (a.isValid() || b.isValid()) {
            if (!a.isValid() || !b.isValid()) {
                // Unknown values stay at the bottom in either sort direction.
                const bool ascending = treeWidget()->header()->sortIndicatorOrder() == Qt::AscendingOrder;
                return ascending ? a.isValid() : !a.isValid();
            }
            return a.toDouble() < b.toDouble();
        }
        return text(column).localeAwareCompare(other.text(column)) < 0;
    }
};

QString displayedText(const QString &text) {
    return text.isEmpty() ? QString::fromUtf8("—") : text;
}

void value(QTreeWidgetItem *item, int column, const TimingValue &number) {
    item->setText(column, number.display());
    item->setTextAlignment(column, Qt::AlignRight | Qt::AlignVCenter);
    if (number.known) item->setData(column, NumericRole, number.number);
    item->setToolTip(column, number.known ? number.text : QObject::tr("Not reported or no applicable path"));
}

void selection(QTreeWidgetItem *item, QStringList names, QStringList pins = {}) {
    names.removeAll(QString());
    names.removeDuplicates();
    pins.removeAll(QString());
    pins.removeDuplicates();
    item->setData(0, SignalsRole, names);
    item->setData(0, PinsRole, pins);
}
}

TimingWidget::TimingWidget(QWidget *parent) : QWidget(parent) {
    setObjectName(QStringLiteral("TimingWidget"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 14, 16, 12);
    layout->setSpacing(10);

    auto *summary = new QHBoxLayout;
    summary->setSpacing(28);
    auto metric = [this, summary](const QString &title, const QString &name) {
        auto *column = new QVBoxLayout;
        column->setSpacing(3);
        auto *caption = new QLabel(title, this);
        QFont small = caption->font(); small.setPointSizeF(small.pointSizeF() * 0.9);
        caption->setFont(small);
        QPalette palette = caption->palette(); palette.setColor(QPalette::WindowText, palette.color(QPalette::PlaceholderText));
        caption->setPalette(palette);
        auto *label = new QLabel(this);
        label->setObjectName(name);
        label->setTextFormat(Qt::PlainText);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        QFont prominent = label->font(); prominent.setBold(true);
        label->setFont(prominent);
        column->addWidget(caption); column->addWidget(label);
        summary->addLayout(column);
        return label;
    };
    device_ = metric(tr("DEVICE"), QStringLiteral("TimingDevice"));
    grade_ = metric(tr("SPEED GRADE"), QStringLiteral("TimingGrade"));
    basis_ = metric(tr("TIME BASIS"), QStringLiteral("TimingBasis"));
    summary->addStretch();
    layout->addLayout(summary);
    source_ = new QLabel(this);
    source_->setObjectName(QStringLiteral("TimingSource"));
    source_->setTextFormat(Qt::PlainText);
    source_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(source_);

    filter_ = new QLineEdit(this);
    filter_->setObjectName(QStringLiteral("TimingFilter"));
    filter_->setPlaceholderText(tr("Filter by signal, pin or path type…"));
    filter_->setClearButtonEnabled(true);
    filter_->setAccessibleName(tr("Filter timing paths"));
    layout->addWidget(filter_);

    tables_ = new QTabWidget(this);
    tables_->setObjectName(QStringLiteral("TimingTables"));
    tables_->setDocumentMode(true);
    paths_ = makeTable(QStringLiteral("TimingPaths"),
        {tr("Path"), tr("From"), tr("To"), tr("Pin"), tr("Minimum"), tr("Delay"), tr("Details")});
    registers_ = makeTable(QStringLiteral("TimingRegisters"),
        {tr("Register"), tr("MC"), tr("Type"), tr("Clock"), tr("Clock kind"), tr("Data / enable"),
         tr("Setup (ns)"), tr("Hold (ns)"), tr("CE setup (ns)"), tr("CE hold (ns)")});
    clocks_ = makeTable(QStringLiteral("TimingClocks"),
        {tr("Clock"), tr("Kind"), tr("Register path (ns)"), tr("Minimum period (ns)"), tr("Maximum (MHz)"), tr("Details")});
    tables_->addTab(paths_, tr("Propagation"));
    tables_->addTab(registers_, tr("Setup / Hold"));
    tables_->addTab(clocks_, tr("Clock limits"));
    layout->addWidget(tables_, 1);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("TimingStatus"));
    status_->setWordWrap(true);
    status_->setTextFormat(Qt::PlainText);
    layout->addWidget(status_);
    auto *disclosure = new QToolButton(this);
    disclosure->setObjectName(QStringLiteral("TimingDetailsToggle"));
    disclosure->setText(tr("Model conditions and report notes"));
    disclosure->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    disclosure->setArrowType(Qt::RightArrow);
    disclosure->setCheckable(true);
    layout->addWidget(disclosure, 0, Qt::AlignLeft);
    notes_ = new QTextEdit(this);
    notes_->setObjectName(QStringLiteral("TimingNotes"));
    notes_->setReadOnly(true);
    notes_->setMaximumHeight(180);
    notes_->setVisible(false);
    layout->addWidget(notes_);
    connect(disclosure, &QToolButton::toggled, this, [this, disclosure](bool on) {
        disclosure->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        notes_->setVisible(on);
    });
    connect(filter_, &QLineEdit::textChanged, this, &TimingWidget::filterRows);
    clear();
}

QTreeWidget *TimingWidget::makeTable(const QString &name, const QStringList &headers) {
    auto *table = new QTreeWidget(this);
    table->setObjectName(name);
    table->setHeaderLabels(headers);
    table->setRootIsDecorated(false);
    table->setUniformRowHeights(true);
    table->setAlternatingRowColors(true);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSortingEnabled(true);
    table->setAllColumnsShowFocus(true);
    table->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->header()->setStretchLastSection(true);
    connect(table, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem *item) { selectRow(item); });
    return table;
}

void TimingWidget::setReport(const TimingReport &report) {
    report_ = report;
    for (auto *table : {paths_, registers_, clocks_}) {
        table->setSortingEnabled(false);
        table->clear();
    }
    const bool physical = report.format == TimingReport::Format::Atf150x || report.format == TimingReport::Format::Xc9500xl;
    paths_->setColumnHidden(4, physical);
    paths_->headerItem()->setText(4, tr("Minimum (%1)").arg(report.units));
    paths_->headerItem()->setText(5, physical ? tr("Delay (ns)") : tr("Maximum (%1)").arg(report.units));
    for (const auto &path : report.paths) {
        auto *item = new TimingItem(paths_, {path.kind, displayedText(path.from), displayedText(path.to), displayedText(path.pin),
                                             {}, {}, path.detail});
        value(item, 4, path.minimum); value(item, 5, path.maximum);
        selection(item, {path.from, path.to}, {path.pin});
    }
    for (const auto &reg : report.registers) {
        auto *item = new TimingItem(registers_, {reg.name, reg.macrocell, reg.type, displayedText(reg.clock),
                                                 displayedText(reg.kind), displayedText(reg.data), {}, {}});
        value(item, 6, reg.setup); value(item, 7, reg.hold);
        value(item, 8, reg.ceSetup); value(item, 9, reg.ceHold);
        selection(item, {reg.data, reg.name, reg.clock});
    }
    for (const auto &clock : report.clocks) {
        auto *item = new TimingItem(clocks_, {clock.name, clock.kind, {}, {}, {}, clock.detail});
        value(item, 2, clock.pathDelay); value(item, 3, clock.minPeriod); value(item, 4, clock.frequency);
        selection(item, {clock.name, clock.from, clock.to});
    }
    for (auto *table : {paths_, registers_, clocks_}) table->setSortingEnabled(true);
    paths_->sortItems(5, Qt::DescendingOrder);
    registers_->sortItems(6, Qt::DescendingOrder);
    clocks_->sortItems(4, Qt::AscendingOrder);
    tables_->setTabText(0, (physical ? tr("Propagation (%1)") : tr("Paths (%1)")).arg(report.paths.size()));
    tables_->setTabText(1, tr("Setup / Hold (%1)").arg(report.registers.size()));
    tables_->setTabText(2, tr("Clock limits (%1)").arg(report.clocks.size()));
    tables_->setTabEnabled(1, physical);
    tables_->setTabEnabled(2, physical);
    if (!physical) tables_->setCurrentIndex(0);
    notes_->setPlainText((report.conditions + report.notes).join(QLatin1Char('\n')));
    updateMetadata();
    if (!report.recognized()) status_->setText(report.notes.join(QLatin1Char('\n')));
    else if (report.unavailable) status_->setText(tr("Timing data is unavailable for this report. See the model notes."));
    else if (!report.hasRows()) status_->setText(tr("The report contains no timing paths."));
    else if (!physical) status_->setText(tr("Structural path counts. Select a row to locate its signal; values are not nanoseconds."));
    else status_->setText(tr("Worst-case model estimates. Select a path to locate its signals. — means no reported value; + and ~ qualify an estimate."));
    filterRows();
    emit pathSelected({}, {});
}

bool TimingWidget::loadReport(const QString &path, QString *error) {
    QString message;
    const auto parsed = TimingReport::load(path, &message);
    if (error) *error = message;
    if (!message.isEmpty()) { clear(message); return false; }
    setReport(parsed);
    return parsed.recognized();
}

void TimingWidget::setDeviceContext(const QString &device) {
    deviceContext_ = device;
    updateMetadata();
}

void TimingWidget::updateMetadata() {
    QString name = report_.device.isEmpty() ? deviceContext_ : report_.device;
    device_->setText(name.isEmpty() ? tr("Not recorded") : name);
    device_->setToolTip(deviceContext_.isEmpty() ? name : tr("Selected device: %1").arg(deviceContext_));
    grade_->setText(report_.speedGrade.isEmpty() ? tr("Not recorded") : report_.speedGrade);
    basis_->setText(report_.units.isEmpty() ? tr("Not available") : report_.units);
    source_->setText(report_.sourcePath.isEmpty() ? tr("Build a design with timing reports enabled.") :
                    tr("Report: %1").arg(QFileInfo(report_.sourcePath).fileName()));
    source_->setToolTip(report_.sourcePath);
}

void TimingWidget::clear(const QString &message) {
    TimingReport empty;
    empty.notes << (message.isEmpty() ? tr("Build a design with timing reports enabled to inspect its timing.") : message);
    setReport(empty);
}

void TimingWidget::filterRows() {
    const QString needle = filter_->text().trimmed();
    for (auto *table : {paths_, registers_, clocks_}) {
        for (int i = 0; i < table->topLevelItemCount(); ++i) {
            auto *item = table->topLevelItem(i);
            bool visible = needle.isEmpty();
            for (int c = 0; !visible && c < table->columnCount(); ++c)
                visible = item->text(c).contains(needle, Qt::CaseInsensitive);
            item->setHidden(!visible);
        }
    }
}

void TimingWidget::selectRow(QTreeWidgetItem *item) {
    if (!item) return;
    emit pathSelected(item->data(0, SignalsRole).toStringList(), item->data(0, PinsRole).toStringList());
}
