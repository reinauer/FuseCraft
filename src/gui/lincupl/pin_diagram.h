#pragma once

#include <QMap>
#include <QWidget>

class QAbstractButton;

struct SourcePin {
    QString name;
    int line = 0;
    bool output = false;
    bool ambiguous = false;
    QString symbol;
};

// A source-level view, deliberately independent of preprocessing and fitting.
class PinDiagram : public QWidget {
    Q_OBJECT
public:
    explicit PinDiagram(QWidget *parent = nullptr);
    void setDesign(const QString &device, int pinCount, const QString &package,
                   const QString &source);
    void setMappedDesign(const QString &device, int pinCount, const QString &package,
                         const QMap<int, SourcePin> &pins);
    void setHighlightedSignals(const QStringList &names,
                               const QStringList &pins = {});
    static QMap<int, SourcePin> sourcePins(const QString &source, int pinCount);
    static bool hasTwoBanks(const QString &device, int pinCount, const QString &package);
    QSize sizeHint() const override;

signals:
    void sourceLineActivated(int line);

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;

private:
    void layoutPins();
    QString m_device;
    int m_pinCount = 0;
    bool m_twoBanks = false;
    QList<QAbstractButton *> m_buttons;
};
