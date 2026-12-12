// SPDX-License-Identifier: BSD-2-Clause
#include "TimedWaveformView.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QScrollBar>
#include <QTreeWidget>

#include <cstdio>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    if (argc < 2) return 2;
    if (argc > 3 && QByteArray(argv[3]) == "dark") {
        QPalette colors;
        colors.setColor(QPalette::Window, QColor(25, 31, 36));
        colors.setColor(QPalette::Base, QColor(22, 28, 32));
        colors.setColor(QPalette::AlternateBase, QColor(29, 36, 41));
        colors.setColor(QPalette::Text, QColor(225, 231, 235));
        colors.setColor(QPalette::WindowText, QColor(225, 231, 235));
        colors.setColor(QPalette::Button, QColor(36, 44, 50));
        colors.setColor(QPalette::ButtonText, QColor(225, 231, 235));
        colors.setColor(QPalette::PlaceholderText, QColor(149, 161, 172));
        colors.setColor(QPalette::Highlight, QColor(65, 115, 101));
        app.setPalette(colors);
    }
    VcdDocument doc;
    QString error;
    if (!doc.loadFile(QString::fromLocal8Bit(argv[1]), &error)) {
        std::fprintf(stderr, "%s\n", qPrintable(error));
        return 1;
    }
    TimedWaveformView view;
    view.resize(1200, 650);
    view.setDocument(&doc);
    view.show();
    app.processEvents();
    view.setCursors(100, 105);
    if (view.cursorA() != 100 || view.cursorB() != 105) return 1;
    const auto *label = view.findChild<QLabel *>(QStringLiteral("TimedWaveformCursors"));
    if (!label || !label->text().contains(QStringLiteral("50 ps"))) return 1;
    view.setSelectedSignals({QStringLiteral("data"), QStringLiteral("request")});
    if (view.selectedSignals() != QStringList{QStringLiteral("tb.request"), QStringLiteral("tb.data[7:0]")}) return 1;
    view.setRadix(10);
    if (view.radix() != 10) return 1;
    auto *tree = view.findChild<QTreeWidget *>(QStringLiteral("TimedWaveformSignals"));
    auto *filter = view.findChild<QLineEdit *>(QStringLiteral("TimedWaveformSignalFilter"));
    if (!tree || !filter) return 1;
    filter->setText(QStringLiteral("data_alias"));
    app.processEvents();
    filter->clear();
    view.zoomIn();
    view.zoomIn();
    auto *scroll = view.findChild<QScrollBar *>(QStringLiteral("TimedWaveformHorizontalScroll"));
    if (!scroll || !scroll->maximum()) return 1;
    scroll->setValue(scroll->maximum());
    view.zoomOut();
    view.zoomFit();
    if (scroll->maximum()) return 1;
    auto *canvas = view.findChild<QAbstractScrollArea *>(QStringLiteral("TimedWaveformCanvas"));
    if (!canvas) return 1;
    const auto click = [&](double position, Qt::KeyboardModifiers modifiers) {
        QWidget *viewport = canvas->viewport();
        const QPointF local(190 + (viewport->width() - 190) * position, 50);
        QMouseEvent press(QEvent::MouseButtonPress, local, viewport->mapToGlobal(local.toPoint()),
                          Qt::LeftButton, Qt::LeftButton, modifiers);
        QApplication::sendEvent(viewport, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, local, viewport->mapToGlobal(local.toPoint()),
                            Qt::LeftButton, Qt::NoButton, modifiers);
        QApplication::sendEvent(viewport, &release);
    };
    click(0.25, Qt::NoModifier);
    click(0.75, Qt::ShiftModifier);
    if (view.cursorA() < 62 || view.cursorA() > 63 || view.cursorB() < 187 || view.cursorB() > 188)
        return 1;
    view.setCursors(105, 100);
    if (!label->text().contains(QStringLiteral("−50 ps"))) return 1;
    if (argc > 2 && !view.grab().save(QString::fromLocal8Bit(argv[2]))) return 1;
    view.setDocument(nullptr);
    app.processEvents();
    if (!view.selectedSignals().isEmpty() || view.cursorA() || view.cursorB()) return 1;
    std::puts("PASS: timed waveform selection, cursor gestures, radix, filtering and zoom");
    return 0;
}
