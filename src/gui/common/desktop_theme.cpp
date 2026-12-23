#include "desktop_theme.h"
#include "environment.h"

#include <QActionGroup>
#include <QApplication>
#include <QEvent>
#include <QMenu>
#include <QPalette>
#include <QSettings>
#include <QStyleHints>

namespace {
QString appliedMode;
bool nativeDark = false;

bool systemIsDark() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#else
    return nativeDark;
#endif
}
QString settingsName() {
    const QString profile = fusecraftEnvironment("FUSECRAFT_SETTINGS_PROFILE");
    return profile.isEmpty() ? QStringLiteral("Appearance")
                             : QStringLiteral("Appearance-%1").arg(profile);
}

QString appearance() {
    return QSettings(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("FuseCraft"), settingsName())
        .value(QStringLiteral("mode"), QStringLiteral("system")).toString();
}

void applyAppearance() {
    const QString mode = appearance();
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // Native controls need the same appearance as the workspace palette.
    // Unknown releases the override when returning to the system setting.
    QGuiApplication::styleHints()->setColorScheme(
        mode == QStringLiteral("dark") ? Qt::ColorScheme::Dark :
        mode == QStringLiteral("light") ? Qt::ColorScheme::Light : Qt::ColorScheme::Unknown);
#endif
    const bool dark = mode == QStringLiteral("dark") ||
        (mode != QStringLiteral("light") && systemIsDark());
    const QColor window(dark ? "#18212a" : "#f3f5f7");
    const QColor base(dark ? "#111921" : "#ffffff");
    const QColor raised(dark ? "#23303c" : "#e9eef2");
    const QColor alternate(dark ? "#151f28" : "#f7f9fb");
    const QColor text(dark ? "#e1e8ef" : "#243445");
    const QColor muted(dark ? "#91a3b5" : "#65788a");
    const QColor border(dark ? "#2a3947" : "#d9e1e8");
    const QColor accent(dark ? "#83d8cd" : "#147d75");
    const QColor primary(dark ? "#245951" : "#d5eeea");
    const QColor selected(dark ? "#294e55" : "#dcefeb");
    QPalette p;
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, alternate);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, raised);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::Highlight, selected);
    p.setColor(QPalette::HighlightedText, text);
    p.setColor(QPalette::Link, accent);
    p.setColor(QPalette::LinkVisited, accent);
    p.setColor(QPalette::PlaceholderText, muted);
    p.setColor(QPalette::ToolTipBase, raised);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Mid, border);
    p.setColor(QPalette::Dark, border);
    p.setColor(QPalette::Light, raised);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, muted);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    p.setColor(QPalette::Accent, accent);
#endif
    qApp->setPalette(p);

    // Keep native menus, file panels, focus behavior and scrollbars. Only
    // workspace surfaces and controls receive the shared visual treatment.
    QString css = QStringLiteral(R"(
        QMainWindow, QDialog { background: @window; }
        QMainWindow::separator { background: @border; width: 1px; height: 1px; }
        QToolBar { background: @window; border: none;
                   border-bottom: 1px solid @border; padding: 6px 10px; spacing: 6px; }
        QToolBar::separator { background: @border; width: 1px; margin: 6px 5px; }
        QToolBar QToolButton { border: 1px solid transparent; border-radius: 6px;
                              padding: 6px 9px; color: @text; }
        QToolBar QToolButton:hover { background: @raised; }
        QToolBar QToolButton:pressed, QToolBar QToolButton:checked { background: @selected; }
        QToolButton[primary="true"], QPushButton[primary="true"] {
            background: @primary; color: @text; border: 1px solid @accent;
            border-radius: 6px; padding: 7px 14px; font-weight: 600; }
        QToolButton[primary="true"]:hover, QPushButton[primary="true"]:hover {
            background: @accentHover; }
        QToolButton[primary="true"]:disabled, QPushButton[primary="true"]:disabled {
            background: @raised; color: @muted; border-color: @border; }
        QToolButton:focus, QPushButton:focus { border: 1px solid @accent; }
        QTabWidget::pane { border: none; }
        QTabBar { background: @window; }
        QTabBar::tab { color: @muted; padding: 9px 16px; background: transparent;
                      border: none; border-bottom: 2px solid transparent; }
        QTabBar::tab:selected { color: @text; background: @base;
                               border-bottom: 2px solid @accent; }
        QTabBar::tab:hover:!selected { background: @raised; color: @text; }
        QToolButton#TabCloseButton { border: none; padding: 0; border-radius: 4px; }
        QToolButton#TabCloseButton:hover { background: @raised; }
        QDockWidget::title { background: @window; color: @muted;
                            padding: 9px 12px; border-bottom: 1px solid @border; }
        QTreeView, QListView, QTableView { border: none; outline: 0;
            background: @base; alternate-background-color: @alternate; }
        QTreeView::item, QListView::item { padding: 5px 4px; }
        QTreeView::item:selected, QListView::item:selected { background: @selected; color: @text; }
        QHeaderView::section { background: @window; color: @muted; border: none;
                              border-bottom: 1px solid @border; padding: 6px 8px; }
        QPlainTextEdit, QTextEdit, QTextBrowser { border: none; background: @base; color: @text; }
        QStatusBar { background: @window; color: @muted;
                     border-top: 1px solid @border; padding: 3px 8px; }
        QStatusBar::item { border: none; }
        QStatusBar QLabel { color: @muted; padding: 0 5px; }
        QFrame#WorkspaceHeader { background: @window; border-bottom: 1px solid @border; }
        QLabel#WorkspaceTitle { color: @text; font-size: 16px; font-weight: 600; }
        QLabel#WorkspaceSubtitle { color: @muted; }
        QLabel#StatusBadge { background: @raised; color: @text;
                            border-radius: 5px; padding: 5px 10px; }
        QLabel#StatusBadge[tone="success"], QLabel#StatusBadge[state="success"] { color: @accent; }
        QLabel#StatusBadge[tone="error"], QLabel#StatusBadge[state="error"] { color: @error; }
        QLabel#StatusBadge[state="running"] { color: @accent; }
        QLabel#StatusBadge[state="warning"] { color: @warning; }
        QFrame#WelcomeCard { background: @base; border: 1px solid @border; border-radius: 12px; }
        QSplitter::handle { background: @border; }
    )");
    // Replace longer names first so @accent does not consume @accentHover.
    css.replace(QStringLiteral("@accentHover"), primary.lighter(110).name());
    css.replace(QStringLiteral("@primary"), primary.name());
    css.replace(QStringLiteral("@alternate"), alternate.name());
    css.replace(QStringLiteral("@selected"), selected.name());
    css.replace(QStringLiteral("@window"), window.name());
    css.replace(QStringLiteral("@raised"), raised.name());
    css.replace(QStringLiteral("@border"), border.name());
    css.replace(QStringLiteral("@accent"), accent.name());
    css.replace(QStringLiteral("@muted"), muted.name());
    css.replace(QStringLiteral("@text"), text.name());
    css.replace(QStringLiteral("@base"), base.name());
    css.replace(QStringLiteral("@error"), dark ? "#ff9999" : "#b93e46");
    css.replace(QStringLiteral("@warning"), dark ? "#e9c180" : "#906223");
    appliedMode = mode;
    qApp->setStyleSheet(css);
}

class AppearanceWatcher final : public QObject {
public:
    explicit AppearanceWatcher(QObject *parent) : QObject(parent) {}
    bool eventFilter(QObject *, QEvent *event) override {
        // Pick up a selection made in the companion process when returning
        // to this application. Each process keeps its own window layout.
        if (event->type() == QEvent::ApplicationActivate && appearance() != appliedMode)
            applyAppearance();
        return false;
    }
};
}

void DesktopTheme::install(QApplication &app) {
    // Separate installations can opt into their own preferences namespace. The
    // environment is inherited by the companion application on handoff.
    const QString profile = fusecraftEnvironment("FUSECRAFT_SETTINGS_PROFILE");
    if (!profile.isEmpty()) {
        const QString display = app.applicationDisplayName();
        app.setApplicationName(app.applicationName() + QLatin1Char('-') + profile);
        app.setApplicationDisplayName(display);
    }
    nativeDark = app.palette().color(QPalette::Base).lightness() < 128;
    applyAppearance();
    app.installEventFilter(new AppearanceWatcher(&app));
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    QObject::connect(app.styleHints(), &QStyleHints::colorSchemeChanged, &app, [] {
        if (appearance() == QStringLiteral("system")) applyAppearance();
    });
#endif
}

void DesktopTheme::addAppearanceMenu(QMenu *parent) {
    auto *menu = parent->addMenu(QStringLiteral("Appearance"));
    menu->setObjectName(QStringLiteral("AppearanceMenu"));
    auto *group = new QActionGroup(menu);
    const QStringList labels{QStringLiteral("System"), QStringLiteral("Light"), QStringLiteral("Dark")};
    for (const QString &label : labels) {
        auto *action = menu->addAction(label);
        action->setData(label.toLower());
        action->setCheckable(true);
        group->addAction(action);
        action->setChecked(action->data().toString() == appearance());
        QObject::connect(action, &QAction::triggered, menu, [action] {
            QSettings(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("FuseCraft"), settingsName())
                .setValue(QStringLiteral("mode"), action->data());
            applyAppearance();
        });
    }
    QObject::connect(menu, &QMenu::aboutToShow, menu, [group] {
        for (auto *action : group->actions())
            action->setChecked(action->data().toString() == appearance());
    });
}

bool DesktopTheme::isDark() {
    return qApp->palette().color(QPalette::Base).lightness() < 128;
}
