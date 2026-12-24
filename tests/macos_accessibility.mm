// SPDX-License-Identifier: BSD-2-Clause
#include "../src/gui/common/qt_macos_accessibility.h"

#include <QAccessible>
#include <QApplication>
#include <QListWidget>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#import <AppKit/AppKit.h>
#import <objc/runtime.h>

#include <cstdio>
#include <utility>
#include <vector>

// Query Qt's Cocoa bridge directly, as an accessibility client does. The
// test uses the loaded plugin's class rather than linking its private API.
@interface NSObject (FuseCraftAccessibilityTest)
+ (id)elementWithId:(QAccessible::Id)accessibleId;
- (NSArray *)accessibilitySelectedChildren;
- (NSArray *)accessibilityChildren;
@end

static bool checkSelection(QAbstractItemView &view)
{
    auto *iface = QAccessible::queryAccessibleInterface(&view);
    if (!iface || !iface->selectionInterface()) return false;
    const auto tableId = QAccessible::uniqueId(iface);
    std::vector<std::pair<QAccessible::Id, QAccessibleInterface *>> selected;
    for (auto *cell : iface->selectionInterface()->selectedItems())
        selected.emplace_back(QAccessible::uniqueId(cell), cell);
    if (selected.empty()) return false;
    Class cls = NSClassFromString(@"QMacAccessibilityElement");
    if (!cls || ![cls respondsToSelector:@selector(elementWithId:)]) return false;
    @autoreleasepool {
        id native = [cls elementWithId:tableId];
        // Materialize synthetic rows and their cells before asking for
        // selected items. Replacing those wrappers must not delete Qt IDs.
        for (id row in [native accessibilityChildren])
            if ([row respondsToSelector:@selector(accessibilityChildren)])
                [row accessibilityChildren];
        for (int i = 0; i < 3; ++i)
            [native accessibilitySelectedChildren];
    }
    if (QAccessible::accessibleInterface(tableId) != iface) return false;
    for (const auto &cell : selected)
        if (QAccessible::accessibleInterface(cell.first) != cell.second) return false;
    return true;
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    if (app.platformName() != QStringLiteral("cocoa")) {
        std::fprintf(stderr, "This regression requires the native Cocoa platform.\n");
        return 77;
    }
    if (!app.arguments().contains(QStringLiteral("--without-workaround")))
        installMacAccessibilityWorkaround();
    QAccessible::setActive(true);
    for (int cycle = 0; cycle < 25; ++cycle) {
        @autoreleasepool {
            QWidget window;
            QVBoxLayout layout(&window);
            QTreeWidget tree;
            QTableWidget table(6, 3);
            QListWidget list;
            tree.setColumnCount(3);
            for (int row = 0; row < 6; ++row) {
                new QTreeWidgetItem(&tree, {QString::number(row), "Device", "Ready"});
                list.addItem(QStringLiteral("Signal %1").arg(row));
                for (int col = 0; col < 3; ++col)
                    table.setItem(row, col, new QTableWidgetItem(QString::number(row * 3 + col)));
            }
            for (auto *view : {static_cast<QAbstractItemView *>(&tree),
                               static_cast<QAbstractItemView *>(&table),
                               static_cast<QAbstractItemView *>(&list)}) {
                view->setSelectionMode(QAbstractItemView::ExtendedSelection);
                layout.addWidget(view);
            }
            window.resize(640, 720);
            window.show();
            app.processEvents();
            for (int pass = 0; pass < 3; ++pass) {
                for (auto *view : {static_cast<QAbstractItemView *>(&tree),
                                   static_cast<QAbstractItemView *>(&table),
                                   static_cast<QAbstractItemView *>(&list)}) {
                    view->selectAll();
                    if (!checkSelection(*view)) {
                        std::fprintf(stderr, "Lost accessible interface: cycle %d, pass %d, %s\n",
                                     cycle, pass, view->metaObject()->className());
                        return 1;
                    }
                    view->clearSelection();
                }
                new QTreeWidgetItem(&tree, {"Added", "Target", "Ready"});
                table.insertRow(table.rowCount());
                list.addItem(QStringLiteral("Added signal"));
                app.processEvents();
            }
            window.hide();
        }
        app.processEvents();
    }
    std::puts("Native accessibility ownership checks passed (25 cycles).");
    return 0;
}
