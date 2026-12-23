// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include "../common/vcd_document.h"

#include <QVector>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;
class TimedWaveformCanvas;

// Read-only VCD inspection, independent of the editable CUPL vector view.
class TimedWaveformView : public QWidget {
    Q_OBJECT
public:
    explicit TimedWaveformView(QWidget *parent = nullptr);
    void setDocument(const VcdDocument *document);
    const VcdDocument *document() const { return document_; }

    void setSelectedSignals(const QStringList &names);
    QStringList selectedSignals() const;
    void zoomIn();
    void zoomOut();
    void zoomFit();
    quint64 cursorA() const { return cursorA_; }
    quint64 cursorB() const { return cursorB_; }
    void setCursors(quint64 a, quint64 b);
    void setRadix(int radix);
    int radix() const { return radix_; }
    QVector<int> plottedSignals() const { return plotted_; }

signals:
    void cursorChanged(const QString &summary);
    void signalSelectionChanged(const QStringList &names);

private:
    friend class TimedWaveformCanvas;
    void rebuildTree();
    void filterTree(const QString &text);
    void updatePlotted();
    void updateCursorLabels();
    void selectRow(int row);

    const VcdDocument *document_ = nullptr;
    QTreeWidget *tree_ = nullptr;
    QLineEdit *filter_ = nullptr;
    QComboBox *radixBox_ = nullptr;
    QLabel *cursorLabel_ = nullptr;
    QLabel *summaryLabel_ = nullptr;
    TimedWaveformCanvas *canvas_ = nullptr;
    QVector<QTreeWidgetItem *> items_;
    QVector<int> plotted_;
    QVector<int> selected_;
    quint64 cursorA_ = 0;
    quint64 cursorB_ = 0;
    int radix_ = 16;
};
