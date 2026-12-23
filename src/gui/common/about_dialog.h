// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <QDialog>
#include <QList>
#include <QPixmap>

class QLabel;
class QVBoxLayout;

class AboutDialog : public QDialog {
public:
    // A third-party program, library or database that ships with this build.
    struct Component {
        QString name;            // "Yosys"
        QString version;         // "0.71"; empty where none is known
        QString license;         // SPDX-style: "ISC", "GPL-2.0-or-later"
        QString licenseFile;     // the bundled notice; empty if it is not found
        QString licenseFallback; // the project's web page, for a missing notice
        QString sourceFile;      // the bundled corresponding source, if any
    };

    AboutDialog(const QString &name, const QString &icon,
                const QString &description, const QString &features,
                const QString &details = {}, QWidget *parent = nullptr);

    // The components of the "Third-party software" list, with their notices
    // resolved for the layout the program runs from: the Mac app
    // (Contents/Resources), an installation or package (PREFIX/share/fusecraft,
    // PREFIX/licenses) or the build tree (build/share/fusecraft).
    static QList<Component> thirdPartyComponents();
    // The share/fusecraft directory of that layout; empty if there is none.
    static QString dataDirectory();

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QLabel *addDisclosure(QVBoxLayout *layout, const QString &title,
                          const QString &text, const QString &objectName);

    QPixmap background_;
};
