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

void createControls(HWND hwnd) {
    HINSTANCE inst = g.instance;
    auto add = [&](const wchar_t *cls, const wchar_t *text, DWORD style, int id) {
        return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                               0, 0, 10, 10, hwnd,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                               inst, nullptr);
    };
    g.capRelations = CreateWindowExW(0, L"STATIC", L"Relations", WS_CHILD | WS_VISIBLE,
                    10, 8, 200, 18, hwnd, nullptr, inst, nullptr);
    g.list = CreateWindowExW(0, L"LISTBOX", L"",
                             WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP |
                                 LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOTIFY |
                                 LBS_NOINTEGRALHEIGHT,
                             10, 28, 290, 180, hwnd,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REL_LIST)),
                             inst, nullptr);
    SendMessageW(g.list, LB_SETITEMHEIGHT, 0, ui::scalePx(ui::metrics().rowH));
    add(L"GqButton", L"Add", BS_PUSHBUTTON | WS_TABSTOP, IDC_BTN_ADD);
    add(L"GqButton", L"Remove", BS_PUSHBUTTON | WS_TABSTOP, IDC_BTN_REMOVE);
    add(L"GqButton", L"Apply", BS_PUSHBUTTON | WS_TABSTOP, IDC_BTN_APPLY);
    g.chkVisible = add(L"GqButton", L"Visible", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_CHK_VISIBLE);
    g.capExpression = CreateWindowExW(0, L"STATIC", L"Expression", WS_CHILD | WS_VISIBLE,
                    10, 246, 200, 16, hwnd, nullptr, inst, nullptr);
    g.edit = add(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, IDC_REL_EDIT);
    g.capExamples = CreateWindowExW(0, L"STATIC", L"Examples", WS_CHILD | WS_VISIBLE,
                    10, 296, 200, 16, hwnd, nullptr, inst, nullptr);
    g.examples = add(L"GqCombo", L"", WS_TABSTOP, IDC_EXAMPLES);
    SendMessageW(g.examples, CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(L"Load an example..."));
    for (const BuiltinExample &ex : kBuiltinExamples)
        SendMessageW(g.examples, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(toWide(ex.name).c_str()));
    SendMessageW(g.examples, CB_SETCURSEL, 0, 0);
    g.capView = CreateWindowExW(0, L"STATIC", L"View range", WS_CHILD | WS_VISIBLE,
                    10, 342, 200, 16, hwnd, nullptr, inst, nullptr);
    g.lblXMin = CreateWindowExW(0, L"STATIC", L"x min", WS_CHILD | WS_VISIBLE, 10, 366, 40, 18, hwnd, nullptr, inst, nullptr);
    g.xmin = add(L"EDIT", L"-10", ES_AUTOHSCROLL | WS_TABSTOP | ES_RIGHT, IDC_XMIN);
    g.lblXMax = CreateWindowExW(0, L"STATIC", L"x max", WS_CHILD | WS_VISIBLE, 136, 366, 40, 18, hwnd, nullptr, inst, nullptr);
    g.xmax = add(L"EDIT", L"10", ES_AUTOHSCROLL | WS_TABSTOP | ES_RIGHT, IDC_XMAX);
    g.lblYMin = CreateWindowExW(0, L"STATIC", L"y min", WS_CHILD | WS_VISIBLE, 10, 394, 40, 18, hwnd, nullptr, inst, nullptr);
    g.ymin = add(L"EDIT", L"-10", ES_AUTOHSCROLL | WS_TABSTOP | ES_RIGHT, IDC_YMIN);
    g.lblYMax = CreateWindowExW(0, L"STATIC", L"y max", WS_CHILD | WS_VISIBLE, 136, 394, 40, 18, hwnd, nullptr, inst, nullptr);
    g.ymax = add(L"EDIT", L"10", ES_AUTOHSCROLL | WS_TABSTOP | ES_RIGHT, IDC_YMAX);
    add(L"GqButton", L"Apply view", BS_PUSHBUTTON | WS_TABSTOP, IDC_BTN_VIEW_APPLY);
    add(L"GqButton", L"Reset view", BS_PUSHBUTTON | WS_TABSTOP, IDC_BTN_VIEW_RESET);
    g.chkGrid = add(L"GqButton", L"Grid", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_CHK_GRID);
    g.chkAxes = add(L"GqButton", L"Axes", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_CHK_AXES);
    g.chkTicks = add(L"GqButton", L"Ticks", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_CHK_TICKS);
    g.capDisplay = CreateWindowExW(0, L"STATIC", L"Display", WS_CHILD | WS_VISIBLE,
                    10, 540, 200, 16, hwnd, nullptr, inst, nullptr);
    g.chkUncertain = add(L"GqButton", L"Uncertain pixels", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_CHK_UNCERTAIN);
    g.capQuality = CreateWindowExW(0, L"STATIC", L"Quality", WS_CHILD | WS_VISIBLE,
                    10, 506, 200, 16, hwnd, nullptr, inst, nullptr);
    g.quality = add(L"GqCombo", L"", WS_TABSTOP, IDC_QUALITY);
    SendMessageW(g.quality, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Draft (stop at 90%)"));
    SendMessageW(g.quality, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Normal (99.9%)"));
    SendMessageW(g.quality, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"High (99.999%)"));
    SendMessageW(g.quality, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Complete (100%)"));
    SendMessageW(g.quality, CB_SETCURSEL, 1, 0);
    g.status = CreateWindowExW(0, L"STATIC", L"Ready", WS_CHILD | WS_VISIBLE,
                               10, 800, 800, 20, hwnd,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_STATUS)),
                               inst, nullptr);
    if (!registerGraphCanvasClass(inst))
        return;
    g.canvas.create(hwnd, inst, &g.doc);
    g.canvas.cursorHook = [](double x, double y, int px, int py, bool inside) {
        std::wstring text;
        if (inside) {
            wchar_t buf[96] = {};
            if (g.doc.polar)
                swprintf(buf, 96, L"\u03b8 = %.6g\u00b0    r = %.6g", x, y);
            else
                swprintf(buf, 96, L"x = %.6g    y = %.6g", x, y);
            text = buf;
            // The proof verdict of the pixel under the pointer comes from the
            // renderer's verdict mask when the frame carried one.  The alpha
            // channel is a paint weight (an equality curve stores its edge
            // coverage there), so it is only a fallback for frames without a
            // mask.  A provisional layer (GPU preview or an unfinished render)
            // is marked with '~' so it is not mistaken for a finished proof.
            std::wstring verdicts;
            int shown = 0;
            const std::size_t count =
                std::min(g.canvas.layers.size(), g.layerRelations.size());
            for (std::size_t i = 0; i < count && shown < 3; ++i) {
                const Layer &layer = g.canvas.layers[i];
                if (!layer.visible || layer.width <= 0 || layer.height <= 0)
                    continue;
                if (px < 0 || py < 0 || px >= layer.width || py >= layer.height)
                    continue;
                const std::size_t pixelIndex =
                    std::size_t(py) * std::size_t(layer.width) + std::size_t(px);
                if (pixelIndex * 4 + 3 >= layer.rgba.size())
                    continue;
                const int rel = g.layerRelations[i];
                if (rel < 0 || rel >= int(g.doc.relations.size()))
                    continue;
                const unsigned char alpha = layer.rgba[pixelIndex * 4 + 3];
                const wchar_t *verdict = nullptr;
                if (pixelIndex < layer.state.size()) {
                    const unsigned char s = layer.state[pixelIndex];
                    verdict = s == 1 ? L"true" : (s == 0 ? L"false" : L"uncertain");
                } else {
                    verdict = alpha == 255 ? L"true"
                                           : (alpha == 0 ? L"false" : L"uncertain");
                }
                const bool provisional =
                    g.layerFinal.size() <= i || g.layerFinal[i] == 0;
                std::wstring expr = toWide(g.doc.relations[std::size_t(rel)].expression);
                if (expr.size() > 22)
                    expr = expr.substr(0, 21) + L"\u2026";
                if (!verdicts.empty())
                    verdicts += L"; ";
                if (provisional)
                    verdicts += L"~";
                verdicts += expr + L": " + verdict;
                ++shown;
            }
            if (!verdicts.empty())
                text += L"    " + verdicts;
        }
        if (text == g.cursorText || !g.hwnd)
            return;
        g.cursorText = text;

        RECT cr{};
        GetClientRect(g.hwnd, &cr);
        RECT strip{0, cr.bottom - g.statusH, cr.right, cr.bottom};
        InvalidateRect(g.hwnd, &strip, FALSE);
    };
    EnumChildWindows(hwnd, [](HWND child, LPARAM lp) -> BOOL {
        SendMessageW(child, WM_SETFONT, WPARAM(lp), TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(g.font));
    SendMessageW(g.list, LB_SETITEMHEIGHT, 0, ui::scalePx(ui::metrics().rowH));
    SetWindowSubclass(g.edit, editShortcutProc, 1, 0);
    SetWindowSubclass(g.list, editShortcutProc, 2, 0);
    ui::setPrimary(GetDlgItem(hwnd, IDC_BTN_APPLY), true);
    SendMessageW(GetDlgItem(hwnd, IDC_BTN_APPLY), WM_SETFONT,
                 WPARAM(ui::fontSemibold()), TRUE);
    for (HWND caption : {g.capRelations, g.capExpression, g.capExamples, g.capView,
                         g.capDisplay, g.capQuality, g.lblXMin, g.lblXMax, g.lblYMin,
                         g.lblYMax})
        if (caption)
            SendMessageW(caption, WM_SETFONT, WPARAM(ui::fontCaption()), TRUE);
}

void createMenu(HWND hwnd) {
    HMENU bar = CreateMenu();
    HMENU file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, CMD_NEW, L"&New Graph\tCtrl+N");
    AppendMenuW(file, MF_STRING, CMD_OPEN, L"&Open...\tCtrl+O");
    AppendMenuW(file, MF_STRING, CMD_IMPORTGQS, L"&Import GrafEq .gqs...");
    AppendMenuW(file, MF_STRING, CMD_SAVE, L"&Save\tCtrl+S");
    AppendMenuW(file, MF_STRING, CMD_SAVEAS, L"Save &As...");
    AppendMenuW(file, MF_STRING, CMD_SAVEGQS, L"E&xport GrafEq .gqs...");
    AppendMenuW(file, MF_STRING, CMD_EXPORT, L"&Export PNG...\tCtrl+E");
    AppendMenuW(file, MF_STRING, CMD_COPYIMAGE, L"&Copy image\tCtrl+Shift+C");
    AppendMenuW(file, MF_STRING, CMD_PAGESETUP, L"Page Set&up...");
    AppendMenuW(file, MF_STRING, CMD_PRINT, L"&Print...\tCtrl+P");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, CMD_EXIT, L"E&xit");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"&File");

    HMENU view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING, CMD_ZOOMIN, L"Zoom &In\t+");
    AppendMenuW(view, MF_STRING, CMD_ZOOMOUT, L"Zoom &Out\t-");
    AppendMenuW(view, MF_STRING, CMD_RESETVIEW, L"&Reset View");
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING, CMD_GRID, L"&Grid");
    AppendMenuW(view, MF_STRING, CMD_POLAR, L"&Polar View (r/theta scope)");
    AppendMenuW(view, MF_STRING, CMD_POLARSCOPE, L"Polar &Scope...");
    AppendMenuW(view, MF_STRING, CMD_AXES, L"&Axes");
    AppendMenuW(view, MF_STRING, CMD_TICKS, L"&Ticks");
    AppendMenuW(view, MF_STRING, CMD_UNCERTAIN, L"&Uncertain Pixels");
    AppendMenuW(view, MF_STRING, CMD_GPU, L"&GPU Preview (D3D11, approximate)");
    AppendMenuW(view, MF_STRING, CMD_BINDING,
                L"Function Bi&nding (compat / normal)");
    AppendMenuW(view, MF_STRING, CMD_BG, L"&Background...");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"&View");

    HMENU help = CreatePopupMenu();
    AppendMenuW(help, MF_STRING, CMD_ABOUT, L"&About GrafeqReborn...");
    HMENU relations = CreatePopupMenu();
    AppendMenuW(relations, MF_STRING, CMD_STYLE, L"&Style...");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(relations), L"&Relations");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(help), L"&Help");
    SetMenu(hwnd, bar);
}

// Small keyboard affordances for the two text controls: Enter applies the
// expression, Delete removes the selected relation.  Without this the edit
// control beeped on Enter and Delete did nothing in the list box.
LRESULT CALLBACK editShortcutProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR id, DWORD_PTR) {
    if (msg == WM_KEYDOWN) {
        if (hwnd == g.edit && wp == VK_RETURN) {
            PostMessageW(g.hwnd, WM_COMMAND,
                         MAKEWPARAM(IDC_BTN_APPLY, BN_CLICKED), 0);
            return 0;
        }
        if (hwnd == g.list && (wp == VK_DELETE || wp == VK_BACK)) {
            PostMessageW(g.hwnd, WM_COMMAND,
                         MAKEWPARAM(IDC_BTN_REMOVE, BN_CLICKED), 0);
            return 0;
        }
    }
    if (msg == WM_NCDESTROY)
        RemoveWindowSubclass(hwnd, editShortcutProc, id);
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        g.hwnd = hwnd;
        g.instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(hwnd, GWLP_HINSTANCE));
        ui::init(hwnd);
        if (!ui::registerControls(g.instance))
            MessageBoxW(hwnd, L"Could not register the themed control classes.",
                        L"GrafeqReborn", MB_ICONERROR);
        g.font = ui::fontBody();
        g.bgBrush = CreateSolidBrush(ui::palette().windowBg);
        g.fieldBrush = CreateSolidBrush(ui::palette().surface);
        createMenu(hwnd);
        createControls(hwnd);
        {
            RelationItem rel;
            rel.expression = "y = sin(x)";
            rel.type = "explicit_x";
            rel.color = kPalette[0];
            g.doc.relations.push_back(rel);
            g.doc.ymin = -8.0; g.doc.ymax = 8.0;
        }
        updateAllControls();
        {
            RECT cr{};
            GetClientRect(hwnd, &cr);
            layoutControls(cr.right, cr.bottom);
        }
        return 0;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED)
            layoutControls(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_DPICHANGED: {
        // PerMonitorV2: the window moved to a monitor with a different
        // scale.  ui::init() re-creates the fonts at the new DPI; every
        // child is re-fonted and laid out in DIPs, and Windows' suggested
        // rectangle keeps the window the same physical size.
        ui::init(hwnd);
        g.font = ui::fontBody();
        EnumChildWindows(
            hwnd,
            [](HWND child, LPARAM font) -> BOOL {
                SendMessageW(child, WM_SETFONT, WPARAM(font), TRUE);
                return TRUE;
            },
            reinterpret_cast<LPARAM>(g.font));
        const RECT *suggested = reinterpret_cast<const RECT *>(lp);
        if (suggested)
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        // The sidebar is a fixed column of controls; below this size the
        // compact layout no longer fits and the last section would be
        // clipped, so stop the user from shrinking past it.
        auto *mmi = reinterpret_cast<MINMAXINFO *>(lp);
        RECT r{0, 0, ui::scalePx(624), ui::scalePx(502)};
        AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, TRUE, 0);
        mmi->ptMinTrackSize.x = r.right - r.left;
        mmi->ptMinTrackSize.y = r.bottom - r.top;
        return 0;
    }
    case WM_TIMER:
        if (wp == kRenderTimer) {
            KillTimer(hwnd, kRenderTimer);
            startRender();
        }
        return 0;
    case kMsgExportDone: {
        auto *result = reinterpret_cast<ExportDone *>(lp);
        if (g.exportThread.joinable())
            g.exportThread.join();
        g.exportCancel.reset();
        g.exportInProgress = false;
        if (!result)
            return 0;
        if (result->error.empty() && result->errorCode == 0) {
            const RenderSummary &s = result->summary;
            wchar_t line[512];
            wchar_t tail[96] = L"";
            // A timeout or a resolution cap is not a clean finish, even when
            // every pixel happened to resolve: say so on the status line.
            if (s.stop_reason != GQ_STOP_FRONTIER_EXHAUSTED &&
                s.stop_reason != GQ_STOP_TARGET_REACHED)
                std::swprintf(tail, 96, L" \u00b7 stopped: %hs", s.stop_text.c_str());
            wchar_t aaText[96];
            if (result->requestedAA > 0 && result->requestedAA != s.antialias)
                std::swprintf(aaText, 96,
                              L"%dx AA (requested %dx; memory budget)", s.antialias,
                              result->requestedAA);
            else
                std::swprintf(aaText, 96, L"%dx AA", s.antialias);
            std::swprintf(line, 512,
                          L"Exported %dx%d, %ls, depth %d, %llu evals, %.0f ms%s",
                          s.width, s.height, aaText, s.max_depth_reached,
                          s.eval_count, s.ms, tail);
            setStatus(line);
            if (s.pixels_uncertain > 0) {
                std::swprintf(line, 512,
                              L"%d of %d pixels stayed undecided (a boundary runs "
                              L"through them at this resolution).\n"
                              L"%d pixels carry a measured edge coverage.\n\n"
                              L"Stopped because: %hs.",
                              s.pixels_uncertain, s.width * s.height,
                              s.pixels_partial, s.stop_text.c_str());
                MessageBoxW(hwnd, line, L"Export finished",
                            MB_ICONINFORMATION | MB_OK);
            }
        } else {
            setStatus(L"Export failed");
            std::wstring detail = toWide(result->error);
            if (result->errorCode != 0)
                detail += L" [" + toWide(gq_strerror(result->errorCode)) + L"]";
            MessageBoxW(hwnd, (L"Could not export PNG:\n" + detail).c_str(),
                        kTitle, MB_ICONERROR | MB_OK);
        }
        delete result;
        return 0;
    }
    case kMsgPrintDone: {
        auto *result = reinterpret_cast<PrintDone *>(lp);
        if (g.printThread.joinable())
            g.printThread.join();
        g.printCancel.reset();
        g.printDc = nullptr;
        if (!result)
            return 0;
        bool printed = false;
        std::string error = result->error;
        if (result->errorCode != 0)
            error += " [" + std::string(gq_strerror(result->errorCode)) + "]";
        if (result->rendered && result->dc) {
            HDC dc = result->dc;
            DOCINFOW di{};
            di.cbSize = sizeof(di);
            di.lpszDocName = L"GrafeqReborn Graph";
            if (StartDocW(dc, &di) > 0) {
                if (StartPage(dc) > 0) {
                    BITMAPINFO bi{};
                    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bi.bmiHeader.biWidth = result->imgW;
                    bi.bmiHeader.biHeight = -result->imgH;
                    bi.bmiHeader.biPlanes = 1;
                    bi.bmiHeader.biBitCount = 32;
                    bi.bmiHeader.biCompression = BI_RGB;
                    const double scale = std::min(
                        double(std::max(1, result->pageW - 2 * result->marginX)) /
                            result->imgW,
                        double(std::max(1, result->pageH - 2 * result->marginY)) /
                            result->imgH);
                    const int dstW = std::max(1, int(result->imgW * scale));
                    const int dstH = std::max(1, int(result->imgH * scale));
                    const int dstX = (result->pageW - dstW) / 2;
                    const int dstY = (result->pageH - dstH) / 2;
                    StretchDIBits(dc, dstX, dstY, dstW, dstH, 0, 0,
                                  result->imgW, result->imgH,
                                  result->bgra.data(), &bi, DIB_RGB_COLORS,
                                  SRCCOPY);
                    printed = EndPage(dc) > 0;
                }
                EndDoc(dc);
            } else {
                error = "StartDoc failed";
            }
        }
        if (result->dc)
            DeleteDC(result->dc);
        if (!printed) {
            setStatus(L"Printing failed: " +
                      toWide(error.empty() ? "unknown error" : error));
        } else {
            setStatus(L"Sent graph to printer");
            if (result->summary.stop_reason != GQ_STOP_FRONTIER_EXHAUSTED &&
                result->summary.stop_reason != GQ_STOP_TARGET_REACHED) {
                wchar_t line[512];
                std::swprintf(line, 512,
                              L"The print was sent before the proof finished (%hs).\n"
                              L"%d pixels stayed undecided at this resolution.",
                              result->summary.stop_text.c_str(),
                              result->summary.pixels_uncertain);
                MessageBoxW(hwnd, line, L"Print",
                            MB_ICONINFORMATION | MB_OK);
            }
        }
        delete result;
        return 0;
    }
    case kMsgCopyDone: {
        auto *result = reinterpret_cast<CopyDone *>(lp);
        if (g.copyThread.joinable())
            g.copyThread.join();
        g.copyCancel.reset();
        g.copyInProgress = false;
        if (!result)
            return 0;
        if (result->error.empty() && result->errorCode == 0 &&
            !result->bgra.empty()) {
            std::wstring why;
            if (!putClipboardDib(result->bgra, result->width, result->height, why)) {
                MessageBoxW(hwnd, (L"Copy failed: " + why).c_str(), kTitle,
                            MB_ICONERROR | MB_OK);
                setStatus(L"Copy failed");
            } else {
                setStatus(L"Image copied to clipboard");
            }
        } else {
            std::wstring detail = result->error.empty() ? L"render failed"
                                                        : toWide(result->error);
            if (result->errorCode != 0)
                detail += L" [" + toWide(gq_strerror(result->errorCode)) + L"]";
            MessageBoxW(hwnd, (L"Copy failed:\n" + detail).c_str(), kTitle,
                        MB_ICONERROR | MB_OK);
            setStatus(L"Copy failed");
        }
        delete result;
        return 0;
    }
    case kMsgRenderDone: {
        // The notification carries no frame: frames are coalesced in the
        // mailbox, and one drain delivers every pending (generation, layer).
        auto *out = reinterpret_cast<RenderOutput *>(lp);
        if (out) {
            handleRenderOutput(out);
            return 0;
        }
        drainFrames();
        return 0;
    }
    case kMsgViewChanged:
        // scheduleRender bumps the generation synchronously, so a wheel
        // zoom, drag, resize or view edit cannot leave a stale result that
        // arrives after GraphCanvas cleared its layer vector.
        updateViewControls();
        updateTitle();
        scheduleRender();
        return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        const int code = HIWORD(wp);
        switch (id) {
        case CMD_NEW: doNew(); return 0;
        case CMD_OPEN: doOpen(); return 0;
        case CMD_IMPORTGQS: doImportGqs(); return 0;
        case CMD_SAVEGQS: doSaveGqs(); return 0;
        case CMD_SAVE: doSave(false); return 0;
        case CMD_SAVEAS: doSave(true); return 0;
        case CMD_EXPORT: doExport(); return 0;
        case CMD_COPYIMAGE: doCopyImage(); return 0;
        case CMD_PRINT: doPrint(); return 0;
        case CMD_PAGESETUP: choosePageSetup(); return 0;
        case CMD_EXIT: PostMessageW(hwnd, WM_CLOSE, 0, 0); return 0;
        case CMD_ZOOMIN: zoomView(0.8); return 0;
        case CMD_ZOOMOUT: zoomView(1.25); return 0;
        case CMD_RESETVIEW: resetView(); return 0;
        case CMD_GRID: case CMD_AXES: case CMD_TICKS: case CMD_UNCERTAIN:
        case CMD_POLAR: case CMD_GPU: case CMD_BINDING:
            toggleDisplay(id); return 0;
        case CMD_POLARSCOPE: choosePolarScope(); return 0;
        case CMD_BG: chooseBackground(); return 0;
        case CMD_STYLE: chooseRelationStyle(); return 0;
        case CMD_ABOUT: doAbout(); return 0;
        case IDC_REL_LIST:
            if (code == LBN_SELCHANGE) {
                const int sel = int(SendMessageW(g.list, LB_GETCURSEL, 0, 0));
                if (sel >= 0 && sel < int(g.doc.relations.size())) {
                    g.selected = sel;
                    const RelationItem &rel = g.doc.relations[std::size_t(sel)];
                    setWindowText(g.edit, rel.expression);
                    SendMessageW(g.chkVisible, BM_SETCHECK,
                                 rel.visible ? BST_CHECKED : BST_UNCHECKED, 0);
                }
            }
            return 0;
        case IDC_BTN_ADD: addRelation(); return 0;
        case IDC_BTN_REMOVE: removeRelation(); return 0;
        case IDC_BTN_APPLY: applyRelationEdit(); return 0;
        case IDC_CHK_VISIBLE: applyVisible(); return 0;
        case IDC_BTN_VIEW_APPLY: applyViewControls(); return 0;
        case IDC_BTN_VIEW_RESET: resetView(); return 0;
        case IDC_CHK_GRID: case IDC_CHK_AXES: case IDC_CHK_TICKS: case IDC_CHK_UNCERTAIN: {
            g.doc.grid = SendMessageW(g.chkGrid, BM_GETCHECK, 0, 0) == BST_CHECKED;
            g.doc.axes = SendMessageW(g.chkAxes, BM_GETCHECK, 0, 0) == BST_CHECKED;
            g.doc.ticks = SendMessageW(g.chkTicks, BM_GETCHECK, 0, 0) == BST_CHECKED;
            g.doc.uncertain = SendMessageW(g.chkUncertain, BM_GETCHECK, 0, 0) == BST_CHECKED;
            checkMenuState();
            g.doc.modified = true;
            g.canvas.invalidate();
            updateTitle();
            return 0;
        }
        case IDC_EXAMPLES:
            if (code == CBN_SELCHANGE) {
                const int idx = int(SendMessageW(g.examples, CB_GETCURSEL, 0, 0));
                if (idx > 0 && idx <= int(sizeof(kBuiltinExamples) / sizeof(kBuiltinExamples[0]))) {
                    if (!confirmDiscardChanges()) {
                        SendMessageW(g.examples, CB_SETCURSEL, 0, 0);
                        return 0;
                    }
                    const BuiltinExample &ex = kBuiltinExamples[idx - 1];
                    resetDocument();
                    RelationItem rel;
                    rel.expression = ex.relation;
                    rel.color = kPalette[0];
                    std::string normalized, err, type;
                    if (gu::validateRelation(rel.expression, &normalized, &err, &type)) {
                        rel.expression = normalized;
                        rel.type = type;
                    }
                    g.doc.relations.push_back(rel);
                    g.doc.xmin = ex.xmin; g.doc.xmax = ex.xmax;
                    g.doc.ymin = ex.ymin; g.doc.ymax = ex.ymax;
                    const int polarPref = gu::relationPolarPreference(rel.expression);
                    if (polarPref >= 0) {
                        g.doc.polar = polarPref == 1;
                        if (g.doc.polar) {
                            g.doc.polarRMin = 0.0;
                            g.doc.polarRMax = 0.0;
                            g.doc.polarThetaMin = 0.0;
                            g.doc.polarThetaMax = 360.0;
                            g.doc.polarPanX = 0.0;
                            g.doc.polarPanY = 0.0;
                            if (std::string(ex.name) == "Polar sector") {
                                // The rose reaches the pole; cutting r < 0.5
                                // would punch a hole through the petals.  The
                                // theta wedge still shows just the upper half.
                                g.doc.polarRMin = 0.0;
                                g.doc.polarRMax = 3.0;
                                g.doc.polarThetaMin = 0.0;
                                g.doc.polarThetaMax = 180.0;
                            }
                        }
                    }
                    g.doc.modified = true;
                    SendMessageW(g.examples, CB_SETCURSEL, 0, 0);
                    updateAllControls();
                    g.canvas.invalidate();
                    scheduleRender();
                }
            }
            return 0;
        case IDC_QUALITY:
            if (code == CBN_SELCHANGE) {
                const int idx = int(SendMessageW(g.quality, CB_GETCURSEL, 0, 0));
                g.qualityTarget = idx == 0 ? 90.0 : idx == 2 ? 99.999 : idx == 3 ? 100.0 : 99.9;
                // Draft and Normal keep the 4 s interactive budget so a hard
                // relation cannot pin a core forever.  High and Complete are
                // an explicit opt-in: they run until the target is reached or
                // the view changes (the render is cancellable).
                g.renderTimeoutMs = idx >= 2 ? -1 : 4000;
                scheduleRender();
            }
            return 0;
        default: break;
        }
        break;
    }
    case WM_DRAWITEM: {
        auto *dis = reinterpret_cast<DRAWITEMSTRUCT *>(lp);
        if (dis->CtlID == IDC_REL_LIST) {
            const int idx = int(dis->itemID);
            const ui::Palette &p = ui::palette();
            const bool selected = (dis->itemState & ODS_SELECTED) != 0;
            HBRUSH bg = CreateSolidBrush(selected ? p.accentSoft : p.surface);
            FillRect(dis->hDC, &dis->rcItem, bg);
            DeleteObject(bg);
            if (selected) {
                // Accent bar on the leading edge marks the row that the
                // Expression field is currently editing.
                RECT bar = dis->rcItem;
                bar.right = bar.left + ui::scalePx(3);
                bar.top += ui::scalePx(5);
                bar.bottom -= ui::scalePx(5);
                ui::fillRounded(dis->hDC, bar, ui::scalePx(2), p.accent, 255, p.accent, 255);
            }
            if (idx >= 0 && idx < int(g.doc.relations.size())) {
                const RelationItem &rel = g.doc.relations[std::size_t(idx)];
                // Rounded swatch in the relation's own colour; a hidden
                // relation keeps the hue but loses its weight, so the list
                // shows which curves are on without reading the text.
                RECT sw = dis->rcItem;
                const int side = ui::scalePx(12);
                sw.left += ui::scalePx(selected ? 12 : 9);
                sw.right = sw.left + side;
                sw.top += ((sw.bottom - sw.top) - side) / 2;
                sw.bottom = sw.top + side;
                ui::fillRounded(dis->hDC, sw, ui::scalePx(3), rel.color,
                                rel.visible ? 255 : 80, rel.color,
                                rel.visible ? 255 : 150);
                RECT tr = dis->rcItem;
                tr.left = sw.right + ui::scalePx(9);
                tr.right -= ui::scalePx(6);
                ui::drawTextLine(dis->hDC, toWide(rel.expression), tr, ui::fontBody(),
                                 rel.visible ? p.text : p.textDisabled,
                                 DT_LEFT | DT_END_ELLIPSIS);
            }
            return TRUE;
        }
        break;
    }
    case WM_MEASUREITEM: {
        auto *mis = reinterpret_cast<MEASUREITEMSTRUCT *>(lp);
        if (mis->CtlID == IDC_REL_LIST) {
            mis->itemHeight = UINT(ui::scalePx(ui::metrics().rowH));
            return TRUE;
        }
        break;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT cr;
        GetClientRect(hwnd, &cr);
        if (cr.right > 0 && cr.bottom > 0) {
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, cr.right, cr.bottom);
            HGDIOBJ old = SelectObject(mem, bmp);
            paintChrome(mem, cr.right, cr.bottom);
            const int rw = ps.rcPaint.right - ps.rcPaint.left;
            const int rh = ps.rcPaint.bottom - ps.rcPaint.top;
            if (rw > 0 && rh > 0)
                BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, rw, rh, mem,
                       ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(wp), TRANSPARENT);
        SetTextColor(reinterpret_cast<HDC>(wp), ui::palette().textMuted);
        return reinterpret_cast<LRESULT>(g.bgBrush);
    case WM_CTLCOLOREDIT:
        SetBkMode(reinterpret_cast<HDC>(wp), TRANSPARENT);
        SetTextColor(reinterpret_cast<HDC>(wp), ui::palette().text);
        return reinterpret_cast<LRESULT>(g.fieldBrush);
    case WM_CTLCOLORLISTBOX:
        SetBkColor(reinterpret_cast<HDC>(wp), ui::palette().surface);
        SetTextColor(reinterpret_cast<HDC>(wp), ui::palette().text);
        return reinterpret_cast<LRESULT>(g.fieldBrush);
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE: {
        // A system colour, theme or high-contrast change invalidates the
        // cached palette.  Rebuild it (fonts stay as they are), recreate the
        // brushes handed to child controls and repaint the window tree.
        ui::refreshPalette();
        if (g.bgBrush) {
            DeleteObject(g.bgBrush);
            g.bgBrush = nullptr;
        }
        if (g.fieldBrush) {
            DeleteObject(g.fieldBrush);
            g.fieldBrush = nullptr;
        }
        g.bgBrush = CreateSolidBrush(ui::palette().windowBg);
        g.fieldBrush = CreateSolidBrush(ui::palette().surface);
        EnumThreadWindows(
            GetCurrentThreadId(),
            [](HWND top, LPARAM) -> BOOL {
                RedrawWindow(top, nullptr, nullptr,
                             RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
                return TRUE;
            },
            0);
        RedrawWindow(hwnd, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        return 0;
    }
    case WM_CLOSE:
        if (g.doc.modified) {
            const int r = MessageBoxW(hwnd, L"Save changes before closing?", kTitle,
                                      MB_ICONQUESTION | MB_YESNOCANCEL);
            if (r == IDCANCEL)
                return 0;
            if (r == IDYES) {
                doSave(false);
                if (g.doc.modified)
                    return 0;
            }
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        // Cancel the in-flight render first (the worker polls this through
        // the cancel hook), then join it so no worker can touch Arb state or
        // post to a destroyed window after this point.
        ++g.generation;
        g.liveGeneration.store(g.generation);
        stopRenderWorker();
        if (g.exportCancel)
            g.exportCancel->store(true);
        if (g.exportThread.joinable())
            g.exportThread.join();
        if (g.printCancel)
            g.printCancel->store(true);
        if (g.printThread.joinable())
            g.printThread.join();
        if (g.copyCancel)
            g.copyCancel->store(true);
        if (g.copyThread.joinable())
            g.copyThread.join();
        if (g.printDc) {
            DeleteDC(g.printDc);
            g.printDc = nullptr;
        }
        if (g.bgBrush) {
            DeleteObject(g.bgBrush);
            g.bgBrush = nullptr;
        }
        if (g.fieldBrush) {
            DeleteObject(g.fieldBrush);
            g.fieldBrush = nullptr;
        }
        g.font = nullptr;
        ui::shutdown();
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
