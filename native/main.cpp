#include "app_model.h"
#include "graph_canvas.h"
#include "gqs_export.h"
#include "gqs_import.h"
#include "mini_json.h"
#include "polar_scope.h"
#include "relation_utils.h"
#include "gq_c.h"
#include "payload.h"
#include "ui_theme.h"
#include "utf8_io.h"

#include "examples.hpp"

#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "app_state.h"

// Per-monitor v2 awareness keeps the sidebar crisp when the window moves to a
// display with a different scale factor; the older system-DPI flag is the
// fallback for Windows versions that lack the API.
void enableDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        typedef BOOL(WINAPI * SetContextFn)(HANDLE);
        void *raw = reinterpret_cast<void *>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        auto setContext = reinterpret_cast<SetContextFn>(raw);
        if (setContext && setContext(reinterpret_cast<HANDLE>(-4))) // PER_MONITOR_AWARE_V2
            return;
    }
    SetProcessDPIAware();
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    // The single-file build unpacks libflint-24.dll before anything can call
    // into it; the delay-load import keeps the loader from asking earlier.
    payload::prepare();
    enableDpiAwareness();
    g.instance = instance;
    std::wstring openPath;
    std::wstring exportPath;
    std::wstring exportBatchPath;
    std::wstring exportDir = L".";
    std::wstring exportReportPath;
    std::wstring gqsSavePath;
    std::wstring jsonSavePath;
    int exportWidth = 1600;
    int exportHeight = 1200;
    int exportDepth = 16;
    int exportAA = 2;
    bool exportRangeSet = false;
    bool exportOptionSet = false;
    bool exportTransparent = false;
    bool printView = false;
    double exportXmin = 0.0, exportXmax = 0.0, exportYmin = 0.0, exportYmax = 0.0;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            const std::wstring arg = argv[i];
            if (arg == L"--open" && i + 1 < argc)
                openPath = argv[++i];
            else if (arg == L"--export" && i + 1 < argc)
                exportPath = argv[++i];
            else if (arg == L"--export-batch" && i + 1 < argc)
                exportBatchPath = argv[++i];
            else if (arg == L"--export-dir" && i + 1 < argc)
                exportDir = argv[++i];
            else if (arg == L"--width" && i + 1 < argc)
                exportWidth = std::clamp(_wtoi(argv[++i]), 64, 8192);
            else if (arg == L"--height" && i + 1 < argc)
                exportHeight = std::clamp(_wtoi(argv[++i]), 64, 8192);
            else if (arg == L"--export-depth" && i + 1 < argc) {
                exportDepth = std::clamp(_wtoi(argv[++i]), 4, 28);
                exportOptionSet = true;
            }
            else if (arg == L"--export-aa" && i + 1 < argc) {
                exportAA = std::clamp(_wtoi(argv[++i]), 1, 4);
                exportOptionSet = true;
            }
            else if (arg == L"--export-timeout" && i + 1 < argc) {
                g.exportTimeoutMs = std::max(0, _wtoi(argv[++i]));
                exportOptionSet = true;
            }
            else if (arg == L"--export-report" && i + 1 < argc) {
                exportReportPath = argv[++i];
                exportOptionSet = true;
            }
            else if (arg == L"--save-gqs" && i + 1 < argc)
                gqsSavePath = argv[++i];
            else if (arg == L"--export-transparent") {
                exportTransparent = true;
                exportOptionSet = true;
            }
            else if (arg == L"--save-json" && i + 1 < argc)
                jsonSavePath = argv[++i];
            else if (arg == L"--print-view")
                printView = true;
            else if (arg == L"--export-range") {
                if (i + 4 >= argc) {
                    std::fprintf(stderr,
                                 "error: --export-range needs xmin xmax ymin ymax\n");
                    return 2;
                }
                exportXmin = _wtof(argv[++i]);
                exportXmax = _wtof(argv[++i]);
                exportYmin = _wtof(argv[++i]);
                exportYmax = _wtof(argv[++i]);
                exportRangeSet = true;
                exportOptionSet = true;
            }
            else if (!arg.empty() && arg[0] != L'-' && openPath.empty())
                openPath = arg;
        }
        LocalFree(argv);
    }
    // Export options on their own would silently open a window and wait
    // forever; refuse instead of looking hung.
    if (exportOptionSet && exportPath.empty() && exportBatchPath.empty() &&
        !printView) {
        std::fprintf(stderr,
                     "error: an export option was given without --export <png> "
                     "or --export-batch <dir>\n"
                     "usage: GrafeqReborn.exe [file.gqjson|file.gqs] --export out.png "
                     "[--export-batch list] [--export-dir dir] "
                     "[--export-range xmin xmax ymin ymax] [--width w] [--height h] "
                     "[--export-depth d] [--export-aa n] [--export-timeout ms] "
                     "[--export-report path] | --save-gqs out.gqs | "
                     "[--export-transparent] "
                     "--save-json out.gqjson | --print-view\n");
        return 2;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = instance;
    // Large and small icon both come from the resource so the title bar, the
    // taskbar and Alt-Tab agree, and each size is the one Windows asked for
    // instead of a resampled large bitmap.
    wc.hIcon = reinterpret_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(kAppIconId),
                                                 IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
    wc.hIconSm = reinterpret_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(kAppIconId), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    if (!wc.hIcon)
        wc.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kMainClass;
    RegisterClassExW(&wc);

    // Open at a comfortable size for the current display instead of a fixed
    // 1280x860 that looks cramped on a 150% monitor.
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int workW = std::max(960, int(work.right - work.left));
    const int workH = std::max(640, int(work.bottom - work.top));
    const int winW = std::min(workW - 48, std::max(1240, workW * 86 / 100));
    const int winH = std::min(workH - 48, std::max(840, workH * 86 / 100));
    const int winX = work.left + (workW - winW) / 2;
    const int winY = work.top + (workH - winH) / 2;
    HWND hwnd = CreateWindowExW(0, kMainClass, kTitle,
                                WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                winX, winY, winW, winH,
                                nullptr, nullptr, instance, nullptr);
    if (!hwnd)
        return 1;
    ACCEL accels[] = {
        {FCONTROL | FVIRTKEY, 'N', CMD_NEW},
        {FCONTROL | FVIRTKEY, 'O', CMD_OPEN},
        {FCONTROL | FVIRTKEY, 'S', CMD_SAVE},
        {FCONTROL | FSHIFT | FVIRTKEY, 'S', CMD_SAVEAS},
        {FCONTROL | FVIRTKEY, 'E', CMD_EXPORT},
        {FCONTROL | FSHIFT | FVIRTKEY, 'C', CMD_COPYIMAGE},
        {FCONTROL | FVIRTKEY, 'P', CMD_PRINT},
        {FVIRTKEY, VK_ADD, CMD_ZOOMIN},
        {FVIRTKEY, VK_SUBTRACT, CMD_ZOOMOUT},
    };
    g.accel = CreateAcceleratorTableW(accels, int(sizeof(accels) / sizeof(accels[0])));
    const bool headless =
        !exportPath.empty() || !exportBatchPath.empty() ||
        !gqsSavePath.empty() || !jsonSavePath.empty() ||
        printView;
    ShowWindow(hwnd, headless ? SW_HIDE : show);
    UpdateWindow(hwnd);
    // New documents use standard binding; loadJson() overrides this from the
    // file's bindingNormal flag.
    gq_set_binding_mode(1);
    if (!openPath.empty()) {
        std::string error;
        const std::string openExt = lowerExtension(toUtf8(openPath));
        const bool ok = (openExt == ".gqs" || openExt == ".gqf")
                            ? openGqs(toUtf8(openPath), error)
                            : loadJson(toUtf8(openPath), error);
        if (!ok) {
            // A headless run has no window to show the reason in, so the
            // diagnostic goes to stderr and the exit code stays 1.
            std::fprintf(stderr, "could not open %s: %s\n",
                         toUtf8(openPath).c_str(), error.c_str());
            if (headless) {
                DestroyWindow(hwnd);
                return 1;
            }
            MessageBoxW(hwnd, (L"Could not open file:\n" + toWide(error)).c_str(),
                        kTitle, MB_ICONERROR | MB_OK);
        }
    }
    if (printView) {
        // Print the view the document asks for, so a headless
        // render can be produced at exactly the box the file describes.
        std::printf("%.17g %.17g %.17g %.17g\n", g.doc.xmin, g.doc.xmax,
                    g.doc.ymin, g.doc.ymax);
        DestroyWindow(hwnd);
        return 0;
    }
    if (!jsonSavePath.empty()) {
        // Headless round trip: lets the test suite and scripts read a
        // document, save it again and compare what came out.
        const bool ok = saveJson(toUtf8(jsonSavePath));
        if (!ok)
            std::fprintf(stderr, "could not write json: %s\n",
                         toUtf8(jsonSavePath).c_str());
        DestroyWindow(hwnd);
        return ok ? 0 : 1;
    }
    if (!gqsSavePath.empty()) {
        const std::wstring notice = gqsExtensionNotice(g.doc, false);
        if (!notice.empty())
            std::fprintf(stderr, "warning: %s\n", toUtf8(notice).c_str());
        std::string error;
        const bool ok = writeCurrentGqs(toUtf8(gqsSavePath), error);
        if (!ok)
            std::fprintf(stderr, "could not export gqs: %s\n", error.c_str());
        DestroyWindow(hwnd);
        return ok ? 0 : 1;
    }
    if (headless) {
        if (!exportBatchPath.empty()) {
            // Batch export over a list of viewports (P3-3): one line per view,
            // `name x0 x1 y0 y1`; each becomes <dir>/<name>.png.
            const std::filesystem::path dir =
                pathFromUtf8(toUtf8(exportDir));
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            std::string batchError;
            std::string batchText;
            if (!readFileUtf8(toUtf8(exportBatchPath), batchText, batchError)) {
                std::fprintf(stderr, "could not read the batch list: %s\n",
                             batchError.c_str());
                DestroyWindow(hwnd);
                return 2;
            }
            bool allOk = true;
            std::string report;
            std::istringstream in(batchText);
            std::string line;
            int count = 0;
            while (std::getline(in, line)) {
                const std::string trimmed = trim(line);
                if (trimmed.empty() || trimmed[0] == '#')
                    continue;
                std::istringstream fields(trimmed);
                std::string name;
                double x0 = 0, x1 = 0, y0 = 0, y1 = 0;
                if (!(fields >> name >> x0 >> x1 >> y0 >> y1) ||
                    !(x1 > x0) || !(y1 > y0) ||
                    name.find('/') != std::string::npos ||
                    name.find('\\') != std::string::npos) {
                    std::fprintf(stderr, "bad batch line: %s\n", trimmed.c_str());
                    allOk = false;
                    report += "error bad line: " + trimmed + "\n";
                    continue;
                }
                RenderSettings settings;
                settings.useViewBox = false;
                settings.xmin = x0;
                settings.xmax = x1;
                settings.ymin = y0;
                settings.ymax = y1;
                settings.width = exportWidth;
                settings.height = exportHeight;
                settings.timeoutMs = g.exportTimeoutMs;
                settings.maxDepth = exportDepth;
                settings.antialias = exportAA;
                settings.transparentBackground = exportTransparent;
                const std::string outPath = toUtf8(dir / (name + ".png"));
                RenderSummary summary;
                RenderError error;
                const bool ok = exportGraphPng(g.doc, settings, outPath, &error,
                                               &summary);
                if (!ok) {
                    allOk = false;
                    const char *reason = gq_strerror(error.code);
                    std::fprintf(stderr, "could not export %s: %s: %s\n",
                                 outPath.c_str(), reason, error.message.c_str());
                    report += std::string("error ") + reason + ": " +
                              error.message + "\n";
                } else {
                    char buf[512];
                    std::snprintf(buf, sizeof(buf),
                                  "%s %dx%d aa=%d depth=%d true=%d partial=%d "
                                  "uncertain=%d stop=%s evals=%llu %.0f ms\n",
                                  name.c_str(), summary.width, summary.height,
                                  summary.antialias, summary.max_depth_reached,
                                  summary.pixels_true, summary.pixels_partial,
                                  summary.pixels_uncertain,
                                  summary.stop_text.c_str(), summary.eval_count,
                                  summary.ms);
                    report += buf;
                    std::fputs(buf, stdout);
                }
                ++count;
            }
            if (count == 0) {
                std::fprintf(stderr, "the batch list has no views\n");
                allOk = false;
            }
            if (!exportReportPath.empty() &&
                !writeFileUtf8(toUtf8(exportReportPath), report))
                std::fprintf(stderr, "could not write the export report\n");
            DestroyWindow(hwnd);
            return allOk ? 0 : 1;
        }
        RenderSettings settings;
        settings.useViewBox = !exportRangeSet;
        settings.xmin = exportXmin;
        settings.xmax = exportXmax;
        settings.ymin = exportYmin;
        settings.ymax = exportYmax;
        settings.width = exportWidth;
        settings.height = exportHeight;
        settings.timeoutMs = g.exportTimeoutMs;
        settings.maxDepth = exportDepth;
        settings.antialias = exportAA;
        settings.transparentBackground = exportTransparent;
        RenderSummary summary;
        RenderError error;
        const bool ok = exportGraphPng(g.doc, settings, toUtf8(exportPath), &error,
                                       &summary);
        // A machine-readable report so a build can be checked without opening
        // the PNG: every export states how exact it is, and why it stopped.
        // The window is a GUI subsystem program, so stdout only exists when the
        // caller redirected it; --export-report always lands in a file.
        std::string report;
        if (!ok) {
            const char *reason = gq_strerror(error.code);
            std::fprintf(stderr, "could not export png: %s: %s\n", reason,
                         error.message.c_str());
            report = std::string("error ") + reason + ": " + error.message + "\n";
        } else {
            char line[512];
            std::snprintf(line, sizeof(line),
                          "png %dx%d aa=%d depth=%d true=%d partial=%d uncertain=%d "
                          "stop=%s evals=%llu %.0f ms\n",
                          summary.width, summary.height, summary.antialias,
                          summary.max_depth_reached, summary.pixels_true,
                          summary.pixels_partial, summary.pixels_uncertain,
                          summary.stop_text.c_str(), summary.eval_count,
                          summary.ms);
            report = line;
            std::fputs(line, stdout);
        }
        if (!exportReportPath.empty() &&
            !writeFileUtf8(toUtf8(exportReportPath), report))
            std::fprintf(stderr, "could not write the export report\n");
        DestroyWindow(hwnd);
        return ok ? 0 : 1;
    }
    scheduleRender();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (g.accel && TranslateAcceleratorW(hwnd, g.accel, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (g.accel)
        DestroyAcceleratorTable(g.accel);
    if (g.font)
        DeleteObject(g.font);
    return int(msg.wParam);
}
