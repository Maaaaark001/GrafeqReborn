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


struct PolarScopeDialog {
    GraphDoc *doc = nullptr;
    HWND rmin = nullptr, rmax = nullptr, tmin = nullptr, tmax = nullptr;
    bool done = false;
    bool accepted = false;
};

LRESULT CALLBACK polarScopeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto *dlg = reinterpret_cast<PolarScopeDialog *>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_NCCREATE: {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_COMMAND: {
        if (!dlg)
            return 0;
        const int id = LOWORD(wp);
        if (id == IDOK) {
            auto read = [](HWND edit, double &out) {
                const std::string s = trim(windowText(edit));
                if (s.empty())
                    return false;
                char *end = nullptr;
                out = std::strtod(s.c_str(), &end);
                return end && *end == '\0' && std::isfinite(out);
            };
            double rmin, rmax, tmin, tmax;
            if (!read(dlg->rmin, rmin) || !read(dlg->rmax, rmax) ||
                !read(dlg->tmin, tmin) || !read(dlg->tmax, tmax)) {
                MessageBoxW(hwnd,
                    L"Enter four finite numbers: rmin >= 0, rmax >= 0 "
                    L"(0 = automatic disc), theta in degrees.",
                    kTitle, MB_ICONERROR | MB_OK);
                return 0;
            }
            if (rmin < 0.0 || rmax < 0.0 || (rmax > 0.0 && rmax < rmin)) {
                MessageBoxW(hwnd,
                    L"Require rmin >= 0, rmax >= 0, and rmax >= rmin when rmax > 0.",
                    kTitle, MB_ICONERROR | MB_OK);
                return 0;
            }
            dlg->doc->polarRMin = rmin;
            dlg->doc->polarRMax = rmax;
            dlg->doc->polarThetaMin = tmin;
            dlg->doc->polarThetaMax = tmax;
            dlg->accepted = true;
            DestroyWindow(hwnd);
        } else if (id == IDCANCEL) {
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (dlg)
            dlg->done = true;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void choosePolarScope() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = polarScopeProc;
    wc.hInstance = g.instance;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = dialogBrush();
    wc.lpszClassName = kPolarScopeClass;
    RegisterClassW(&wc);

    RECT rc{0, 0, ui::scalePx(380), ui::scalePx(224)};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_DLGMODALFRAME;
    AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    PolarScopeDialog dlg;
    dlg.doc = &g.doc;
    HWND hwnd = CreateWindowExW(
        exStyle, kPolarScopeClass, L"Polar Scope", style, CW_USEDEFAULT,
        CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, g.hwnd, nullptr,
        g.instance, &dlg);
    if (!hwnd)
        return;
    auto add = [&](const wchar_t *cls, const wchar_t *text, DWORD st, int id,
                   int x, int y, int w, int h) {
        HWND child = CreateWindowExW(0, cls, text, st | WS_CHILD | WS_VISIBLE,
                                     ui::scalePx(x), ui::scalePx(y), ui::scalePx(w),
                                     ui::scalePx(h), hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                     g.instance, nullptr);
        SendMessageW(child, WM_SETFONT, WPARAM(g.font), TRUE);
        return child;
    };
    add(L"STATIC", L"r min (0 = origin)", 0, 0, 16, 18, 140, 20);
    dlg.rmin = add(L"EDIT", L"0", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, IDC_PS_RMIN, 170, 14, 180, 22);
    add(L"STATIC", L"r max (0 = automatic)", 0, 0, 16, 52, 140, 20);
    dlg.rmax = add(L"EDIT", L"0", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, IDC_PS_RMAX, 170, 48, 180, 22);
    add(L"STATIC", L"theta min (degrees)", 0, 0, 16, 86, 140, 20);
    dlg.tmin = add(L"EDIT", L"0", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, IDC_PS_TMIN, 170, 82, 180, 22);
    add(L"STATIC", L"theta max (degrees)", 0, 0, 16, 120, 140, 20);
    dlg.tmax = add(L"EDIT", L"360", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, IDC_PS_TMAX, 170, 116, 180, 22);
    add(L"STATIC", L"0 = +x axis, angles increase counter-clockwise; theta may wrap.", 0, 0, 16, 150, 340, 20);
    add(L"GqButton", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 170, 180, 80, 26);
    add(L"GqButton", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL, 260, 180, 80, 26);
    wchar_t buf[64];
    std::swprintf(buf, 64, L"%.8g", g.doc.polarRMin);
    SetWindowTextW(dlg.rmin, buf);
    std::swprintf(buf, 64, L"%.8g", g.doc.polarRMax);
    SetWindowTextW(dlg.rmax, buf);
    std::swprintf(buf, 64, L"%.8g", g.doc.polarThetaMin);
    SetWindowTextW(dlg.tmin, buf);
    std::swprintf(buf, 64, L"%.8g", g.doc.polarThetaMax);
    SetWindowTextW(dlg.tmax, buf);

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    EnableWindow(g.hwnd, FALSE);
    MSG msg{};
    while (!dlg.done) {
        const BOOL r = GetMessageW(&msg, nullptr, 0, 0);
        if (r <= 0) {
            if (r == 0)
                PostQuitMessage(0);
            break;
        }
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g.hwnd, TRUE);
    SetForegroundWindow(g.hwnd);
    if (dlg.accepted) {
        g.doc.polar = true;
        g.doc.modified = true;
        checkMenuState();
        updateViewControls();
        g.canvas.invalidate();
        updateTitle();
        scheduleRender();
    }
}


struct PageSetupDialog {
    double margin = 0.25;
    bool accepted = false;
    bool done = false;
    HWND marginEdit = nullptr;
};

LRESULT CALLBACK pageSetupProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto *dlg = reinterpret_cast<PageSetupDialog *>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_NCCREATE: {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_COMMAND: {
        if (!dlg)
            return 0;
        const int id = LOWORD(wp);
        if (id == IDOK) {
            wchar_t buf[64] = {};
            GetWindowTextW(dlg->marginEdit, buf, 64);
            wchar_t *end = nullptr;
            const double margin = std::wcstod(buf, &end);
            if (end == buf || !std::isfinite(margin) ||
                margin < 0.0 || margin > 4.0) {
                MessageBoxW(hwnd,
                    L"Margin must be a number from 0 to 4 inches.",
                    kTitle, MB_ICONERROR | MB_OK);
                return 0;
            }
            dlg->margin = margin;
            dlg->accepted = true;
            DestroyWindow(hwnd);
        } else if (id == IDCANCEL) {
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (dlg)
            dlg->done = true;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void choosePageSetup() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = pageSetupProc;
    wc.hInstance = g.instance;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = dialogBrush();
    wc.lpszClassName = kPageSetupClass;
    RegisterClassW(&wc);

    RECT rc{0, 0, ui::scalePx(340), ui::scalePx(142)};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_DLGMODALFRAME;
    AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    PageSetupDialog dlg;
    dlg.margin = g.printMarginInches;
    HWND hwnd = CreateWindowExW(
        exStyle, kPageSetupClass, L"Page Setup", style, CW_USEDEFAULT,
        CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, g.hwnd, nullptr,
        g.instance, &dlg);
    if (!hwnd)
        return;
    auto add = [&](const wchar_t *cls, const wchar_t *text, DWORD st, int id,
                   int x, int y, int w, int h) {
        HWND child = CreateWindowExW(0, cls, text, st | WS_CHILD | WS_VISIBLE,
                                     ui::scalePx(x), ui::scalePx(y), ui::scalePx(w),
                                     ui::scalePx(h), hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                     g.instance, nullptr);
        SendMessageW(child, WM_SETFONT, WPARAM(g.font), TRUE);
        return child;
    };
    add(L"STATIC", L"Printer margin (inches, 0..4)", 0, 0, 16, 20, 220, 20);
    dlg.marginEdit = add(L"EDIT", L"0.25", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL,
                         IDC_PG_MARGIN, 240, 16, 70, 22);
    add(L"STATIC", L"Applied when printing the graph view.", 0, 0, 16, 52, 300, 20);
    add(L"GqButton", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 130, 92, 80, 26);
    add(L"GqButton", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL, 220, 92, 80, 26);
    wchar_t buf[64];
    std::swprintf(buf, 64, L"%.4g", g.printMarginInches);
    SetWindowTextW(dlg.marginEdit, buf);

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    EnableWindow(g.hwnd, FALSE);
    MSG msg{};
    while (!dlg.done) {
        const BOOL r = GetMessageW(&msg, nullptr, 0, 0);
        if (r <= 0) {
            if (r == 0)
                PostQuitMessage(0);
            break;
        }
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g.hwnd, TRUE);
    SetForegroundWindow(g.hwnd);
    if (dlg.accepted)
        g.printMarginInches = dlg.margin;
}

// ---- Per-relation style dialog (P3-2) ---------------------------------
struct RelationStyleDialog {
    int lineWidth = 1;
    bool dashed = false;
    int opacity = 100;
    bool accepted = false;
    bool done = false;
};

LRESULT CALLBACK relationStyleProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto *dlg = reinterpret_cast<RelationStyleDialog *>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_NCCREATE: {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_COMMAND: {
        if (!dlg)
            return 0;
        const int id = LOWORD(wp);
        if (id == IDOK) {
            auto readInt = [&](int control, int lo, int hi, int &out) {
                wchar_t buf[64] = {};
                GetWindowTextW(GetDlgItem(hwnd, control), buf, 64);
                wchar_t *end = nullptr;
                const long v = std::wcstol(buf, &end, 10);
                if (end == buf || *end != L'\0' || v < lo || v > hi)
                    return false;
                out = int(v);
                return true;
            };
            int width = 1, opacity = 100;
            if (!readInt(IDC_RS_WIDTH, 1, 8, width) ||
                !readInt(IDC_RS_OPACITY, 0, 100, opacity)) {
                MessageBoxW(hwnd,
                            L"Line width must be 1..8 px and opacity 0..100 %.",
                            kTitle, MB_ICONERROR | MB_OK);
                return 0;
            }
            dlg->lineWidth = width;
            dlg->opacity = opacity;
            dlg->dashed =
                SendMessageW(GetDlgItem(hwnd, IDC_RS_DASHED), BM_GETCHECK, 0, 0) ==
                BST_CHECKED;
            dlg->accepted = true;
            DestroyWindow(hwnd);
        } else if (id == IDCANCEL) {
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (dlg)
            dlg->done = true;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void chooseRelationStyle() {
    if (g.selected < 0 || g.selected >= int(g.doc.relations.size()))
        return;
    const RelationItem &rel = g.doc.relations[std::size_t(g.selected)];
    WNDCLASSW wc{};
    wc.lpfnWndProc = relationStyleProc;
    wc.hInstance = g.instance;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = dialogBrush();
    wc.lpszClassName = kRelationStyleClass;
    RegisterClassW(&wc);

    RECT rc{0, 0, ui::scalePx(360), ui::scalePx(200)};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_DLGMODALFRAME;
    AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    RelationStyleDialog dlg;
    dlg.lineWidth = rel.lineWidth;
    dlg.dashed = rel.dashed;
    dlg.opacity = rel.opacity;
    HWND hwnd = CreateWindowExW(
        exStyle, kRelationStyleClass, L"Relation Style", style, CW_USEDEFAULT,
        CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, g.hwnd, nullptr,
        g.instance, &dlg);
    if (!hwnd)
        return;
    auto add = [&](const wchar_t *cls, const wchar_t *text, DWORD st, int id,
                   int x, int y, int w, int h) {
        HWND child = CreateWindowExW(0, cls, text, st | WS_CHILD | WS_VISIBLE,
                                     ui::scalePx(x), ui::scalePx(y), ui::scalePx(w),
                                     ui::scalePx(h), hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                     g.instance, nullptr);
        SendMessageW(child, WM_SETFONT, WPARAM(g.font), TRUE);
        return child;
    };
    add(L"STATIC", L"Line width (1..8 px)", 0, 0, 16, 20, 180, 20);
    HWND widthEdit = add(L"EDIT", L"1", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL,
                         IDC_RS_WIDTH, 210, 16, 60, 22);
    add(L"STATIC", L"Opacity (0..100 %)", 0, 0, 16, 52, 180, 20);
    HWND opacityEdit = add(L"EDIT", L"100", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL,
                           IDC_RS_OPACITY, 210, 48, 60, 22);
    add(L"BUTTON", L"Dashed stroke", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_RS_DASHED,
        16, 84, 180, 22);
    add(L"GqButton", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 140, 130, 80, 26);
    add(L"GqButton", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL, 230, 130, 80, 26);
    wchar_t buf[32];
    std::swprintf(buf, 32, L"%d", rel.lineWidth);
    SetWindowTextW(widthEdit, buf);
    std::swprintf(buf, 32, L"%d", rel.opacity);
    SetWindowTextW(opacityEdit, buf);
    SendMessageW(GetDlgItem(hwnd, IDC_RS_DASHED), BM_SETCHECK,
                 rel.dashed ? BST_CHECKED : BST_UNCHECKED, 0);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    EnableWindow(g.hwnd, FALSE);
    MSG msg{};
    while (!dlg.done) {
        const BOOL r = GetMessageW(&msg, nullptr, 0, 0);
        if (r <= 0) {
            if (r == 0)
                PostQuitMessage(0);
            break;
        }
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g.hwnd, TRUE);
    SetForegroundWindow(g.hwnd);
    if (!dlg.accepted)
        return;
    RelationItem &target = g.doc.relations[std::size_t(g.selected)];
    target.lineWidth = dlg.lineWidth;
    target.dashed = dlg.dashed;
    target.opacity = dlg.opacity;
    g.doc.modified = true;
    updateTitle();
    syncList();
    scheduleRender();
}


struct ExportDlgState {
    ExportChoice *choice = nullptr;
    HWND xmin = nullptr, xmax = nullptr, ymin = nullptr, ymax = nullptr;
    HWND width = nullptr, height = nullptr, depth = nullptr;
    HWND antialias = nullptr;
    HWND timeout = nullptr;
    HWND useView = nullptr;
    HWND transparent = nullptr;
    bool done = false;
};


enum {
    kIdExportXmin = 1001, kIdExportXmax, kIdExportYmin, kIdExportYmax,
    kIdExportWidth, kIdExportHeight, kIdExportDepth, kIdExportUseView,
    kIdExportAntialias, kIdExportTimeout, kIdExportTransparent,
};

// Dialog helpers take DIPs and scale once, so a dialog keeps its proportions
// on a 150% display instead of collapsing into a thumbnail.
HBRUSH dialogBrush() {
    static HBRUSH brush = nullptr;
    if (!brush)
        brush = CreateSolidBrush(ui::palette().windowBg);
    return brush;
}

HWND addLabel(HWND dlg, const wchar_t *text, int x, int y, int w, int h) {
    HWND c = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT,
                             ui::scalePx(x), ui::scalePx(y), ui::scalePx(w),
                             ui::scalePx(h), dlg, nullptr, g.instance, nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
    return c;
}

HWND addEdit(HWND dlg, int id, const wchar_t *text, int x, int y, int w) {
    HWND c = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", text,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL |
                                 ES_RIGHT,
                             ui::scalePx(x), ui::scalePx(y), ui::scalePx(w),
                             ui::scalePx(24), dlg,
                             reinterpret_cast<HMENU>(INT_PTR(id)), g.instance, nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
    return c;
}

HWND addDialogButton(HWND dlg, int id, const wchar_t *text, int x, int y, int w,
                     bool primary) {
    HWND c = CreateWindowExW(0, L"GqButton", text,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                 (primary ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON),
                             ui::scalePx(x), ui::scalePx(y), ui::scalePx(w),
                             ui::scalePx(30), dlg,
                             reinterpret_cast<HMENU>(INT_PTR(id)), g.instance, nullptr);
    SendMessageW(c, WM_SETFONT,
                 reinterpret_cast<WPARAM>(primary ? ui::fontSemibold() : g.font), TRUE);
    return c;
}

std::wstring formatDouble(double value) {
    wchar_t buf[64] = {};
    swprintf(buf, 64, L"%.10g", value);
    return buf;
}

LRESULT CALLBACK exportDlgProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto *st = reinterpret_cast<ExportDlgState *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        st = static_cast<ExportDlgState *>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        const RenderSettings &s = st->choice->settings;
        addLabel(hwnd, L"X range", 16, 16, 70, 20);
        st->xmin = addEdit(hwnd, kIdExportXmin, formatDouble(s.xmin).c_str(), 96, 14, 116);
        st->xmax = addEdit(hwnd, kIdExportXmax, formatDouble(s.xmax).c_str(), 220, 14, 116);
        addLabel(hwnd, L"Y range", 16, 48, 70, 20);
        st->ymin = addEdit(hwnd, kIdExportYmin, formatDouble(s.ymin).c_str(), 96, 46, 116);
        st->ymax = addEdit(hwnd, kIdExportYmax, formatDouble(s.ymax).c_str(), 220, 46, 116);
        addLabel(hwnd, L"Size (px)", 16, 80, 70, 20);
        st->width = addEdit(hwnd, kIdExportWidth, std::to_wstring(s.width).c_str(), 96, 78, 84);
        addLabel(hwnd, L"x", 186, 80, 12, 20);
        st->height = addEdit(hwnd, kIdExportHeight, std::to_wstring(s.height).c_str(), 200, 78, 84);
        addLabel(hwnd, L"Precision", 16, 112, 70, 20);
        st->depth = addEdit(hwnd, kIdExportDepth, std::to_wstring(s.maxDepth).c_str(), 96, 110, 84);
        addLabel(hwnd, L"depth 4-28 (16 = default)", 200, 112, 180, 20);
        // Antialiasing: the export renders at a multiple of the output size
        // and averages the sub-samples, so curves get measured coverage
        // instead of a binary verdict per pixel.
        addLabel(hwnd, L"Antialias", 16, 144, 70, 20);
        st->antialias = CreateWindowExW(0, L"COMBOBOX", L"",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                            WS_VSCROLL | CBS_DROPDOWNLIST,
                                        ui::scalePx(96), ui::scalePx(142),
                                        ui::scalePx(84), ui::scalePx(120), hwnd,
                                        reinterpret_cast<HMENU>(INT_PTR(kIdExportAntialias)),
                                        g.instance, nullptr);
        SendMessageW(st->antialias, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
        {
            static const wchar_t *labels[] = {L"1x (none)", L"2x (default)", L"3x", L"4x"};
            for (const wchar_t *label : labels)
                SendMessageW(st->antialias, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(label));
            const int idx = s.antialias < 1 ? 0 : (s.antialias > 4 ? 3 : s.antialias - 1);
            SendMessageW(st->antialias, CB_SETCURSEL, WPARAM(idx), 0);
        }
        addLabel(hwnd, L"sub-samples per pixel", 188, 144, 180, 20);
        addLabel(hwnd, L"Time limit (s)", 16, 176, 70, 20);
        st->timeout = addEdit(hwnd, kIdExportTimeout,
                              std::to_wstring(s.timeoutMs < 0 ? 0 : s.timeoutMs / 1000).c_str(),
                              96, 174, 84);
        addLabel(hwnd, L"0 = no limit (exact, but slow)", 188, 176, 180, 20);
        st->useView = CreateWindowExW(0, L"BUTTON", L"Use current view range",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                      ui::scalePx(16), ui::scalePx(210), ui::scalePx(240),
                                      ui::scalePx(24), hwnd,
                                      reinterpret_cast<HMENU>(INT_PTR(kIdExportUseView)),
                                      g.instance, nullptr);
        SendMessageW(st->useView, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
        SendMessageW(st->useView, BM_SETCHECK, s.useViewBox ? BST_CHECKED : BST_UNCHECKED, 0);
        st->transparent = CreateWindowExW(0, L"BUTTON", L"Transparent background (RGBA)",
                                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                          ui::scalePx(16), ui::scalePx(238), ui::scalePx(240),
                                          ui::scalePx(24), hwnd,
                                          reinterpret_cast<HMENU>(INT_PTR(kIdExportTransparent)),
                                          g.instance, nullptr);
        SendMessageW(st->transparent, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
        SendMessageW(st->transparent, BM_SETCHECK,
                     s.transparentBackground ? BST_CHECKED : BST_UNCHECKED, 0);
        addDialogButton(hwnd, IDCANCEL, L"Cancel", 160, 272, 100, false);
        addDialogButton(hwnd, IDOK, L"Export", 268, 272, 100, true);
        return 0;
    }
    case WM_COMMAND:
        if (!st) break;
        if (LOWORD(wp) == IDOK) {
            wchar_t buf[64] = {};
            auto readDouble = [&](HWND edit, double &out) {
                GetWindowTextW(edit, buf, 64);
                wchar_t *end = nullptr;
                const double v = wcstod(buf, &end);
                if (end == buf || *end != L'\0') return false;
                out = v;
                return true;
            };
            auto readInt = [&](HWND edit, int &out) {
                GetWindowTextW(edit, buf, 64);
                wchar_t *end = nullptr;
                const long v = wcstol(buf, &end, 10);
                if (end == buf || *end != L'\0') return false;
                out = int(v);
                return true;
            };
            RenderSettings s = st->choice->settings;
            s.useViewBox = SendMessageW(st->useView, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (!s.useViewBox &&
                (!readDouble(st->xmin, s.xmin) || !readDouble(st->xmax, s.xmax) ||
                 !readDouble(st->ymin, s.ymin) || !readDouble(st->ymax, s.ymax))) {
                MessageBoxW(hwnd, L"Ranges must be numbers.", L"Export PNG", MB_ICONWARNING | MB_OK);
                return 0;
            }
            if (!s.useViewBox && (!(s.xmax > s.xmin) || !(s.ymax > s.ymin))) {
                MessageBoxW(hwnd, L"Each range needs min < max.", L"Export PNG",
                            MB_ICONWARNING | MB_OK);
                return 0;
            }
            if (!readInt(st->width, s.width) || !readInt(st->height, s.height) ||
                s.width < 64 || s.width > 8192 || s.height < 64 || s.height > 8192) {
                MessageBoxW(hwnd, L"Size must be 64-8192 pixels.", L"Export PNG",
                            MB_ICONWARNING | MB_OK);
                return 0;
            }
            if (!readInt(st->depth, s.maxDepth) || s.maxDepth < 4 || s.maxDepth > 28) {
                MessageBoxW(hwnd, L"Precision must be a depth between 4 and 28.", L"Export PNG",
                            MB_ICONWARNING | MB_OK);
                return 0;
            }
            const LRESULT aaIdx = SendMessageW(st->antialias, CB_GETCURSEL, 0, 0);
            s.antialias = aaIdx < 0 ? 2 : int(aaIdx) + 1;
            int secs = 300;
            if (!readInt(st->timeout, secs) || secs < 0 || secs > 86400) {
                MessageBoxW(hwnd, L"Time limit must be 0-86400 seconds (0 = none).",
                            L"Export PNG", MB_ICONWARNING | MB_OK);
                return 0;
            }
            s.timeoutMs = secs == 0 ? -1 : secs * 1000;
            s.transparentBackground =
                SendMessageW(st->transparent, BM_GETCHECK, 0, 0) == BST_CHECKED;
            st->choice->settings = s;
            st->choice->accepted = true;
            st->done = true;
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) {
            st->done = true;
            return 0;
        }
        break;
    case WM_ERASEBKGND: {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        FillRect(reinterpret_cast<HDC>(wp), &rc, dialogBrush());
        return 1;
    }
    case WM_CTLCOLORSTATIC:
        SetTextColor(reinterpret_cast<HDC>(wp), ui::palette().textMuted);
        SetBkColor(reinterpret_cast<HDC>(wp), ui::palette().windowBg);
        return reinterpret_cast<LRESULT>(dialogBrush());
    case WM_CLOSE:
        if (st) st->done = true;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool showExportDialog(ExportChoice &choice) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = exportDlgProc;
        wc.hInstance = g.instance;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        wc.lpszClassName = L"GqExportDlg";
        wc.hbrBackground = nullptr;
        RegisterClassExW(&wc);
        registered = true;
    }
    ExportDlgState st;
    st.choice = &choice;
    RECT pr{};
    GetWindowRect(g.hwnd, &pr);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"GqExportDlg", L"Export PNG",
                               WS_POPUP | WS_CAPTION | WS_SYSMENU,
                               pr.left + ui::scalePx(60), pr.top + ui::scalePx(60),
                               ui::scalePx(404), ui::scalePx(348), g.hwnd, nullptr,
                               g.instance, &st);
    if (!dlg)
        return false;
    EnableWindow(g.hwnd, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(st.xmin);
    MSG msg{};
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g.hwnd, TRUE);
    SetActiveWindow(g.hwnd);
    if (IsWindow(dlg))
        DestroyWindow(dlg);
    return choice.accepted;
}

void doExport() {
    if (g.exportInProgress) {
        setStatus(L"An export is already running...");
        return;
    }
    RECT rc{};
    GetClientRect(g.canvas.hwnd, &rc);
    ExportChoice choice;
    choice.settings.useViewBox = true;
    choice.settings.xmin = g.doc.xmin;
    choice.settings.xmax = g.doc.xmax;
    choice.settings.ymin = g.doc.ymin;
    choice.settings.ymax = g.doc.ymax;
    choice.settings.width = std::clamp(std::max(800, int(rc.right - rc.left) * 2), 64, 8192);
    choice.settings.height = std::clamp(std::max(600, int(rc.bottom - rc.top) * 2), 64, 8192);
    choice.settings.timeoutMs = g.exportTimeoutMs;
    choice.settings.maxDepth = 16;
    if (!showExportDialog(choice))
        return;
    std::wstring initial = L"graph.png";
    if (!g.doc.path.empty()) {
        const std::size_t slash = g.doc.path.find_last_of("\\/");
        std::string stem = slash == std::string::npos ? g.doc.path : g.doc.path.substr(slash + 1);
        const std::size_t dot = stem.find_last_of('.');
        if (dot != std::string::npos)
            stem = stem.substr(0, dot);
        initial = toWide(stem + ".png");
    }
    const std::wstring chosen = fileDialog(true,
        L"PNG image (*.png)\0*.png\0All Files (*.*)\0*.*\0", L"png", initial);
    if (chosen.empty())
        return;
    struct ExportJob {
        HWND hwnd = nullptr;
        std::string path;
        GraphDoc doc;
        RenderSettings settings;
    };
    auto *job = new ExportJob;
    job->hwnd = g.hwnd;
    job->path = toUtf8(chosen);
    job->doc = g.doc;
    job->settings = choice.settings;
    if (g.exportThread.joinable())
        g.exportThread.join(); // the previous export already reported back
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    g.exportCancel = cancel;
    job->settings.cancelled = [](void *user) -> int {
        return reinterpret_cast<std::atomic<bool> *>(user)->load() ? 1 : 0;
    };
    job->settings.cancelUser = cancel.get();
    g.exportInProgress = true;
    setStatus(L"Exporting PNG " + std::to_wstring(choice.settings.width) + L"x" +
              std::to_wstring(choice.settings.height) + L" (depth " +
              std::to_wstring(choice.settings.maxDepth) + L", AA " +
              std::to_wstring(choice.settings.antialias) + L"x, background)...");
    g.exportThread = std::thread([job, cancel] {
        auto *result = new ExportDone;
        result->path = toWide(job->path);
        result->requestedAA = job->settings.antialias;
        RenderError error;
        const bool ok = exportGraphPng(job->doc, job->settings, job->path, &error,
                                       &result->summary);
        if (!ok) {
            result->error = error.empty() ? std::string() : error.message;
            result->errorCode = error.code;
        }
        if (!IsWindow(job->hwnd) ||
            !PostMessageW(job->hwnd, kMsgExportDone, ok ? 1 : 0,
                          reinterpret_cast<LPARAM>(result)))
            delete result;
        delete job;
    });
}

// Put a bottom-up 32bpp DIB on the clipboard.  Runs on the UI thread (the
// window's thread owns the clipboard); returns false and fills `error` on
// failure so the caller can say why.
bool putClipboardDib(const std::vector<unsigned char> &bgra, int w, int h,
                     std::wstring &error) {
    const size_t pixels = size_t(w) * size_t(h) * 4;
    if (bgra.size() != pixels) {
        error = L"render failed";
        return false;
    }
    const size_t total = sizeof(BITMAPINFOHEADER) + pixels;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, total);
    if (!mem) {
        error = L"out of memory";
        return false;
    }
    auto *bytes = static_cast<unsigned char *>(GlobalLock(mem));
    if (!bytes) {
        GlobalFree(mem);
        error = L"out of memory";
        return false;
    }
    auto *hdr = reinterpret_cast<BITMAPINFOHEADER *>(bytes);
    *hdr = {};
    hdr->biSize = sizeof(BITMAPINFOHEADER);
    hdr->biWidth = w;
    hdr->biHeight = h; // positive: bottom-up rows, the CF_DIB convention
    hdr->biPlanes = 1;
    hdr->biBitCount = 32;
    hdr->biCompression = BI_RGB;
    hdr->biSizeImage = DWORD(pixels);
    unsigned char *dst = bytes + sizeof(BITMAPINFOHEADER);
    for (int y = 0; y < h; ++y)
        std::memcpy(dst + size_t(y) * size_t(w) * 4,
                    bgra.data() + size_t(h - 1 - y) * size_t(w) * 4,
                    size_t(w) * 4);
    GlobalUnlock(mem);
    if (!OpenClipboard(g.hwnd)) {
        GlobalFree(mem);
        error = L"clipboard is busy";
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_DIB, mem)) {
        CloseClipboard();
        GlobalFree(mem);
        error = L"could not set clipboard data";
        return false;
    }
    CloseClipboard();
    return true;
}

// Copy the current view to the clipboard as a 32-bit DIB.  This is the
// interactive counterpart of Export PNG: the same renderer and the same
// proof status, but nothing is written to disk.  The render runs on a worker
// thread so a slow view does not freeze the window while it is computed; the
// DIB is placed on the clipboard back on the UI thread.
void doCopyImage() {
    if (g.copyInProgress) {
        setStatus(L"A copy is already running...");
        return;
    }
    RECT rc{};
    GetClientRect(g.canvas.hwnd, &rc);
    const int w = std::clamp(int(rc.right - rc.left), 64, 8192);
    const int h = std::clamp(int(rc.bottom - rc.top), 64, 8192);
    RenderSettings settings;
    settings.useViewBox = true;
    settings.xmin = g.doc.xmin;
    settings.xmax = g.doc.xmax;
    settings.ymin = g.doc.ymin;
    settings.ymax = g.doc.ymax;
    settings.width = w;
    settings.height = h;
    settings.timeoutMs = 5000;
    settings.maxDepth = 16;
    settings.antialias = 2;
    if (g.copyThread.joinable())
        g.copyThread.join(); // the previous job already reported back
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    g.copyCancel = cancel;
    struct CopyJob {
        HWND hwnd = nullptr;
        GraphDoc doc;
        RenderSettings settings;
    };
    auto *job = new CopyJob;
    job->hwnd = g.hwnd;
    job->doc = g.doc;
    job->settings = settings;
    job->settings.cancelled = [](void *user) -> int {
        return reinterpret_cast<std::atomic<bool> *>(user)->load() ? 1 : 0;
    };
    job->settings.cancelUser = cancel.get();
    g.copyInProgress = true;
    setStatus(L"Copying image...");
    g.copyThread = std::thread([job, cancel] {
        auto *result = new CopyDone;
        result->width = job->settings.width;
        result->height = job->settings.height;
        RenderError error;
        RenderSummary summary;
        const bool ok = renderGraphBgra(job->doc, job->settings, result->bgra,
                                        &error, &summary);
        if (!ok) {
            result->error = error.empty() ? std::string("render failed")
                                          : error.message;
            result->errorCode = error.code;
        }
        if (!IsWindow(job->hwnd) ||
            !PostMessageW(job->hwnd, kMsgCopyDone, ok ? 1 : 0,
                          reinterpret_cast<LPARAM>(result)))
            delete result;
        delete job;
    });
}

void doPrint() {
    PRINTDLGW pd{};
    pd.lStructSize = sizeof(pd);
    pd.hwndOwner = g.hwnd;
    pd.Flags = PD_RETURNDC | PD_NOPAGENUMS | PD_NOSELECTION;
    if (!PrintDlgW(&pd))
        return;
    HDC dc = pd.hDC;
    if (!dc) {
        MessageBoxW(g.hwnd, L"Could not open the printer.", kTitle,
                    MB_ICONERROR | MB_OK);
        return;
    }
    const int pageW = GetDeviceCaps(dc, HORZRES);
    const int pageH = GetDeviceCaps(dc, VERTRES);
    const int dpiX = std::max(1, int(GetDeviceCaps(dc, LOGPIXELSX)));
    const int dpiY = std::max(1, int(GetDeviceCaps(dc, LOGPIXELSY)));
    const int marginX = int(std::lround(dpiX * g.printMarginInches));
    const int marginY = int(std::lround(dpiY * g.printMarginInches));
    // Render at the printable area's aspect ratio, not a fixed 4:3: an A4
    // portrait page would otherwise stretch the graph horizontally.
    const int areaW = std::max(1, pageW - 2 * marginX);
    const int areaH = std::max(1, pageH - 2 * marginY);
    const double aspect = double(areaW) / double(areaH);
    int imgW = 0;
    int imgH = 0;
    const int longSide = 2000;
    if (aspect >= 1.0) {
        imgW = longSide;
        imgH = std::max(1, int(std::lround(longSide / aspect)));
    } else {
        imgH = longSide;
        imgW = std::max(1, int(std::lround(longSide * aspect)));
    }
    if (pd.hDevMode)
        GlobalFree(pd.hDevMode);
    if (pd.hDevNames)
        GlobalFree(pd.hDevNames);

    if (g.printThread.joinable())
        g.printThread.join(); // the previous job already reported back
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    g.printCancel = cancel;
    g.printDc = dc;

    struct PrintJob {
        HWND hwnd = nullptr;
        GraphDoc doc;
        RenderSettings settings;
        HDC dc = nullptr;
        int pageW = 0;
        int pageH = 0;
        int marginX = 0;
        int marginY = 0;
    };
    auto *job = new PrintJob;
    job->hwnd = g.hwnd;
    job->doc = g.doc;
    job->dc = dc;
    job->pageW = pageW;
    job->pageH = pageH;
    job->marginX = marginX;
    job->marginY = marginY;
    job->settings.useViewBox = true;
    job->settings.width = imgW;
    job->settings.height = imgH;
    job->settings.timeoutMs = g.exportTimeoutMs;
    job->settings.maxDepth = 12;
    job->settings.antialias = 2;
    job->settings.cancelled = [](void *user) -> int {
        return reinterpret_cast<std::atomic<bool> *>(user)->load() ? 1 : 0;
    };
    job->settings.cancelUser = cancel.get();

    setStatus(L"Printing...");
    g.printThread = std::thread([job, cancel] {
        auto *result = new PrintDone;
        result->dc = job->dc;
        result->imgW = job->settings.width;
        result->imgH = job->settings.height;
        result->pageW = job->pageW;
        result->pageH = job->pageH;
        result->marginX = job->marginX;
        result->marginY = job->marginY;
        RenderError error;
        result->rendered = renderGraphBgra(job->doc, job->settings, result->bgra,
                                           &error, &result->summary);
        if (!result->rendered) {
            result->error = error.empty() ? std::string("render cancelled") : error.message;
            result->errorCode = error.code;
        }
        if (!IsWindow(job->hwnd) ||
            !PostMessageW(job->hwnd, kMsgPrintDone, 0,
                          reinterpret_cast<LPARAM>(result)))
            delete result;
        delete job;
    });
}

void doNew() {
    if (!confirmDiscardChanges())
        return;
    resetDocument();
    RelationItem rel;
    rel.expression = "y = sin(x)";
    rel.type = "explicit_x";
    rel.color = kPalette[0];
    g.doc.relations.push_back(rel);
    g.doc.ymin = -8.0; g.doc.ymax = 8.0;
    updateAllControls();
    g.canvas.invalidate();
    scheduleRender();
}

void doAbout() {
    MessageBoxW(g.hwnd,
        L"GrafeqReborn\n\n"
        L"A native Win32/GDI relation grapher.  Equations and inequalities are "
        L"plotted with rigorous interval arithmetic (FLINT/Arb) and successive "
        L"refinement, so a pixel is drawn only when it is mathematically "
        L"certified.\n\n"
        L"The interface is Win32/GDI only; no Qt or other UI framework is "
        L"required.  An optional D3D11 compute-shader preview accelerates the "
        L"first display; it is approximate and never replaces the rigorous CPU "
        L"result.\n\n"
        L"See README.md for build instructions and docs/ARCHITECTURE.md for "
        L"the design notes.",
        L"About GrafeqReborn", MB_ICONINFORMATION | MB_OK);
}
