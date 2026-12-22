#include "user_name.h"

#include <QtGlobal>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define SECURITY_WIN32
#include <windows.h>
#include <lm.h>
#include <security.h>
#include <secext.h>
#include <string>
#else
#include <pwd.h>
#include <unistd.h>
#endif

namespace {

// One line of printable text with no ';', which would end the header field.
QString headerSafe(const QString &text)
{
    QString out;
    out.reserve(text.size());
    for (const QChar c : text) {
        if (c == QLatin1Char(';'))
            continue;
        out += (c.isPrint() && c != QChar::LineSeparator && c != QChar::ParagraphSeparator)
                   ? c : QLatin1Char(' ');
    }
    return out.simplified();
}

#ifdef Q_OS_WIN
QString windowsLogin()
{
    wchar_t user[UNLEN + 1];
    DWORD size = UNLEN + 1;
    return GetUserNameW(user, &size) ? QString::fromWCharArray(user) : QString();
}

QString windowsFullName(const QString &login)
{
    // A domain or Microsoft Entra account has a display name.
    ULONG size = 0;
    GetUserNameExW(NameDisplay, nullptr, &size);
    if (size > 0) {
        std::wstring name(size, L'\0');
        if (GetUserNameExW(NameDisplay, name.data(), &size)) {
            name.resize(size);
            const QString display = QString::fromStdWString(name).trimmed();
            if (!display.isEmpty())
                return display;
        }
    }
    // A local account keeps its full name in the account database; level 10
    // needs no administrator rights.
    if (login.isEmpty())
        return QString();
    USER_INFO_10 *info = nullptr;
    QString full;
    if (NetUserGetInfo(nullptr, reinterpret_cast<LPCWSTR>(login.utf16()), 10,
                       reinterpret_cast<LPBYTE *>(&info)) == NERR_Success && info) {
        if (info->usri10_full_name)
            full = QString::fromWCharArray(info->usri10_full_name).trimmed();
    }
    if (info)
        NetApiBufferFree(info);
    return full;
}
#endif

} // namespace

QString designerNameFrom(const QString &fullName, const QString &login, bool gecos)
{
    QString name = fullName;
    if (gecos) {
        name = name.section(QLatin1Char(','), 0, 0);
        if (name.contains(QLatin1Char('&')) && !login.isEmpty()) {
            QString capital = login;
            capital[0] = capital[0].toUpper();
            name.replace(QLatin1Char('&'), capital);
        }
    }
    name = headerSafe(name);
    if (name.isEmpty())
        name = headerSafe(login);
    return name.isEmpty() ? QStringLiteral("Engineer") : name;
}

QString defaultDesignerName()
{
#ifdef Q_OS_WIN
    QString login = windowsLogin();
    if (login.isEmpty())
        login = qEnvironmentVariable("USERNAME");
    return designerNameFrom(windowsFullName(login), login, false);
#else
    QString full, login;
    if (const struct passwd *pw = getpwuid(getuid())) {
        if (pw->pw_gecos)
            full = QString::fromLocal8Bit(pw->pw_gecos);
        if (pw->pw_name)
            login = QString::fromLocal8Bit(pw->pw_name);
    }
    if (login.isEmpty())
        login = qEnvironmentVariable("USER");
    return designerNameFrom(full, login, true);
#endif
}
