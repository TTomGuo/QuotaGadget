#import "MacApp.h"
#include <cstdio>
#include <exception>

using namespace qg;

int main(int argc, char** argv) {
    @autoreleasepool {
        try {
            [NSApplication sharedApplication];
            __attribute__((objc_precise_lifetime)) MacApp* app = [MacApp new];
            std::vector<std::wstring> args;
            std::vector<wchar_t*> pointers;
            for (int i = 0; i < argc; ++i)
                args.push_back(utf8ToWide(argv[i]));
            for (auto& arg : args)
                pointers.push_back(arg.data());
            app->model.emplace(parseAppOptions(argc, pointers.data()));
            [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
            NSApp.delegate = app;
            [NSApp run];
            return 0;
        } catch (const std::exception&) {
            std::fputs("Unable to open QuotaGadget. Check the arguments and settings directory.\n", stderr);
            return 1;
        }
    }
}
