#pragma once

// In-app updates of the direct-download Mac app through Sparkle. The feed
// and the EdDSA public key are in the app's Info.plist; Sparkle refuses an
// update that is not signed with the matching private key. Builds without
// Sparkle (other systems, the sandboxed edition, builds outside an app
// bundle) report the updater as unavailable and do nothing.

namespace SoftwareUpdate {

#ifdef FUSECRAFT_HAS_SPARKLE
// True inside an app bundle whose Info.plist names a feed and a key.
bool available();
// Starts the updater: Sparkle asks on the second launch whether to check
// automatically, and from then on checks on its schedule.
void start();
// Checks now and shows the result (menu command).
void checkForUpdates();
bool automaticChecks();
void setAutomaticChecks(bool on);
#else
inline bool available() { return false; }
inline void start() {}
inline void checkForUpdates() {}
inline bool automaticChecks() { return false; }
inline void setAutomaticChecks(bool) {}
#endif

} // namespace SoftwareUpdate
