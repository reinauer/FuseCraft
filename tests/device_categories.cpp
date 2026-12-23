// SPDX-License-Identifier: BSD-2-Clause
// The device browser's groups: fusecraft.cat names every device of fusecraft.dl
// once, and without it the GUI falls back to WinCUPL's Atmel.cat.
#include "device_library.h"
#include "tool_paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <cstdio>

namespace {
int failures = 0;
void check(bool value, const char *message) {
    if (!value) { std::fprintf(stderr, "FAIL: %s\n", message); ++failures; }
}

bool writeFile(const QString &path, const QByteArray &data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QString canonical(const QString &path) { return QFileInfo(path).canonicalFilePath(); }
}

int main(int argc, char **argv) {
    // No QCoreApplication: the data files are then looked up only from the
    // current directory, not next to this test in the build tree.
    if (argc != 2) { std::fprintf(stderr, "usage: device_categories_test SHARE_DIR\n"); return 2; }
    const QDir share(QString::fromLocal8Bit(argv[1]));
    const QString dl = share.filePath(QStringLiteral("fusecraft.dl"));
    const QString cat = share.filePath(QStringLiteral("fusecraft.cat"));

    DeviceLibrary lib;
    QString error;
    check(lib.loadLibrary(dl, &error), qPrintable(error));
    check(lib.devices().size() > 700, "fusecraft.dl lists its devices");
    check(lib.loadCategories(cat, &error), qPrintable(error));

    // Every device is named by the file, so none is in the fallback group
    int unnamed = 0;
    for (const DeviceInfo &dev : lib.devices()) {
        if (dev.categoryOrder >= 100000) {
            std::fprintf(stderr, "not in fusecraft.cat: %s\n", qPrintable(dev.mnemonic));
            ++unnamed;
        }
    }
    check(unnamed == 0, "fusecraft.cat names every device of fusecraft.dl");

    // Each device lands in exactly one category
    const QStringList cats = lib.categories();
    check(cats.value(0) == QStringLiteral("All Devices") && cats.value(1) == QStringLiteral("Atmel") &&
              cats.value(2) == QStringLiteral("GAL") && cats.value(3) == QStringLiteral("PAL"),
          "categories in file order");
    check(!cats.contains(QStringLiteral("CUPL Extended")), "no CUPL Extended group");
    qsizetype listed = 0;
    for (const QString &c : cats.mid(1)) {
        listed += lib.filterDevices(c, DeviceLibrary::PackageFilter::All, QString()).size();
    }
    check(listed == lib.devices().size(), "every device in exactly one category");
    check(lib.filterDevices(QString(), DeviceLibrary::PackageFilter::All, QString()).size() ==
              lib.devices().size(), "All Devices lists every device");

    const DeviceInfo g22lcc = lib.findDevice(QStringLiteral("g22v10lcc"));
    check(g22lcc.category == QStringLiteral("GAL") && g22lcc.packageGroup == QStringLiteral("LCC / PLCC"),
          "g22v10lcc is a GAL in the LCC / PLCC list");
    const DeviceInfo f1502 = lib.findDevice(QStringLiteral("f1502plcc44"));
    check(f1502.category == QStringLiteral("Atmel") && f1502.packageGroup == QStringLiteral("DIP / Standard"),
          "f1502plcc44 is an Atmel part in the standard list");
    check(lib.findDevice(QStringLiteral("xc9536xlvq44")).category == QStringLiteral("Xilinx"),
          "xc9536xlvq44 is a Xilinx part");
    check(lib.findDevice(QStringLiteral("epm7128stqfp100")).category == QStringLiteral("Altera"),
          "epm7128stqfp100 is an Altera part");

    // Lookup: fusecraft.cat first, then lincupl.cat (its LinCUPL name),
    // Atmel.cat only without either
    QTemporaryDir tmp;
    check(tmp.isValid(), "temporary directory");
    qunsetenv("FUSECRAFT_SHARE");
    const QDir data(tmp.filePath(QStringLiteral("share/fusecraft")));
    check(QDir().mkpath(data.path()), "create share/fusecraft");
    const QString atmelCat = data.filePath(QStringLiteral("Atmel.cat"));
    const QString ownCat = data.filePath(QStringLiteral("fusecraft.cat"));
    const QString oldCat = data.filePath(QStringLiteral("lincupl.cat"));
    check(writeFile(atmelCat, "GAL:\r\ng16v8,\r\ng22v10\r\n|\r\ng22v10lcc;\r\n\r\nOther:\r\nvirtual;\r\n"),
          "write Atmel.cat");
    check(QFile::copy(cat, ownCat), "copy fusecraft.cat");
    check(QFile::copy(cat, oldCat), "copy fusecraft.cat as lincupl.cat");
    const QString previous = QDir::currentPath();
    QDir::setCurrent(tmp.path());
    check(canonical(ToolPaths::findDeviceCategories()) == canonical(ownCat),
          "fusecraft.cat is preferred to lincupl.cat and Atmel.cat");
    check(QFile::remove(ownCat), "remove fusecraft.cat");
    check(canonical(ToolPaths::findDeviceCategories()) == canonical(oldCat),
          "lincupl.cat is used without fusecraft.cat");
    check(QFile::remove(oldCat), "remove lincupl.cat");
    const QString fallback = ToolPaths::findDeviceCategories();
    check(canonical(fallback) == canonical(atmelCat), "Atmel.cat is used without fusecraft.cat and lincupl.cat");
    QDir::setCurrent(previous);

    check(lib.loadCategories(fallback, &error), qPrintable(error));
    const DeviceInfo g16 = lib.findDevice(QStringLiteral("g16v8"));
    check(g16.category == QStringLiteral("GAL") && g16.packageGroup == QStringLiteral("DIP / Standard"),
          "Atmel.cat maps g16v8 to GAL / DIP");
    check(lib.findDevice(QStringLiteral("g22v10lcc")).packageGroup == QStringLiteral("LCC / PLCC"),
          "Atmel.cat maps g22v10lcc to LCC / PLCC");
    const DeviceInfo xc = lib.findDevice(QStringLiteral("xc9536xlvq44"));
    check(xc.category == QStringLiteral("Other") && xc.categoryOrder >= 100000,
          "a device Atmel.cat does not name falls back to Other");

    if (failures) return 1;
    std::printf("%lld devices in %lld categories\n", static_cast<long long>(lib.devices().size()),
                static_cast<long long>(cats.size() - 1));
    return 0;
}
