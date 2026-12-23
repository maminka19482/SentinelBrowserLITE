#include "browser.h"
#include "file_actions.h"
#include <shellapi.h>
#include <shlobj.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(OleInitialize(nullptr))) return 1;
    int code = 1;
    try {
        int count = 0;
        auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
        std::vector<sbl::Text> args;
        sbl::Path profile;
        for (int i = 1; i < count; ++i) args.emplace_back(argv[i]);
        LocalFree(argv);
        if (args.size() >= 2 && args[0] == L"--profile") {
            profile = args[1];
            args.erase(args.begin(), args.begin()+2);
        }
        if (!args.empty() && args[0] == L"--webp") {
            const bool ok = sbl::webp_cli(args);
            OleUninitialize();
            return ok ? 0 : 2;
        }
        if (profile.empty()) {
            PWSTR dir = nullptr;
            if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &dir))) throw std::runtime_error("profile");
            profile = sbl::Path(dir) / L"SentinelBrowserLITE";
            CoTaskMemFree(dir);
        }
        profile = std::filesystem::absolute(profile);
        std::filesystem::create_directories(profile);
        code = sbl::Browser(profile).run(show, args);
    } catch (...) {
        MessageBoxW(nullptr, L"Sentinel could not start. Check that the profile folder is writable.",
                    L"Sentinel Browser Lite", MB_ICONERROR);
    }
    OleUninitialize();
    return code;
}
