// SPDX-License-Identifier: BSD-2-Clause
#include "TimedWaveformView.h"

#include <QAbstractScrollArea>
#include <QComboBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
constexpr int kRowHeight = 34;
constexpr int kRulerHeight = 36;
constexpr int kNamesWidth = 190;
constexpr int kScrollSteps = 1000000;

quint64 roundedTicks(long double value) {
    if (value <= 0) return 0;
    if (value >= static_cast<long double>(std::numeric_limits<quint64>::max()))
        return std::numeric_limits<quint64>::max();
    return static_cast<quint64>(std::floor(value + 0.5L));
}

quint64 addClamped(quint64 a, quint64 b) {
    return std::numeric_limits<quint64>::max() - a < b
               ? std::numeric_limits<quint64>::max() : a + b;
}

QColor accent(const QPalette &palette, bool alternate = false) {
    const bool dark = palette.color(QPalette::Base).lightness() < 128;
    return alternate ? (dark ? QColor(185, 164, 229) : QColor(112, 73, 163))
                     : (dark ? QColor(140, 208, 185) : QColor(31, 122, 96));
}

quint64 tickStep(quint64 span, int width) {
    const long double wanted = static_cast<long double>(span) / std::max(1, width / 125);
    const long double base = std::pow(10.0L, std::floor(std::log10(std::max(1.0L, wanted))));
    const long double scale = wanted / base;
    return std::max<quint64>(1, roundedTicks(base * (scale <= 1 ? 1 : scale <= 2 ? 2 : scale <= 5 ? 5 : 10)));
}
} // namespace

class TimedWaveformCanvas : public QAbstractScrollArea {
public:
    explicit TimedWaveformCanvas(TimedWaveformView *owner) : QAbstractScrollArea(owner), owner_(owner) {
        setObjectName(QStringLiteral("TimedWaveformCanvas"));
        setFrameShape(QFrame::NoFrame);
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
        horizontalScrollBar()->setObjectName(QStringLiteral("TimedWaveformHorizontalScroll"));
        verticalScrollBar()->setObjectName(QStringLiteral("TimedWaveformVerticalScroll"));
        connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
            const quint64 maximum = maxStart();
            start_ = roundedTicks(static_cast<long double>(maximum) * value / kScrollSteps);
            viewport()->update();
        });
        connect(verticalScrollBar(), &QScrollBar::valueChanged, viewport(), qOverload<>(&QWidget::update));
    }

    void fit() {
        start_ = 0;
        span_ = owner_->document_ ? std::max<quint64>(1, owner_->document_->endTime) : 1;
        updateBars();
        viewport()->update();
    }

    void rowsChanged() {
        updateBars();
        viewport()->update();
    }

    void reveal(int row) {
        const int top = row * kRowHeight;
        const int height = std::max(1, viewport()->height() - kRulerHeight);
        if (top < verticalScrollBar()->value()) verticalScrollBar()->setValue(top);
        else if (top + kRowHeight > verticalScrollBar()->value() + height)
            verticalScrollBar()->setValue(top + kRowHeight - height);
        viewport()->update();
    }

    void zoom(long double factor, int x = -1) {
        if (!owner_->document_) return;
        if (x < kNamesWidth) x = kNamesWidth + plotWidth() / 2;
        const quint64 anchor = timeAt(x);
        const long double ratio = std::clamp(static_cast<long double>(x - kNamesWidth) / plotWidth(), 0.0L, 1.0L);
        const quint64 full = std::max<quint64>(1, owner_->document_->endTime);
        span_ = std::clamp<quint64>(roundedTicks(span_ * factor), 1, full);
        const quint64 before = roundedTicks(span_ * ratio);
        start_ = std::min(anchor > before ? anchor - before : 0, maxStart());
        updateBars();
        viewport()->update();
    }

protected:
    void resizeEvent(QResizeEvent *event) override {
        QAbstractScrollArea::resizeEvent(event);
        updateBars();
    }

    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Plus || event->key() == Qt::Key_Equal) zoom(0.5L);
        else if (event->key() == Qt::Key_Minus) zoom(2.0L);
        else if (event->key() == Qt::Key_Home || event->key() == Qt::Key_F) fit();
        else { QAbstractScrollArea::keyPressEvent(event); return; }
        event->accept();
    }

    void wheelEvent(QWheelEvent *event) override {
        if (event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)) {
            const int delta = event->pixelDelta().isNull() ? event->angleDelta().y() : event->pixelDelta().y() * 4;
            zoom(std::pow(2.0L, -static_cast<long double>(delta) / 240.0L), int(event->position().x()));
        } else {
            const QPoint delta = event->pixelDelta().isNull() ? event->angleDelta() / 3 : event->pixelDelta();
            if (event->modifiers() & Qt::ShiftModifier) pan(delta.y() ? delta.y() : delta.x());
            else {
                pan(delta.x());
                verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
            }
        }
        event->accept();
    }

    void mousePressEvent(QMouseEvent *event) override {
        if (!owner_->document_) return;
        setFocus();
        if (event->button() == Qt::MiddleButton) {
            panning_ = true;
            lastPan_ = event->position().toPoint();
            viewport()->setCursor(Qt::ClosedHandCursor);
        } else {
            const int row = (int(event->position().y()) - kRulerHeight + verticalScrollBar()->value()) / kRowHeight;
            if (event->position().y() >= kRulerHeight && row >= 0 && row < owner_->plotted_.size()) owner_->selectRow(row);
            if (event->position().x() >= kNamesWidth) {
                draggingB_ = event->button() == Qt::RightButton || event->modifiers() & Qt::ShiftModifier;
                draggingCursor_ = true;
                moveCursor(int(event->position().x()));
            }
        }
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override {
        if (panning_) {
            const QPoint position = event->position().toPoint();
            pan(position.x() - lastPan_.x());
            lastPan_ = position;
        } else if (draggingCursor_) moveCursor(int(event->position().x()));
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override {
        panning_ = draggingCursor_ = false;
        viewport()->unsetCursor();
        event->accept();
    }

    void paintEvent(QPaintEvent *) override {
        QPainter painter(viewport());
        painter.setRenderHint(QPainter::Antialiasing);
        const QPalette colors = palette();
        painter.fillRect(viewport()->rect(), colors.brush(QPalette::Base));
        const VcdDocument *doc = owner_->document_;
        if (!doc) {
            painter.setPen(colors.color(QPalette::PlaceholderText));
            painter.drawText(viewport()->rect().adjusted(24, 24, -24, -24), Qt::AlignCenter | Qt::TextWordWrap,
                             QStringLiteral("Open a VCD recording to inspect signal timing."));
            return;
        }
        const int height = viewport()->height();
        const int width = viewport()->width();
        const int scroll = verticalScrollBar()->value();
        const int first = scroll / kRowHeight;
        const int last = std::min<int>(int(owner_->plotted_.size()), first + height / kRowHeight + 2);
        QColor divider = colors.color(QPalette::Mid);
        divider.setAlpha(70);
        QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        mono.setPointSizeF(std::max(9.0, font().pointSizeF() - 1));
        painter.setFont(mono);
        painter.save();
        painter.setClipRect(QRect(0, kRulerHeight, width, height - kRulerHeight));
        for (int row = first; row < last; ++row) {
            const int signalIndex = owner_->plotted_[row];
            const int y = kRulerHeight + row * kRowHeight - scroll;
            const bool selected = owner_->selected_.contains(signalIndex);
            if (selected) {
                QColor fill = colors.color(QPalette::Highlight);
                fill.setAlpha(38);
                painter.fillRect(QRect(0, y, width, kRowHeight), fill);
            } else if (row & 1) painter.fillRect(QRect(0, y, width, kRowHeight), colors.brush(QPalette::AlternateBase));
            painter.setPen(divider);
            painter.drawLine(0, y + kRowHeight - 1, width, y + kRowHeight - 1);
            painter.setPen(colors.color(QPalette::Text));
            const QString name = painter.fontMetrics().elidedText(doc->signalsList[signalIndex].fullName,
                                                                  Qt::ElideLeft, kNamesWidth - 20);
            painter.drawText(QRect(10, y, kNamesWidth - 20, kRowHeight), Qt::AlignVCenter, name);
            painter.save();
            painter.setClipRect(QRect(kNamesWidth, y, plotWidth(), kRowHeight), Qt::IntersectClip);
            paintTrace(painter, signalIndex, y, selected);
            painter.restore();
        }
        painter.restore();
        painter.setPen(divider);
        painter.drawLine(kNamesWidth - 1, 0, kNamesWidth - 1, height);
        painter.fillRect(QRect(0, 0, width, kRulerHeight), colors.brush(QPalette::Window));
        painter.setPen(colors.color(QPalette::PlaceholderText));
        painter.drawText(QRect(10, 0, kNamesWidth - 20, kRulerHeight), Qt::AlignVCenter, QStringLiteral("SIGNAL / TIME"));
        painter.save();
        painter.setClipRect(QRect(kNamesWidth, 0, plotWidth(), height));
        const quint64 step = tickStep(span_, plotWidth());
        quint64 tick = start_ - start_ % step;
        if (tick < start_) tick = addClamped(tick, step);
        const quint64 right = addClamped(start_, span_);
        for (int n = 0; n < 30 && tick <= right; ++n) {
            const int x = int(std::round(xAt(tick)));
            painter.setPen(divider);
            painter.drawLine(x, kRulerHeight - 7, x, height);
            painter.setPen(colors.color(QPalette::PlaceholderText));
            painter.drawText(QRect(x + 5, 0, 190, kRulerHeight - 4), Qt::AlignVCenter, doc->formatTime(tick));
            if (std::numeric_limits<quint64>::max() - tick < step) break;
            tick += step;
        }
        paintCursor(painter, owner_->cursorA_, QStringLiteral("A"), accent(colors));
        paintCursor(painter, owner_->cursorB_, QStringLiteral("B"), accent(colors, true));
        painter.restore();
    }

private:
    int plotWidth() const { return std::max(1, viewport()->width() - kNamesWidth); }
    quint64 maxStart() const {
        return owner_->document_ && owner_->document_->endTime > span_ ? owner_->document_->endTime - span_ : 0;
    }
    double xAt(quint64 time) const {
        const long double distance = time >= start_ ? static_cast<long double>(time - start_)
                                                    : -static_cast<long double>(start_ - time);
        return kNamesWidth + double(distance * plotWidth() / span_);
    }
    quint64 timeAt(int x) const {
        const long double ratio = std::clamp(static_cast<long double>(x - kNamesWidth) / plotWidth(), 0.0L, 1.0L);
        const quint64 value = addClamped(start_, roundedTicks(span_ * ratio));
        return owner_->document_ ? std::min(value, owner_->document_->endTime) : value;
    }
    void updateBars() {
        const QSignalBlocker blocker(horizontalScrollBar());
        horizontalScrollBar()->setRange(0, maxStart() ? kScrollSteps : 0);
        const quint64 full = owner_->document_ ? owner_->document_->endTime : 0;
        horizontalScrollBar()->setPageStep(full ? std::max(1, int(std::min(1000000.0L, static_cast<long double>(span_) * kScrollSteps / full))) : 1);
        horizontalScrollBar()->setSingleStep(std::max(1, horizontalScrollBar()->pageStep() / 10));
        horizontalScrollBar()->setValue(maxStart() ? int(static_cast<long double>(start_) * kScrollSteps / maxStart()) : 0);
        verticalScrollBar()->setRange(0, std::max(0, int(owner_->plotted_.size()) * kRowHeight - viewport()->height() + kRulerHeight));
        verticalScrollBar()->setPageStep(std::max(1, viewport()->height() - kRulerHeight));
        verticalScrollBar()->setSingleStep(kRowHeight);
    }
    void pan(int pixels) {
        if (!pixels) return;
        const quint64 amount = std::max<quint64>(1, roundedTicks(static_cast<long double>(std::abs(qint64(pixels))) * span_ / plotWidth()));
        start_ = pixels > 0 ? (amount > start_ ? 0 : start_ - amount) : std::min(addClamped(start_, amount), maxStart());
        updateBars();
        viewport()->update();
    }
    void moveCursor(int x) {
        if (draggingB_) owner_->setCursors(owner_->cursorA_, timeAt(x));
        else owner_->setCursors(timeAt(x), owner_->cursorB_);
    }
    void paintCursor(QPainter &p, quint64 time, const QString &name, const QColor &color) {
        if (time < start_ || time > addClamped(start_, span_)) return;
        const double x = std::min(xAt(time), double(viewport()->width() - 1));
        p.setPen(QPen(color, 1.5));
        p.drawLine(QPointF(x, kRulerHeight - 1), QPointF(x, viewport()->height()));
        p.fillRect(QRectF(x - 8, 0, 16, 17), color);
        p.setPen(palette().color(QPalette::Base));
        p.drawText(QRectF(x - 8, 0, 16, 17), Qt::AlignCenter, name);
    }
    void paintSegment(QPainter &p, int signalIndex, quint64 time, const QString &value, double left, double right, int y, bool selected) {
        if (right < left) return;
        const VcdSignal &signal = owner_->document_->signalsList[signalIndex];
        const QPalette colors = palette();
        const bool unknown = value.contains(QLatin1Char('x')) || value == QStringLiteral("?");
        QColor color = unknown ? QColor(210, 139, 108) : accent(colors, signal.width > 1 || signal.real);
        if (!selected) color.setAlpha(205);
        p.setPen(QPen(color, selected ? 1.8 : 1.4));
        const double top = y + 8, bottom = y + kRowHeight - 8, middle = (top + bottom) / 2;
        if (signal.width == 1 && !signal.real) {
            if (value == QStringLiteral("0") || value == QStringLiteral("1")) {
                const double rail = value == QStringLiteral("1") ? top : bottom;
                p.drawLine(QPointF(left, rail), QPointF(right, rail));
            } else {
                if (unknown) {
                    QColor fill = color;
                    fill.setAlpha(20);
                    p.fillRect(QRectF(left, top, right - left, bottom - top), fill);
                }
                p.setPen(QPen(color, 1.4, value == QStringLiteral("z") ? Qt::DashLine : Qt::SolidLine));
                p.drawLine(QPointF(left, middle), QPointF(right, middle));
                if (right - left > 24) p.drawText(QRectF(left + 5, top, right - left - 10, bottom - top), Qt::AlignCenter, value.toUpper());
            }
        } else {
            const double notch = std::min(4.0, (right - left) / 2);
            QPainterPath path;
            path.moveTo(left, middle); path.lineTo(left + notch, top); path.lineTo(right - notch, top);
            path.lineTo(right, middle); path.lineTo(right - notch, bottom); path.lineTo(left + notch, bottom); path.closeSubpath();
            QColor fill = color;
            fill.setAlpha(13);
            p.fillPath(path, fill);
            p.drawPath(path);
            if (right - left > 22) {
                QString label = signal.real ? value : owner_->document_->formatValue(signalIndex, time, owner_->radix_);
                label = p.fontMetrics().elidedText(label, Qt::ElideRight, std::max(0, int(right - left) - 12));
                p.drawText(QRectF(left + 6, top, right - left - 12, bottom - top), Qt::AlignCenter, label);
            }
        }
    }
    void paintTrace(QPainter &p, int signalIndex, int y, bool selected) {
        const VcdDocument *doc = owner_->document_;
        const VcdSignal &signal = doc->signalsList[signalIndex];
        const auto &events = doc->traces[signal.traceIndex].events;
        const quint64 end = addClamped(start_, span_);
        auto next = std::upper_bound(events.cbegin(), events.cend(), start_, [](quint64 t, const VcdEvent &event) { return t < event.time; });
        QString value = doc->valueAt(signalIndex, start_);
        quint64 begin = start_;
        for (;;) {
            const quint64 stop = next != events.cend() ? std::min(end, next->time) : end;
            paintSegment(p, signalIndex, begin, value, xAt(begin), xAt(stop), y, selected);
            if (next == events.cend() || next->time > end) break;
            const double x = xAt(next->time);
            p.setPen(QPen(accent(palette(), signal.width > 1), 1.2));
            p.drawLine(QPointF(x, y + 8), QPointF(x, y + kRowHeight - 8));
            begin = next->time;
            value = next->value;
            ++next;
            // Several events in one screen pixel remain visible as activity,
            // but do not require painting every event in a long recording.
            if (next != events.cend() && xAt(next->time) < x + 1) {
                const quint64 pixelEnd = timeAt(int(std::floor(x)) + 1);
                auto after = std::upper_bound(next, events.cend(), pixelEnd, [](quint64 t, const VcdEvent &event) { return t < event.time; });
                if (after != next) {
                    begin = (after - 1)->time;
                    value = (after - 1)->value;
                    next = after;
                }
            }
            if (begin >= end) break;
        }
    }

    TimedWaveformView *owner_;
    quint64 start_ = 0;
    quint64 span_ = 1;
    bool draggingCursor_ = false;
    bool draggingB_ = false;
    bool panning_ = false;
    QPoint lastPan_;
};

TimedWaveformView::TimedWaveformView(QWidget *parent) : QWidget(parent) {
    setObjectName(QStringLiteral("TimedWaveformView"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    auto *toolbar = new QHBoxLayout;
    toolbar->setContentsMargins(8, 4, 8, 0);
    const auto button = [&](const QString &text, const QString &tip, auto action) {
        auto *tool = new QToolButton(this);
        tool->setText(text);
        tool->setAutoRaise(true);
        tool->setToolTip(tip);
        tool->setAccessibleName(tip);
        connect(tool, &QToolButton::clicked, this, action);
        toolbar->addWidget(tool);
    };
    button(QStringLiteral("+"), tr("Zoom in"), &TimedWaveformView::zoomIn);
    button(QStringLiteral("−"), tr("Zoom out"), &TimedWaveformView::zoomOut);
    button(tr("Fit"), tr("Show the whole recording"), &TimedWaveformView::zoomFit);
    radixBox_ = new QComboBox(this);
    radixBox_->setObjectName(QStringLiteral("TimedWaveformRadix"));
    radixBox_->setAccessibleName(tr("Bus display radix"));
    radixBox_->addItem(tr("Hex"), 16);
    radixBox_->addItem(tr("Decimal"), 10);
    radixBox_->addItem(tr("Binary"), 2);
    radixBox_->addItem(tr("Octal"), 8);
    toolbar->addWidget(radixBox_);
    cursorLabel_ = new QLabel(this);
    cursorLabel_->setObjectName(QStringLiteral("TimedWaveformCursors"));
    cursorLabel_->setTextFormat(Qt::PlainText);
    cursorLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    cursorLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    cursorLabel_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    cursorLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    toolbar->addWidget(cursorLabel_, 1);
    layout->addLayout(toolbar);
    auto *splitter = new QSplitter(this);
    auto *signalsPane = new QWidget(splitter);
    auto *signalsLayout = new QVBoxLayout(signalsPane);
    signalsLayout->setContentsMargins(0, 0, 0, 0);
    filter_ = new QLineEdit(signalsPane);
    filter_->setObjectName(QStringLiteral("TimedWaveformSignalFilter"));
    filter_->setPlaceholderText(tr("Find signals…"));
    filter_->setClearButtonEnabled(true);
    signalsLayout->addWidget(filter_);
    tree_ = new QTreeWidget(signalsPane);
    tree_->setObjectName(QStringLiteral("TimedWaveformSignals"));
    tree_->setHeaderLabels({tr("Signals"), tr("Value at A")});
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree_->setUniformRowHeights(true);
    tree_->setAlternatingRowColors(true);
    tree_->header()->setStretchLastSection(false);
    tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(1, QHeaderView::Interactive);
    tree_->setColumnWidth(1, 92);
    signalsLayout->addWidget(tree_);
    canvas_ = new TimedWaveformCanvas(this);
    splitter->addWidget(signalsPane);
    splitter->addWidget(canvas_);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({280, 850});
    layout->addWidget(splitter, 1);
    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(8, 0, 8, 4);
    summaryLabel_ = new QLabel(this);
    summaryLabel_->setObjectName(QStringLiteral("TimedWaveformSummary"));
    footer->addWidget(summaryLabel_);
    footer->addStretch();
    auto *hint = new QLabel(tr("Click: A · Shift-click: B · Middle-drag: pan"), this);
    hint->setForegroundRole(QPalette::PlaceholderText);
    footer->addWidget(hint);
    layout->addLayout(footer);
    connect(filter_, &QLineEdit::textChanged, this, &TimedWaveformView::filterTree);
    connect(radixBox_, &QComboBox::currentIndexChanged, this, [this] { setRadix(radixBox_->currentData().toInt()); });
    connect(tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *, int) { updatePlotted(); });
    connect(tree_, &QTreeWidget::itemSelectionChanged, this, [this] {
        selected_.clear();
        for (QTreeWidgetItem *item : tree_->selectedItems()) {
            const QVariant index = item->data(0, Qt::UserRole);
            if (index.isValid()) selected_.append(index.toInt());
        }
        canvas_->viewport()->update();
        emit signalSelectionChanged(selectedSignals());
    });
    setDocument(nullptr);
}

void TimedWaveformView::setDocument(const VcdDocument *document) {
    document_ = document;
    cursorA_ = 0;
    cursorB_ = document ? document->endTime : 0;
    selected_.clear();
    rebuildTree();
    canvas_->fit();
    updateCursorLabels();
}

void TimedWaveformView::rebuildTree() {
    const QSignalBlocker blocker(tree_);
    tree_->clear();
    items_.clear();
    plotted_.clear();
    if (!document_) return;
    QHash<QString, QTreeWidgetItem *> scopes;
    for (int i = 0; i < document_->signalsList.size(); ++i) {
        const VcdSignal &signal = document_->signalsList[i];
        QTreeWidgetItem *parent = tree_->invisibleRootItem();
        QString key;
        for (const QString &part : signal.hierarchy) {
            key += QChar(0x1f) + part;
            if (!scopes.contains(key)) {
                auto *group = new QTreeWidgetItem(parent, {part});
                group->setFlags(Qt::ItemIsEnabled);
                group->setExpanded(key.count(QChar(0x1f)) < 3);
                scopes.insert(key, group);
            }
            parent = scopes.value(key);
        }
        auto *item = new QTreeWidgetItem(parent, {signal.reference, QString()});
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        item->setData(0, Qt::UserRole, i);
        item->setToolTip(0, signal.fullName);
        item->setCheckState(0, i < 64 ? Qt::Checked : Qt::Unchecked);
        items_.append(item);
        if (i < 64) plotted_.append(i);
    }
    filterTree(filter_->text());
}

void TimedWaveformView::filterTree(const QString &text) {
    const auto visit = [&](auto &&self, QTreeWidgetItem *item) -> bool {
        bool visible = false;
        const QVariant index = item->data(0, Qt::UserRole);
        if (index.isValid() && document_)
            visible = document_->signalsList[index.toInt()].fullName.contains(text, Qt::CaseInsensitive);
        for (int i = 0; i < item->childCount(); ++i) visible = self(self, item->child(i)) || visible;
        item->setHidden(!visible);
        if (visible && !text.isEmpty() && item->childCount()) item->setExpanded(true);
        return visible;
    };
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) visit(visit, tree_->topLevelItem(i));
}

void TimedWaveformView::updatePlotted() {
    plotted_.clear();
    const QSignalBlocker blocker(tree_);
    for (int i = 0; i < items_.size(); ++i) {
        if (items_[i]->checkState(0) == Qt::Checked) plotted_.append(i);
        else items_[i]->setText(1, QString());
    }
    canvas_->rowsChanged();
    updateCursorLabels();
}

void TimedWaveformView::setSelectedSignals(const QStringList &names) {
    if (!document_) return;
    selected_ = document_->matchingSignals(names);
    if (!selected_.isEmpty()) filter_->clear();
    {
        const QSignalBlocker blocker(tree_);
        tree_->clearSelection();
        for (int index : selected_) {
            items_[index]->setCheckState(0, Qt::Checked);
            items_[index]->setSelected(true);
        }
    }
    updatePlotted();
    if (!selected_.isEmpty()) {
        tree_->scrollToItem(items_[selected_.front()]);
        canvas_->reveal(int(plotted_.indexOf(selected_.front())));
    }
    emit signalSelectionChanged(selectedSignals());
}

QStringList TimedWaveformView::selectedSignals() const {
    QStringList names;
    if (document_) for (int index : selected_) names.append(document_->signalsList[index].fullName);
    return names;
}

void TimedWaveformView::selectRow(int row) {
    if (row < 0 || row >= plotted_.size()) return;
    const int index = plotted_[row];
    {
        const QSignalBlocker blocker(tree_);
        tree_->clearSelection();
        items_[index]->setSelected(true);
    }
    selected_ = {index};
    tree_->scrollToItem(items_[index]);
    canvas_->viewport()->update();
    emit signalSelectionChanged(selectedSignals());
}

void TimedWaveformView::zoomIn() { canvas_->zoom(0.5L); }
void TimedWaveformView::zoomOut() { canvas_->zoom(2.0L); }
void TimedWaveformView::zoomFit() { canvas_->fit(); }

void TimedWaveformView::setCursors(quint64 a, quint64 b) {
    cursorA_ = document_ ? std::min(a, document_->endTime) : 0;
    cursorB_ = document_ ? std::min(b, document_->endTime) : 0;
    updateCursorLabels();
    canvas_->viewport()->update();
}

void TimedWaveformView::setRadix(int radix) {
    if (radix != 2 && radix != 8 && radix != 10 && radix != 16) return;
    radix_ = radix;
    const QSignalBlocker blocker(radixBox_);
    radixBox_->setCurrentIndex(radixBox_->findData(radix));
    updateCursorLabels();
    canvas_->viewport()->update();
}

void TimedWaveformView::updateCursorLabels() {
    if (!document_) {
        cursorLabel_->clear();
        summaryLabel_->setText(tr("No timed recording"));
        return;
    }
    const quint64 delta = cursorB_ >= cursorA_ ? cursorB_ - cursorA_ : cursorA_ - cursorB_;
    const QString summary = tr("A  %1     B  %2     Δ  %3%4")
                                .arg(document_->formatTime(cursorA_), document_->formatTime(cursorB_),
                                     cursorB_ < cursorA_ ? QStringLiteral("−") : QString(), document_->formatTime(delta));
    cursorLabel_->setText(summary);
    cursorLabel_->setToolTip(summary);
    summaryLabel_->setText(tr("%1 / %2 signals · %3 events · %4")
                              .arg(plotted_.size()).arg(document_->signalsList.size())
                              .arg(document_->eventCount).arg(document_->formatTime(document_->endTime)));
    summaryLabel_->setToolTip(document_->notes.join(QLatin1Char('\n')));
    {
        const QSignalBlocker blocker(tree_);
        for (int index : plotted_) items_[index]->setText(1, document_->formatValue(index, cursorA_, radix_));
    }
    emit cursorChanged(summary);
}
