#pragma once

#include <QString>

// The name to suggest as the designer of a new design: the full name of the
// account (macOS, Linux and other Unix systems: the name field of the
// account; Windows: the display name, or the full name of a local account),
// else the login name, else "Engineer". Characters that would end or break
// a header field (';', control characters) are left out.
QString defaultDesignerName();

// The same choice from given account fields, for tests: gecos is a Unix
// name field ("Full Name,Office,Phone,..." where '&' stands for the login
// name with a capital first letter), login the login name.
QString designerNameFrom(const QString &fullName, const QString &login, bool gecos);
