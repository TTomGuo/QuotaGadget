// mac — Verify and swap the application bundle extracted from a downloaded disk image.
// Worker thread. Temporary directories and the read-only mount belong to one update attempt.

#include "platform/AppInstall.h"
#include "core/Types.h"
#import <Foundation/Foundation.h>
#include <CommonCrypto/CommonDigest.h>
#include <cerrno>
#include <cstdlib>
#include <signal.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

namespace qg {
namespace {
NSString* nsPath(const std::wstring& path) {
    return [NSString stringWithUTF8String:wideToUtf8(path).c_str()];
}

bool tool(NSString* path, NSArray<NSString*>* args, CancelToken stop = {}) {
    NSTask* task = [NSTask new];
    task.executableURL = [NSURL fileURLWithPath:path];
    task.arguments = args;
    task.standardInput = task.standardOutput = task.standardError = NSFileHandle.fileHandleWithNullDevice;
    if (stop.stop_requested() || ![task launchAndReturnError:nil]) return false;
    const auto deadline = steadyMillis() + 60000;
    while (task.running) {
        if (stop.wait(25) || steadyMillis() >= deadline) {
            if (task.running) kill(task.processIdentifier, SIGKILL);
            [task waitUntilExit];
            return false;
        }
    }
    return task.terminationStatus == 0;
}

struct TempDir {
    NSString* path;

    explicit TempDir(NSString* pattern) {
        std::string bytes(pattern.fileSystemRepresentation);
        path = mkdtemp(bytes.data()) ? [NSString stringWithUTF8String:bytes.c_str()] : nil;
    }

    ~TempDir() {
        if (path) [NSFileManager.defaultManager removeItemAtPath:path error:nil];
    }
};

struct Mount {
    NSString* path;

    ~Mount() {
        if (!tool(@"/usr/bin/hdiutil", @[ @"detach", path ]))
            tool(@"/usr/bin/hdiutil", @[ @"detach", @"-force", path ]);
    }
};
} // namespace

std::wstring installedAppPath() {
    return utf8ToWide(NSBundle.mainBundle.bundlePath.UTF8String);
}

bool sha256(std::string_view bytes, unsigned char (&digest)[32]) {
    return CC_SHA256(bytes.data(), static_cast<CC_LONG>(bytes.size()), digest) != nullptr;
}

AppInstall::~AppInstall() = default;

bool AppInstall::prepare() {
    NSString* bundle = nsPath(target);
    struct statfs fs{};
    return [bundle.pathExtension isEqual:@"app"] && !statfs(bundle.fileSystemRepresentation, &fs) &&
           !(fs.f_flags & MNT_RDONLY) &&
           !access(bundle.stringByDeletingLastPathComponent.fileSystemRepresentation, W_OK);
}

bool AppInstall::replace(std::string_view bytes, CancelToken stop) {
    NSString* bundle = nsPath(target);
    TempDir work([NSTemporaryDirectory() stringByAppendingPathComponent:@"QuotaGadget-XXXXXX"]);
    if (!work.path) return false;
    NSString* dmg = [work.path stringByAppendingPathComponent:@"release.dmg"];
    NSString* mnt = [work.path stringByAppendingPathComponent:@"mnt"];
    NSData* data = [NSData dataWithBytesNoCopy:const_cast<char*>(bytes.data())
                                        length:bytes.size()
                                  freeWhenDone:NO];
    if (![data writeToFile:dmg options:NSDataWritingWithoutOverwriting error:nil] ||
        ![NSFileManager.defaultManager createDirectoryAtPath:mnt
                                 withIntermediateDirectories:NO
                                                  attributes:nil
                                                       error:nil])
        return false;
    Mount mount{mnt};
    if (!tool(@"/usr/bin/hdiutil", @[ @"attach", @"-nobrowse", @"-readonly", @"-mountpoint", mnt, dmg ], stop))
        return false;
    TempDir staged(
        [bundle.stringByDeletingLastPathComponent stringByAppendingPathComponent:@".QuotaGadget.app.new-XXXXXX"]);
    if (!staged.path) return false;
    NSString* source = [mnt stringByAppendingPathComponent:@"QuotaGadget.app"];
    if (!tool(@"/usr/bin/ditto", @[ source, staged.path ], stop)) return false;
    tool(@"/usr/bin/xattr", @[ @"-dr", @"com.apple.quarantine", staged.path ], stop);
    // The staging directory starts with mkdtemp's private mode, but becomes the installed bundle root.
    if (chmod(staged.path.fileSystemRepresentation, 0755)) return false;
    if (!tool(@"/usr/bin/codesign", @[ @"--verify", @"--deep", @"--strict", staged.path ], stop) ||
        stop.stop_requested())
        return false;
    const char* next = staged.path.fileSystemRepresentation;
    const char* live = bundle.fileSystemRepresentation;
    // Swap keeps the old bundle at the path owned by staged. The two-rename fallback must instead
    // transfer cleanup to .old only after publishing the new bundle.
    if (!renamex_np(next, live, RENAME_SWAP)) return true;
    if (errno != ENOTSUP) return false;
    NSString* old = [staged.path stringByAppendingString:@".old"];
    if ([NSFileManager.defaultManager fileExistsAtPath:old] || rename(live, old.fileSystemRepresentation))
        return false;
    if (rename(next, live)) {
        rename(old.fileSystemRepresentation, live);
        return false;
    }
    staged.path = old;
    return true;
}
} // namespace qg
