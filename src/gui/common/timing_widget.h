// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include "timing_report.h"
#include <QWidget>

class QLabel;
class QLineEdit;
class QTabWidget;
class QTextEdit;
class QTreeWidget;
class QTreeWidgetItem;

class TimingWidget : public QWidget {
    Q_OBJECT
public:
    explicit TimingWidget(QWidget *parent = nullptr);
    void setReport(const TimingReport &report);
    bool loadReport(const QString &path, QString *error = nullptr);
    void setDeviceContext(const QString &device);
    void clear(const QString &message = {});
    const TimingReport &report() const { return report_; }

signals:
    void pathSelected(const QStringList &signalNames, const QStringList &pinNumbers);

private:
    QTreeWidget *makeTable(const QString &name, const QStringList &headers);
    void updateMetadata();
    void filterRows();
    void selectRow(QTreeWidgetItem *item);
    TimingReport report_;
    QString deviceContext_;
    QLabel *device_;
    QLabel *grade_;
    QLabel *basis_;
    QLabel *status_;
    QLabel *source_;
    QLineEdit *filter_;
    QTabWidget *tables_;
    QTreeWidget *paths_;
    QTreeWidget *registers_;
    QTreeWidget *clocks_;
    QTextEdit *notes_;
};
