#pragma once

// Environment variables of FuseCraft and their LinCUPL names, as
// fusecraft_getenv() in src/shared/env.c: the value of `name`
// (FUSECRAFT_...); when it is not set, the variable's name from before the
// rename (LINCUPL_...), with a warning on stderr the first time.  The old
// names go away in 4.0.

#include <QByteArray>
#include <QSet>
#include <QString>
#include <QtGlobal>

#include <cstdio>

inline QString fusecraftEnvironment(const char *name) {
    if (qEnvironmentVariableIsSet(name)) return qEnvironmentVariable(name);
    const QByteArray prefix("FUSECRAFT_");
    const QByteArray current(name);
    if (!current.startsWith(prefix)) return QString();
    const QByteArray legacy = QByteArray("LINCUPL_") + current.mid(prefix.size());
    if (!qEnvironmentVariableIsSet(legacy.constData())) return QString();
    static QSet<QByteArray> warned;
    if (!warned.contains(current)) {
        warned.insert(current);
        std::fprintf(stderr, "warning: %s is deprecated; set %s instead\n", legacy.constData(), name);
    }
    return qEnvironmentVariable(legacy.constData());
}
