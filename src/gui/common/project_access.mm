// SPDX-License-Identifier: BSD-2-Clause
#include "project_access.h"
#include "../../shared/macos_project_access.h"

#import <AppKit/AppKit.h>
#import <Security/SecTask.h>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QProcessEnvironment>
#include <QSettings>
#include <QVariantMap>
#include <QSet>
#include <QFile>
#include <QDebug>
#include <fcntl.h>
#include <unistd.h>
#include <vector>
#include <algorithm>

namespace {
struct Grant {
    NSURL *url;
    bool owned;
    bool directory;
};
std::vector<Grant> grants;
bool initialized = false;
QSet<QString> pendingSaves;
const QString settingsKey = QStringLiteral("sandbox/projectFolders");

QString pathOf(NSURL *url) { return QString::fromNSString(url.path); }
NSURL *directoryURL(const QString &path) {
    return [NSURL fileURLWithPath:path.toNSString() isDirectory:YES];
}
QByteArray bytes(NSData *data) {
    return QByteArray(static_cast<const char *>(data.bytes), data.length);
}
bool fail(QWidget *parent, QString *error, bool interactive, const QString &message) {
    if (error) *error = message;
    if (interactive) QMessageBox::warning(parent, QStringLiteral("File Access"), message);
    return false;
}
// The container holds settings and caches.  Users do not see it, so no
// document or build result is written there (App Review guideline 2.4.5):
// files are saved where the user chose in a Save panel or folder picker.
bool inTemporary(const QString &path) {
    return ProjectAccess::containsPath(QString::fromNSString(NSTemporaryDirectory()), path);
}
bool inContainer(const QString &path) {
    return ProjectAccess::containsPath(QString::fromNSString(NSHomeDirectory()), path);
}
bool refusePrivate(QWidget *parent, QString *error, bool interactive, const QString &path) {
    return fail(parent, error, interactive,
                QStringLiteral("%1 is in the app's private storage, which is not shown in the Finder. "
                               "Use Save As to save it in a folder of your choice.").arg(path));
}
bool persist(NSURL *url, bool directory, QString *error) {
    NSError *problem = nil;
    NSData *bookmark = [url bookmarkDataWithOptions:NSURLBookmarkCreationWithSecurityScope
        includingResourceValuesForKeys:nil relativeToURL:nil error:&problem];
    if (!bookmark) {
        if (error) *error = QString::fromNSString(problem.localizedDescription);
        return false;
    }
    QSettings settings;
    QVariantList saved = settings.value(settingsKey).toList();
    const QString path = pathOf(url);
    for (qsizetype i = saved.size(); i-- > 0;)
        if (saved[i].toMap().value(QStringLiteral("path")).toString() == path) saved.removeAt(i);
    saved.append(QVariantMap{{QStringLiteral("path"), path},
                            {QStringLiteral("bookmark"), bytes(bookmark)},
                            {QStringLiteral("directory"), directory}});
    // Keep the most recently authorized files and folders. Live windows retain their
    // scopes until exit, but restarting always leaves space for new grants.
    while (saved.size() > 32) saved.removeFirst();
    settings.setValue(settingsKey, saved);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        if (error) *error = QStringLiteral("Could not remember this file or folder.");
        return false;
    }
    return true;
}

bool granted(const QString &directory, bool writing) {
    for (const Grant &grant : grants) {
        if (ProjectAccess::coversPath(pathOf(grant.url), grant.directory, directory) &&
            [[NSFileManager defaultManager] isReadableFileAtPath:directory.toNSString()] &&
            (!writing || [[NSFileManager defaultManager] isWritableFileAtPath:directory.toNSString()]))
            return true;
    }
    return false;
}

QString selectDirectory(const QString &initial, const QString &required, QWidget *parent) {
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = NO;
    panel.canChooseDirectories = YES;
    panel.canCreateDirectories = YES;
    panel.allowsMultipleSelection = NO;
    panel.prompt = @"Use Folder";
    panel.title = @"Open Project Folder";
    panel.message = @"Choose the project folder containing the design and includes. Build results are saved here.";
    if (!initial.isEmpty()) panel.directoryURL = directoryURL(initial);
    if ([panel runModal] != NSModalResponseOK) return {};
    NSURL *url = panel.URL;
    QString selected = pathOf(url);
    // The open panel starts this scope. Retain it until shutdown, including
    // while compiler jobs and waveform windows still use the directory.
    if (!required.isEmpty() && !ProjectAccess::containsPath(selected, required)) {
        [url stopAccessingSecurityScopedResource];
        fail(parent, nullptr, true, QStringLiteral("Choose the project folder or one of its containing folders."));
        return {};
    }
    QString problem;
    auto existing = std::find_if(grants.begin(), grants.end(), [&](const Grant &grant) {
        return pathOf(grant.url) == selected;
    });
    if ((grants.size() >= 64 && existing == grants.end()) || !persist(url, true, &problem)) {
        [url stopAccessingSecurityScopedResource];
        fail(parent, nullptr, true, problem.isEmpty()
            ? QStringLiteral("Close and reopen the app before opening more project folders.") : problem);
        return {};
    }
    if (existing != grants.end()) {
        if (existing->owned) [existing->url stopAccessingSecurityScopedResource];
        *existing = {url, true, true};
    } else {
        grants.push_back({url, true, true});
    }
    return selected;
}

bool urlIsDirectory(NSURL *url) {
    NSNumber *directory = nil;
    return [url getResourceValue:&directory forKey:NSURLIsDirectoryKey error:nil] && directory.boolValue;
}

bool readableFile(const QString &file, bool writing) {
    const int descriptor = ::open(QFile::encodeName(file).constData(), writing ? O_WRONLY : O_RDONLY);
    if (descriptor < 0) return false;
    ::close(descriptor);
    return !QFileInfo(file).isDir();
}

// Retain only the selected file. Reconstructing its NSURL cannot expand
// the sandbox: bookmark creation and resolution still require OS access.
bool rememberFile(const QString &file, QString *error, bool refresh = false) {
    if (granted(QFileInfo(file).absolutePath(), false) || (!refresh && granted(file, false))) return true;
    NSURL *original = [NSURL fileURLWithPath:file.toNSString() isDirectory:NO];
    NSError *problem = nil;
    NSData *data = [original bookmarkDataWithOptions:NSURLBookmarkCreationWithSecurityScope
        includingResourceValuesForKeys:nil relativeToURL:nil error:&problem];
    if (!data) {
        if (error) *error = QString::fromNSString(problem.localizedDescription);
        return false;
    }
    NSURL *url = [NSURL URLByResolvingBookmarkData:data
        options:NSURLBookmarkResolutionWithSecurityScope | NSURLBookmarkResolutionWithoutUI
        relativeToURL:nil bookmarkDataIsStale:nil error:&problem];
    if (!url || ![url startAccessingSecurityScopedResource]) {
        if (error) *error = QString::fromNSString(problem.localizedDescription);
        return false;
    }
    const bool saved = persist(url, false, error);
    auto existing = std::find_if(grants.begin(), grants.end(), [&](const Grant &grant) {
        return !grant.directory && ProjectAccess::coversPath(pathOf(grant.url), false, file);
    });
    if (!saved || (grants.size() >= 64 && existing == grants.end())) {
        [url stopAccessingSecurityScopedResource];
        return saved;
    }
    if (existing != grants.end()) {
        if (existing->owned) [existing->url stopAccessingSecurityScopedResource];
        *existing = {url, true, false};
    } else {
        grants.push_back({url, true, false});
    }
    return true;
}

bool selectFile(const QString &file, bool writing, QWidget *parent, QString *error) {
    const bool exists = QFileInfo::exists(file);
    NSSavePanel *panel;
    if (writing && !exists) {
        panel = [NSSavePanel savePanel];
        panel.title = @"Save File";
    } else {
        NSOpenPanel *open = [NSOpenPanel openPanel];
        open.canChooseFiles = YES;
        open.canChooseDirectories = NO;
        open.allowsMultipleSelection = NO;
        open.title = @"Open File";
        panel = open;
    }
    panel.directoryURL = directoryURL(QFileInfo(file).absolutePath());
    panel.nameFieldStringValue = QFileInfo(file).fileName().toNSString();
    if ([panel runModal] != NSModalResponseOK) {
        if (error) *error = QStringLiteral("No file was selected.");
        return false;
    }
    if (!ProjectAccess::coversPath(pathOf(panel.URL), false, file)) {
        [panel.URL stopAccessingSecurityScopedResource];
        return fail(parent, error, true, QStringLiteral("Choose %1 to reopen it, or use Save As to save another file.")
                    .arg(QFileInfo(file).fileName()));
    }
    if (writing && !exists) {
        pendingSaves.insert(QDir::cleanPath(QFileInfo(file).absoluteFilePath()));
        // The selected URL's implicit scope remains active until shutdown.
        if (grants.size() >= 64) {
            pendingSaves.remove(QDir::cleanPath(QFileInfo(file).absoluteFilePath()));
            [panel.URL stopAccessingSecurityScopedResource];
            return fail(parent, error, true, QStringLiteral("Close and reopen the app before opening more files."));
        }
        grants.push_back({panel.URL, true, false});
        return true;
    }
    const bool retained = rememberFile(file, error);
    [panel.URL stopAccessingSecurityScopedResource];
    return retained && readableFile(file, writing);
}

}

namespace ProjectAccess {
bool enabled() {
    static const bool sandboxed = [] {
        SecTaskRef task = SecTaskCreateFromSelf(kCFAllocatorDefault);
        if (!task) return false;
        CFTypeRef value = SecTaskCopyValueForEntitlement(task, CFSTR("com.apple.security.app-sandbox"), nullptr);
        const bool active = value && CFEqual(value, kCFBooleanTrue);
        if (value) CFRelease(value);
        CFRelease(task);
        return active;
    }();
    return sandboxed;
}

void initialize() {
    if (initialized || !enabled()) return;
    initialized = true;
    NSArray<NSURL *> *inherited = (__bridge NSArray *)fusecraft_project_access_urls();
    for (NSURL *url in inherited) {
        const bool duplicate = std::any_of(grants.begin(), grants.end(), [&](const Grant &grant) {
            return pathOf(grant.url) == pathOf(url);
        });
        if (!duplicate && grants.size() < 64) grants.push_back({url, false, urlIsDirectory(url)});
    }
    QSettings settings;
    const QVariantList saved = settings.value(settingsKey).toList();
    QVariantList refreshed;
    for (const QVariant &entry : saved.mid(qMax(qsizetype(0), saved.size() - 32))) {
        QVariantMap record = entry.toMap();
        const QByteArray raw = record.value(QStringLiteral("bookmark")).toByteArray();
        if (raw.isEmpty() || raw.size() > 65536) continue;
        NSData *data = [NSData dataWithBytes:raw.constData() length:raw.size()];
        BOOL stale = NO;
        NSURL *url = [NSURL URLByResolvingBookmarkData:data
            options:NSURLBookmarkResolutionWithSecurityScope | NSURLBookmarkResolutionWithoutUI
            relativeToURL:nil bookmarkDataIsStale:&stale error:nil];
        if (url && url.isFileURL && [url startAccessingSecurityScopedResource]) {
            const bool duplicate = std::any_of(grants.begin(), grants.end(), [&](const Grant &grant) {
                return pathOf(grant.url) == pathOf(url);
            });
            if (duplicate || grants.size() >= 64) [url stopAccessingSecurityScopedResource];
            else grants.push_back({url, true, record.contains(QStringLiteral("directory"))
                ? record.value(QStringLiteral("directory")).toBool() : urlIsDirectory(url)});
            if (stale) {
                NSData *updated = [url bookmarkDataWithOptions:NSURLBookmarkCreationWithSecurityScope
                    includingResourceValuesForKeys:nil relativeToURL:nil error:nil];
                if (updated) {
                    record.insert(QStringLiteral("path"), pathOf(url));
                    record.insert(QStringLiteral("bookmark"), bytes(updated));
                }
            }
        }
        refreshed.append(record);
    }
    if (refreshed != saved) settings.setValue(settingsKey, refreshed);
}

void shutdown() {
    for (const Grant &grant : grants)
        if (grant.owned) [grant.url stopAccessingSecurityScopedResource];
    grants.clear();
    pendingSaves.clear();
    initialized = false;
}

bool ensureDirectory(const QString &directory, QWidget *parent, QString *error, bool interactive, bool writing) {
    if (!enabled()) return true;
    initialize();
    const QString path = QDir::cleanPath(QFileInfo(directory).absoluteFilePath());
    if (inTemporary(path)) return true;
    if (inContainer(path)) return writing ? refusePrivate(parent, error, interactive, path) : true;
    if (granted(path, writing)) return true;
    const QString bundle = QString::fromNSString(NSBundle.mainBundle.bundlePath);
    if (containsPath(bundle, path))
        return fail(parent, error, interactive, QStringLiteral("Save a copy of this example in your project folder before compiling or changing it."));
    if (!interactive)
        return fail(parent, error, false, QStringLiteral("Choose the project folder to restore access to %1.").arg(path));
    if (selectDirectory(path, path, parent).isEmpty()) {
        if (error) *error = QStringLiteral("Project folder access was not granted.");
        return false;
    }
    if (!granted(path, writing))
        return fail(parent, error, true, writing ? QStringLiteral("The selected project folder is not readable and writable.")
                    : QStringLiteral("The selected project folder is not readable."));
    return true;
}

bool ensureFile(const QString &file, QWidget *parent, QString *error, bool interactive, bool writing) {
    if (!enabled()) return true;
    initialize();
    const QString path = QDir::cleanPath(QFileInfo(file).absoluteFilePath());
    if (!writing && containsPath(QString::fromNSString(NSBundle.mainBundle.bundlePath), path)) return true;
    if (inTemporary(path)) return true;
    if (inContainer(path)) return writing ? refusePrivate(parent, error, interactive, path) : true;
    if (granted(path, writing) || granted(QFileInfo(path).absolutePath(), writing)) return true;
    if (writing && pendingSaves.contains(path)) return true;
    if (readableFile(path, writing)) {
        QString bookmarkError;
        if (!rememberFile(path, &bookmarkError))
            qWarning().noquote() << "Could not remember selected file:" << bookmarkError;
        return true;
    }
    if (!interactive)
        return fail(parent, error, false, QStringLiteral("Reopen %1 to restore access to it.").arg(path));
    if (writing && readableFile(path, false))
        return fail(parent, error, true, QStringLiteral("This file is read-only. Use Save As to save a copy."));
    return selectFile(path, writing, parent, error);
}

void selectedSaveFile(const QString &file) {
    if (enabled() && !file.isEmpty())
        pendingSaves.insert(QDir::cleanPath(QFileInfo(file).absoluteFilePath()));
}

bool writeFile(const QString &file, const QByteArray &contents, QString *error) {
    NSURL *url = [NSURL fileURLWithPath:file.toNSString() isDirectory:NO];
    NSData *data = [NSData dataWithBytes:contents.constData() length:contents.size()];
    NSFileCoordinator *coordinator = [[NSFileCoordinator alloc] initWithFilePresenter:nil];
    NSError *coordinationError = nil;
    __block NSError *writeError = nil;
    __block BOOL written = NO;
    [coordinator coordinateWritingItemAtURL:url options:NSFileCoordinatorWritingForReplacing
        error:&coordinationError byAccessor:^(NSURL *destination) {
            written = [data writeToURL:destination options:NSDataWritingAtomic error:&writeError];
        }];
    if (!written || coordinationError) {
        if (error) *error = QString::fromNSString((coordinationError ?: writeError).localizedDescription);
        return false;
    }
    pendingSaves.remove(QDir::cleanPath(QFileInfo(file).absoluteFilePath()));
    if (enabled()) {
        QString bookmarkError;
        if (!rememberFile(file, &bookmarkError, true))
            qWarning().noquote() << "Could not remember saved file:" << bookmarkError;
    }
    return true;
}

QString chooseDirectory(QWidget *parent, const QString &initial) {
    initialize();
    const QString folder = selectDirectory(startFolder(initial), {}, parent);
    rememberFolder(folder);
    return folder;
}

bool prepareChild(QProcessEnvironment &environment, QString *error) {
    environment.remove(QStringLiteral("FUSECRAFT_PROJECT_ACCESS"));
    if (!enabled()) return true;
    initialize();
    NSMutableArray<NSURL *> *resources = [NSMutableArray array];
    for (const Grant &grant : grants) [resources addObject:grant.url];
    if (resources.count > 64) {
        if (error) *error = QStringLiteral("Too many files to pass to the helper.");
        return false;
    }
    NSMutableArray<NSData *> *bookmarks = [NSMutableArray array];
    for (NSURL *resource in resources) {
        NSError *problem = nil;
        // Ordinary bookmarks carry an implicit scope to another process.
        NSData *data = [resource bookmarkDataWithOptions:0
            includingResourceValuesForKeys:nil relativeToURL:nil error:&problem];
        if (!data) {
            if (error) *error = QString::fromNSString(problem.localizedDescription);
            return false;
        }
        [bookmarks addObject:data];
    }
    NSData *data = [NSPropertyListSerialization dataWithPropertyList:bookmarks
        format:NSPropertyListBinaryFormat_v1_0 options:0 error:nil];
    NSString *encoded = [data base64EncodedStringWithOptions:0];
    if (!encoded || encoded.length > 262144) {
        if (error) *error = QStringLiteral("Too many project folders to pass to the compiler. Close and reopen the app.");
        return false;
    }
    environment.insert(QStringLiteral("FUSECRAFT_PROJECT_ACCESS"), QString::fromNSString(encoded));
    return true;
}
}
