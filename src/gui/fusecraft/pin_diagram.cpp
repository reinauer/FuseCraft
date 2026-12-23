#include "pin_diagram.h"

#include <QAbstractButton>
#include <QFontMetrics>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSet>

namespace {
constexpr int rowHeight = 25;
constexpr int topMargin = 12;
constexpr int bodyWidth = 90;

QString withoutComments(QString text) {
    static const QRegularExpression ignored(
        QStringLiteral(R"(/\*.*?(?:\*/|$)|//[^\n]*|"(?:\\.|[^"\\])*(?:"|$))"),
        QRegularExpression::DotMatchesEverythingOption);
    auto matches = ignored.globalMatch(text);
    while (matches.hasNext()) {
        const auto match = matches.next();
        for (qsizetype i = match.capturedStart(); i < match.capturedEnd(); ++i)
            if (text.at(i) != QLatin1Char('\n')) text[i] = QLatin1Char(' ');
    }
    return text;
}

QString directSource(const QString &source) {
    QString text = withoutComments(source);
    // Do not pretend to evaluate either branch of a conditional, a macro
    // definition or a repeated body. Preserve offsets for source navigation.
    int conditional = 0, macro = 0, repeat = 0;
    static const QRegularExpression directive(QStringLiteral(R"(^\s*\$(\w+))"));
    qsizetype offset = 0;
    for (const auto &line : text.split(QLatin1Char('\n'))) {
        const auto match = directive.match(line);
        bool mask = conditional || macro || repeat;
        if (match.hasMatch()) {
            const QString command = match.captured(1).toUpper();
            if (command == "IF" || command == "IFDEF" || command == "IFNDEF") ++conditional;
            else if (command == "ENDIF" || command == "IFEND") conditional = qMax(0, conditional - 1);
            else if (command == "MACRO") ++macro;
            else if (command == "MEND") macro = qMax(0, macro - 1);
            else if (command == "REPEAT") ++repeat;
            else if (command == "REPEND") repeat = qMax(0, repeat - 1);
            mask = true;
        }
        if (mask)
            for (qsizetype i = offset; i < offset + line.size(); ++i) text[i] = QLatin1Char(' ');
        offset += line.size() + 1;
    }
    return text;
}

QStringList expandList(QString list, bool numbers, int limit) {
    list = list.trimmed();
    if (list.startsWith(QLatin1Char('[')) && list.endsWith(QLatin1Char(']')))
        list = list.mid(1, list.size() - 2);
    static const QRegularExpression numeric(QStringLiteral(R"(^(\d+)(?:\s*\.\.\s*(\d+))?$)"));
    static const QRegularExpression named(QStringLiteral(R"(^(!?)([A-Za-z_][A-Za-z_0-9]*?)(\d+)\s*\.\.\s*(?:\2)?(\d+)$)"),
                                           QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression name(QStringLiteral(R"(^!?[A-Za-z_][A-Za-z_0-9]*$)"));
    QStringList result;
    for (QString entry : list.split(QLatin1Char(','))) {
        entry = entry.trimmed();
        auto match = (numbers ? numeric : named).match(entry);
        if (match.hasMatch() && (!numbers || !match.captured(2).isEmpty())) {
            bool startOk = false, endOk = false;
            const int start = match.captured(numbers ? 1 : 3).toInt(&startOk);
            const int end = match.captured(numbers ? 2 : 4).toInt(&endOk);
            if (!startOk || !endOk || qAbs(qint64(end) - start) >= limit) return {};
            const int step = start <= end ? 1 : -1;
            for (int i = start;; i += step) {
                result.append(numbers ? QString::number(i) : match.captured(1) + match.captured(2) + QString::number(i));
                if (i == end) break;
            }
        } else if ((numbers && numeric.match(entry).hasMatch()) || (!numbers && name.match(entry).hasMatch())) {
            result.append(entry);
        } else return {};
        if (result.size() > limit) return {};
    }
    return result;
}

class PinButton final : public QAbstractButton {
public:
    PinButton(int number, SourcePin pin, bool right, bool twoBanks, QWidget *parent)
        : QAbstractButton(parent), number_(number), pin_(std::move(pin)), right_(right), twoBanks_(twoBanks) {
        setObjectName(QStringLiteral("SourcePin%1").arg(number));
        setProperty("pinNumber", number);
        setProperty("sourceLine", pin_.line);
        setProperty("sourceSymbol", pin_.symbol);
        setText(pin_.ambiguous ? QStringLiteral("Multiple") : pin_.name);
        const QString description = pin_.name.isEmpty() ? QStringLiteral("not assigned directly in source")
            : pin_.ambiguous ? QStringLiteral("multiple declarations: %1").arg(pin_.name) : pin_.name;
        setAccessibleName(QStringLiteral("Pin %1: %2").arg(number).arg(description));
        setToolTip(accessibleName() + (pin_.line ? QStringLiteral("\nGo to source line %1").arg(pin_.line) : QString()));
        setEnabled(pin_.line > 0);
        setFocusPolicy(pin_.line ? Qt::StrongFocus : Qt::NoFocus);
        setCursor(pin_.line ? Qt::PointingHandCursor : Qt::ArrowCursor);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool dark = palette().color(QPalette::Base).lightness() < 128;
        const QColor muted = palette().color(QPalette::PlaceholderText);
        const QColor color = pin_.ambiguous ? QColor(dark ? "#e9c180" : "#906223")
            : pin_.name.isEmpty() ? muted : pin_.output ? QColor(dark ? "#b8a4e4" : "#7351a4")
            : palette().color(QPalette::Link);
        const QRectF box = QRectF(rect()).adjusted(1, 2, -1, -2);
        const bool selected = property("timingSelected").toBool();
        if (selected || (isEnabled() && (underMouse() || hasFocus() || isDown()))) {
            p.setPen(selected || hasFocus() ? QPen(color, 1) : Qt::NoPen);
            p.setBrush(palette().color(QPalette::Highlight));
            p.drawRoundedRect(box, 4, 4);
        }
        p.setPen(color);
        QFont small = font(); small.setPointSizeF(qMax(9.0, font().pointSizeF() - 1));
        p.setFont(small);
        const int lead = twoBanks_ ? 12 : 0;
        const int numberWidth = 24;
        const bool right = right_ && twoBanks_;
        if (twoBanks_) {
            p.setPen(QPen(color, 1.4));
            p.drawLine(QPointF(right ? 0 : width() - lead, height() / 2.0),
                       QPointF(right ? lead : width(), height() / 2.0));
        }
        const QRect numberRect(right ? lead : width() - lead - numberWidth, 0, numberWidth, height());
        QFont numeric = small; numeric.setWeight(QFont::DemiBold); p.setFont(numeric);
        p.drawText(numberRect, Qt::AlignCenter, QString::number(number_));
        p.setFont(small);
        const QRect nameRect(right ? lead + numberWidth : 4, 0,
                             qMax(0, width() - lead - numberWidth - 8), height());
        const QString label = text().isEmpty() ? QStringLiteral("—") : text();
        p.drawText(nameRect, Qt::AlignVCenter | (right ? Qt::AlignLeft : Qt::AlignRight),
                   p.fontMetrics().elidedText(label, Qt::ElideRight, nameRect.width()));
    }
private:
    int number_;
    SourcePin pin_;
    bool right_;
    bool twoBanks_;
};
}

PinDiagram::PinDiagram(QWidget *parent) : QWidget(parent) {
    setObjectName(QStringLiteral("PinDiagram"));
    setMinimumWidth(280);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

bool PinDiagram::hasTwoBanks(const QString &device, int pins, const QString &package) {
    static const QRegularExpression other(QStringLiteral("lcc|bga|pga|qfp|qfn"), QRegularExpression::CaseInsensitiveOption);
    return pins >= 8 && pins <= 40 && pins % 2 == 0 &&
           !other.match(device).hasMatch() && !other.match(package).hasMatch();
}

QMap<int, SourcePin> PinDiagram::sourcePins(const QString &source, int pinCount) {
    QMap<int, SourcePin> result;
    if (pinCount <= 0 || pinCount > 1024) return result;
    const QString clean = directSource(source);
    static const QRegularExpression declarations(QStringLiteral(R"(\bPIN\s+([^;=]+)=\s*([^;]+);)"),
                                                 QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression equations(QStringLiteral(R"((?:^|;)\s*(!?[A-Za-z_][A-Za-z_0-9]*)(?:\.(?:d|t|j|k))?\s*=)"),
                                              QRegularExpression::CaseInsensitiveOption | QRegularExpression::MultilineOption);
    QSet<QString> outputs;
    auto eq = equations.globalMatch(clean);
    while (eq.hasNext()) outputs.insert(eq.next().captured(1).remove(QLatin1Char('!')).toLower());
    auto matches = declarations.globalMatch(clean);
    int line = 1;
    qsizetype previous = 0;
    while (matches.hasNext()) {
        const auto match = matches.next();
        line += QStringView(clean).mid(previous, match.capturedStart() - previous).count(QLatin1Char('\n'));
        previous = match.capturedStart();
        const auto numbers = expandList(match.captured(1), true, pinCount);
        const auto names = expandList(match.captured(2), false, pinCount);
        if (numbers.isEmpty() || numbers.size() != names.size()) continue;
        for (qsizetype i = 0; i < numbers.size(); ++i) {
            bool ok = false;
            const int pin = numbers.at(i).toInt(&ok);
            if (!ok || pin < 1 || pin > pinCount) continue;
            if (result.contains(pin)) {
                result[pin].ambiguous = true;
                result[pin].name += QStringLiteral(", ") + names.at(i);
            } else {
                QString name = names.at(i);
                result.insert(pin, {name, line, outputs.contains(QString(name).remove(QLatin1Char('!')).toLower()), false, {}});
            }
        }
    }
    return result;
}

void PinDiagram::setDesign(const QString &device, int pinCount, const QString &package, const QString &source) {
    setMappedDesign(device, pinCount, package, sourcePins(source, pinCount));
}

void PinDiagram::setMappedDesign(const QString &device, int pinCount, const QString &package,
                                const QMap<int, SourcePin> &pins) {
    m_device = device.toUpper();
    m_pinCount = pinCount >= 1 && pinCount <= 1024 ? pinCount : 0;
    m_twoBanks = hasTwoBanks(device, m_pinCount, package);
    qDeleteAll(m_buttons);
    m_buttons.clear();
    for (int number = 1; number <= m_pinCount; ++number) {
        auto *button = new PinButton(number, pins.value(number), number > m_pinCount / 2, m_twoBanks, this);
        connect(button, &QAbstractButton::clicked, this, [this, line = pins.value(number).line] {
            if (line > 0) emit sourceLineActivated(line);
        });
        m_buttons.append(button);
        button->show();
    }
    setFixedHeight(sizeHint().height());
    layoutPins();
    update();
}

QSize PinDiagram::sizeHint() const {
    return QSize(300, m_pinCount ? (m_twoBanks ? m_pinCount / 2 : (m_pinCount + 1) / 2) * rowHeight + topMargin * 2 + 24 : 80);
}

void PinDiagram::setHighlightedSignals(const QStringList &names,
                                      const QStringList &pins) {
    QSet<QString> selected;
    for (QString name : names) {
        if (name.startsWith(QLatin1Char('!'))) name.remove(0, 1);
        selected.insert(name.toLower());
    }
    for (auto *button : m_buttons) {
        QString name = button->text();
        if (name.startsWith(QLatin1Char('!'))) name.remove(0, 1);
        button->setProperty("timingSelected", selected.contains(name.toLower()) ||
            selected.contains(button->property("sourceSymbol").toString().toLower()) ||
            pins.contains(QString::number(button->property("pinNumber").toInt())));
        button->update();
    }
}

void PinDiagram::layoutPins() {
    const int bankWidth = m_twoBanks ? (width() - bodyWidth) / 2 : width() / 2;
    for (int i = 0; i < m_buttons.size(); ++i) {
        const bool right = m_twoBanks ? i >= m_pinCount / 2 : i % 2;
        const int row = m_twoBanks ? (right ? m_pinCount - i - 1 : i) : i / 2;
        m_buttons[i]->setGeometry(right ? width() - bankWidth : 0,
                                  topMargin + row * rowHeight, bankWidth, rowHeight);
    }
}

void PinDiagram::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    layoutPins();
}

void PinDiagram::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const bool dark = palette().color(QPalette::Base).lightness() < 128;
    if (!m_pinCount) {
        p.setPen(palette().color(QPalette::PlaceholderText));
        p.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, QStringLiteral("Open a design to see its pin map."));
        return;
    }
    if (m_twoBanks) {
        const QRectF body((width() - bodyWidth) / 2.0, topMargin - 4, bodyWidth, m_pinCount / 2 * rowHeight + 8);
        QLinearGradient fill(body.topLeft(), body.bottomRight());
        fill.setColorAt(0, QColor(dark ? "#283541" : "#e6edf2"));
        fill.setColorAt(1, QColor(dark ? "#18222b" : "#d7e1e8"));
        p.setBrush(fill);
        p.setPen(QPen(QColor(dark ? "#465664" : "#9babb9"), 1.2));
        p.drawRoundedRect(body, 8, 8);
        p.setBrush(palette().color(QPalette::Window));
        QPainterPath notch;
        notch.moveTo(body.center().x() - 10, body.top());
        notch.arcTo(QRectF(body.center().x() - 10, body.top() - 9, 20, 18), 180, 180);
        p.drawPath(notch);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(dark ? "#637787" : "#91a3b1"));
        p.drawEllipse(QPointF(body.left() + 10, body.top() + 12), 2.3, 2.3);
        p.setPen(palette().color(QPalette::Text));
        QFont name = font(); name.setPointSizeF(10); name.setWeight(QFont::DemiBold); p.setFont(name);
        p.drawText(body.adjusted(4, 0, -4, 0), Qt::AlignCenter,
                   p.fontMetrics().elidedText(m_device, Qt::ElideRight, bodyWidth - 8));
        QFont caption = font(); caption.setPointSizeF(7.5); p.setFont(caption);
        p.setPen(palette().color(QPalette::PlaceholderText));
        p.drawText(body.adjusted(0, 28, 0, 28), Qt::AlignCenter, QStringLiteral("%1 PINS").arg(m_pinCount));
    }
    p.setPen(palette().color(QPalette::PlaceholderText));
    QFont caption = font(); caption.setPointSizeF(8); p.setFont(caption);
    p.drawText(QRect(0, height() - 20, width(), 20), Qt::AlignCenter,
               m_twoBanks ? QStringLiteral("LOGICAL PIN MAP · SOURCE DECLARATIONS")
                          : QStringLiteral("NUMBERED LOGICAL PINS · SOURCE DECLARATIONS"));
}
