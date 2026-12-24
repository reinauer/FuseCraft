#include "action_icons.h"

#include <QApplication>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>

namespace {
class WorkspaceIcon final : public QIconEngine {
public:
    explicit WorkspaceIcon(QString name) : name_(std::move(name)) {}
    QIconEngine *clone() const override { return new WorkspaceIcon(name_); }
    QString key() const override { return QStringLiteral("FuseCraftWorkspace"); }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        return scaledPixmap(size, mode, state, 1.0);
    }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                         qreal scale) override {
        QPixmap result(size * scale);
        result.setDevicePixelRatio(scale);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        paint(&painter, QRect(QPoint(), size), mode, state);
        return result;
    }
    void paint(QPainter *p, const QRect &rect, QIcon::Mode mode, QIcon::State) override {
        p->save();
        const qreal side = qMin(rect.width(), rect.height());
        p->translate(rect.center().x() - side / 2.0 + 0.5,
                     rect.center().y() - side / 2.0 + 0.5);
        p->scale(side / 24.0, side / 24.0);
        p->setRenderHint(QPainter::Antialiasing);
        const auto group = mode == QIcon::Disabled ? QPalette::Disabled : QPalette::Active;
        p->setPen(QPen(qApp->palette().color(group, QPalette::ButtonText),
                      1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->setBrush(Qt::NoBrush);
        auto line = [p](qreal a, qreal b, qreal c, qreal d) {
            p->drawLine(QPointF(a, b), QPointF(c, d));
        };
        auto path = [p](std::initializer_list<QPointF> points) {
            QPainterPath shape;
            bool first = true;
            for (const auto &point : points) {
                if (first) { shape.moveTo(point); first = false; }
                else shape.lineTo(point);
            }
            p->drawPath(shape);
        };
        auto plus = [&line](qreal x, qreal y, bool minus = false) {
            line(x - 3, y, x + 3, y);
            if (!minus) line(x, y - 3, x, y + 3);
        };
        auto chip = [p, &line] {
            p->drawRoundedRect(QRectF(6, 6, 12, 12), 2, 2);
            for (int n : {9, 15}) {
                line(n, 3, n, 6); line(n, 18, n, 21);
                line(3, n, 6, n); line(18, n, 21, n);
            }
        };
        if (name_ == "open" || name_ == "project") {
            path({{3, 8}, {3, 5}, {9, 5}, {11, 8}, {20, 8}, {20, 11}});
            path({{3, 8}, {3, 19}, {19, 19}, {22, 11}, {7, 11}, {3, 19}});
        } else if (name_ == "save") {
            path({{4, 3}, {17, 3}, {21, 7}, {21, 21}, {3, 21}, {3, 3}, {4, 3}});
            p->drawRect(QRectF(7, 3, 9, 6)); p->drawRect(QRectF(7, 14, 10, 7));
        } else if (name_ == "new" || name_ == "new-si" || name_ == "document") {
            path({{13, 3}, {5, 3}, {5, 21}, {19, 21}, {19, 9}, {13, 3}, {13, 9}, {19, 9}});
            if (name_ == "document") { line(9, 14, 15, 14); line(9, 17, 15, 17); }
            else plus(12, 15);
        } else if (name_ == "copy") {
            p->drawRoundedRect(QRectF(8, 8, 12, 13), 1.5, 1.5);
            path({{15, 5}, {15, 3}, {3, 3}, {3, 16}, {5, 16}});
        } else if (name_ == "paste") {
            p->drawRoundedRect(QRectF(5, 5, 14, 16), 1.5, 1.5);
            p->drawRoundedRect(QRectF(9, 3, 6, 4), 1, 1);
            line(9, 12, 15, 12); line(9, 16, 15, 16);
        } else if (name_ == "cut") {
            p->drawEllipse(QRectF(3, 15, 6, 6)); p->drawEllipse(QRectF(15, 15, 6, 6));
            line(7, 16, 19, 3); line(17, 16, 5, 3);
        } else if (name_ == "print") {
            path({{6, 8}, {6, 3}, {18, 3}, {18, 8}});
            path({{6, 17}, {3, 17}, {3, 8}, {21, 8}, {21, 17}, {18, 17}});
            p->drawRect(QRectF(6, 13, 12, 8)); line(17, 11, 18, 11);
        } else if (name_ == "simulate" || name_ == "simulate-virtual") {
            path({{8, 4}, {20, 12}, {8, 20}, {8, 4}});
        } else if (name_ == "stop") {
            p->drawRoundedRect(QRectF(5, 5, 14, 14), 2, 2);
        } else if (name_ == "compile" || name_ == "compile-virtual" || name_ == "devices") {
            chip();
            if (name_ != "devices") path({{9, 12}, {11, 14}, {15, 10}});
            else p->drawRect(QRectF(10, 10, 4, 4));
        } else if (name_ == "compile-simulate") {
            path({{13, 2}, {5, 13}, {11, 13}, {10, 22}, {19, 10}, {13, 10}, {13, 2}});
        } else if (name_ == "waveforms") {
            path({{3, 15}, {7, 15}, {7, 8}, {13, 8}, {13, 15}, {19, 15}, {19, 8}, {21, 8}});
            line(3, 21, 21, 21);
        } else if (name_ == "app-fusecraft") {
            path({{9, 6}, {3, 12}, {9, 18}}); path({{15, 6}, {21, 12}, {15, 18}});
            line(13, 4, 11, 20);
        } else if (name_ == "add-signal" || name_ == "delete-signal") {
            path({{3, 10}, {6, 10}, {6, 4}, {12, 4}, {12, 10}, {17, 10}});
            plus(17, 18, name_ == "delete-signal");
        } else if (name_ == "add-vector" || name_ == "delete-vector") {
            p->drawRoundedRect(QRectF(4, 3, 10, 18), 1.5, 1.5);
            line(7, 7, 11, 7); line(7, 11, 11, 11); line(7, 15, 10, 15);
            plus(19, 17, name_ == "delete-vector");
        } else if (name_ == "zoom-in" || name_ == "zoom-out" || name_ == "find") {
            p->drawEllipse(QRectF(3, 3, 13, 13)); line(15, 15, 21, 21);
            if (name_ != "find") plus(9.5, 9.5, name_ == "zoom-out");
        } else if (name_ == "zoom-fit") {
            path({{8, 3}, {3, 3}, {3, 8}}); path({{16, 3}, {21, 3}, {21, 8}});
            path({{3, 16}, {3, 21}, {8, 21}}); path({{21, 16}, {21, 21}, {16, 21}});
            line(8, 12, 16, 12);
        } else if (name_ == "previous") {
            path({{15, 5}, {8, 12}, {15, 19}});
        } else if (name_ == "next") {
            path({{9, 5}, {16, 12}, {9, 19}});
        } else if (name_ == "close") {
            line(7, 7, 17, 17); line(17, 7, 7, 17);
        } else if (name_ == "rows-taller" || name_ == "rows-shorter") {
            line(4, 3, 20, 3); line(4, 21, 20, 21); line(12, 6, 12, 18);
            if (name_ == "rows-taller") {
                path({{9, 9}, {12, 6}, {15, 9}}); path({{9, 15}, {12, 18}, {15, 15}});
            } else {
                path({{9, 6}, {12, 9}, {15, 6}}); path({{9, 18}, {12, 15}, {15, 18}});
            }
        } else if (name_ == "options" || name_ == "tool") {
            for (int x : {5, 12, 19}) line(x, 3, x, 21);
            p->setBrush(qApp->palette().color(QPalette::Window));
            p->drawEllipse(QPointF(5, 8), 2, 2); p->drawEllipse(QPointF(12, 16), 2, 2);
            p->drawEllipse(QPointF(19, 10), 2, 2);
        } else if (name_ == "font") {
            path({{3, 20}, {10, 4}, {17, 20}}); line(6, 14, 14, 14);
            line(17, 9, 23, 9); line(20, 9, 20, 20);
        } else if (name_ == "assign-pins" || name_ == "float-pins") {
            chip();
            if (name_ == "assign-pins") path({{9, 12}, {11, 14}, {15, 10}});
            else { line(10, 10, 14, 14); line(14, 10, 10, 14); }
        } else {
            p->drawEllipse(QRectF(3, 3, 18, 18));
            path({{9, 8}, {10, 6}, {14, 6}, {16, 8}, {16, 10}, {12, 13}, {12, 14}});
            line(12, 17, 12, 17.2);
        }
        p->restore();
    }
private:
    QString name_;
};
}

QIcon fusecraftIcon(const QString &name) {
    return QIcon(new WorkspaceIcon(name));
}
