#pragma once
#include <QString>

namespace SelfTest {

// Runs headless verification of .dl parsing, device categories, the error catalog,
// CUPL highlighting, wizards, QProcess compilation/simulation, output tabs,
// and diagnostic navigation. Returns 0 on success, non-zero on failure.
int run();
#ifdef FUSECRAFT_APP_STORE
int runSandboxWorkflow(const QString &folder, bool restoreOnly);
int runSandboxFileWorkflow(const QString &file);
#endif

} // namespace SelfTest
