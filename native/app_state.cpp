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

AppState g;

std::wstring toWide(const std::string &s) {
    if (s.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring out(std::size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}

std::string toUtf8(const std::wstring &s) {
    if (s.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()),
                                      nullptr, 0, nullptr, nullptr);
    std::string out(std::size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n,
                        nullptr, nullptr);
    return out;
}

std::string windowText(HWND hwnd) {
    const int n = GetWindowTextLengthW(hwnd);
    std::wstring w(std::size_t(n + 1), L'\0');
    GetWindowTextW(hwnd, w.data(), n + 1);
    w.resize(std::size_t(n));
    return toUtf8(w);
}

void setWindowText(HWND hwnd, const std::string &text) {
    SetWindowTextW(hwnd, toWide(text).c_str());
}

std::string trim(std::string s) {
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
        ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' ||
                     s[b - 1] == '\r' || s[b - 1] == '\n'))
        --b;
    return s.substr(a, b - a);
}

std::filesystem::path pathFromUtf8(const std::string &s) {
    return std::filesystem::path(
        std::u8string(reinterpret_cast<const char8_t *>(s.data()), s.size()));
}

bool readFileUtf8(const std::string &path, std::string &out, std::string &error) {
    out.clear();
    error.clear();
    const std::filesystem::path p = pathFromUtf8(path);
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    if (ec) {
        error = "Cannot read file: " + path + " (" + ec.message() + ")";
        return false;
    }
    if (size > kMaxFileBytes) {
        error = "Cannot read file: " + path + " (larger than 64 MiB)";
        return false;
    }
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        error = "Cannot read file: " + path;
        return false;
    }
    out.resize(static_cast<std::size_t>(size));
    if (size > 0 && !f.read(out.data(), static_cast<std::streamsize>(size))) {
        error = "Cannot read file: " + path;
        return false;
    }
    return true;
}

bool writeFileUtf8(const std::string &path, const std::string &data) {
    return gq_write_file_atomic_utf8(path.c_str(), data.data(), data.size());
}

COLORREF parseColor(const std::string &s, COLORREF fallback) {
    unsigned r = 0, g = 0, b = 0;
    if (std::sscanf(s.c_str(), "#%02x%02x%02x", &r, &g, &b) == 3)
        return RGB(r, g, b);
    return fallback;
}

std::string colorHex(COLORREF c) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x",
                  unsigned(GetRValue(c)), unsigned(GetGValue(c)), unsigned(GetBValue(c)));
    return buf;
}

void setStatus(const std::wstring &text) {
    g.statusText = text;
    if (g.hwnd) {
        RECT cr;
        GetClientRect(g.hwnd, &cr);
        RECT strip{0, cr.bottom - g.statusH, cr.right, cr.bottom};
        InvalidateRect(g.hwnd, &strip, FALSE);
    }
}

void updateTitle() {
    std::string name = g.doc.path.empty() ? "Untitled" : g.doc.path;
    const std::size_t slash = name.find_last_of("\\/");
    if (slash != std::string::npos)
        name = name.substr(slash + 1);
    std::string title = name + (g.doc.modified ? " *" : "") + " - GrafeqReborn";
    SetWindowTextW(g.hwnd, toWide(title).c_str());
}

void syncList() {
    SendMessageW(g.list, LB_RESETCONTENT, 0, 0);
    for (std::size_t i = 0; i < g.doc.relations.size(); ++i) {
        const RelationItem &rel = g.doc.relations[i];
        std::string text = (rel.visible ? "[on] " : "[off] ") + rel.expression;
        SendMessageW(g.list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(toWide(text).c_str()));
        SendMessageW(g.list, LB_SETITEMDATA, WPARAM(i), LPARAM(i));
    }
    if (g.selected < 0 || g.selected >= int(g.doc.relations.size()))
        g.selected = g.doc.relations.empty() ? -1 : 0;
    SendMessageW(g.list, LB_SETCURSEL, WPARAM(g.selected), 0);
    if (g.selected >= 0) {
        const RelationItem &rel = g.doc.relations[std::size_t(g.selected)];
        setWindowText(g.edit, rel.expression);
        SendMessageW(g.chkVisible, BM_SETCHECK,
                     rel.visible ? BST_CHECKED : BST_UNCHECKED, 0);
    } else {
        setWindowText(g.edit, "");
    }
}

void updateViewControls() {
    wchar_t buf[64];
    if (g.doc.polar) {
        // Show the effective polar parameter range rather than the Cartesian
        // viewport.  A zero rmax means "automatic", and a wrapped theta
        // interval is presented as an increasing pair of angles.
        const double rmax = gu::polarRMax(g.doc);
        const double rmin = gu::polarRMin(g.doc, rmax);
        double thetaLo = 0.0, thetaHi = 360.0;
        double start = 0.0, span = 360.0;
        if (gu::polarThetaScope(g.doc, start, span)) {
            thetaLo = start;
            thetaHi = start + span;
        }
        std::swprintf(buf, 64, L"%.8g", rmin); SetWindowTextW(g.xmin, buf);
        std::swprintf(buf, 64, L"%.8g", rmax); SetWindowTextW(g.xmax, buf);
        std::swprintf(buf, 64, L"%.8g", thetaLo); SetWindowTextW(g.ymin, buf);
        std::swprintf(buf, 64, L"%.8g", thetaHi); SetWindowTextW(g.ymax, buf);
        SetWindowTextW(g.capView, L"Polar range (r, θ°)");
        SetWindowTextW(g.lblXMin, L"r min");
        SetWindowTextW(g.lblXMax, L"r max");
        SetWindowTextW(g.lblYMin, L"θ min");
        SetWindowTextW(g.lblYMax, L"θ max");
    } else {
        std::swprintf(buf, 64, L"%.8g", g.doc.xmin); SetWindowTextW(g.xmin, buf);
        std::swprintf(buf, 64, L"%.8g", g.doc.xmax); SetWindowTextW(g.xmax, buf);
        std::swprintf(buf, 64, L"%.8g", g.doc.ymin); SetWindowTextW(g.ymin, buf);
        std::swprintf(buf, 64, L"%.8g", g.doc.ymax); SetWindowTextW(g.ymax, buf);
        SetWindowTextW(g.capView, L"View range");
        SetWindowTextW(g.lblXMin, L"x min");
        SetWindowTextW(g.lblXMax, L"x max");
        SetWindowTextW(g.lblYMin, L"y min");
        SetWindowTextW(g.lblYMax, L"y max");
    }
    SendMessageW(g.chkGrid, BM_SETCHECK, g.doc.grid ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g.chkAxes, BM_SETCHECK, g.doc.axes ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g.chkTicks, BM_SETCHECK, g.doc.ticks ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g.chkUncertain, BM_SETCHECK,
                 g.doc.uncertain ? BST_CHECKED : BST_UNCHECKED, 0);
}

void checkMenuState() {
    HMENU menu = GetMenu(g.hwnd);
    if (!menu)
        return;
    CheckMenuItem(menu, CMD_GRID, MF_BYCOMMAND | (g.doc.grid ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, CMD_POLAR, MF_BYCOMMAND | (g.doc.polar ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, CMD_AXES, MF_BYCOMMAND | (g.doc.axes ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, CMD_TICKS, MF_BYCOMMAND | (g.doc.ticks ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, CMD_UNCERTAIN,
                  MF_BYCOMMAND | (g.doc.uncertain ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, CMD_GPU,
                  MF_BYCOMMAND | (g.doc.gpuPreview ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, CMD_BINDING,
                  MF_BYCOMMAND | (g.doc.bindingNormal ? MF_CHECKED : MF_UNCHECKED));
}

void updateAllControls() {
    syncList();
    updateViewControls();
    checkMenuState();
    updateTitle();
}

// ---- window chrome -------------------------------------------------------
// Child windows are clipped out of the parent's paint, so this draws only the
// gaps: the sidebar surface, the hairline between panel and graph, the status
// strip, and a soft frame around each field.
void fillSolid(HDC dc, RECT r, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &r, brush);
    DeleteObject(brush);
}

RECT childRectInParent(HWND child) {
    RECT r{0, 0, 0, 0};
    if (!child)
        return r;
    GetWindowRect(child, &r);
    POINT a{r.left, r.top};
    POINT b{r.right, r.bottom};
    ScreenToClient(g.hwnd, &a);
    ScreenToClient(g.hwnd, &b);
    r = RECT{a.x, a.y, b.x, b.y};
    return r;
}

void frameField(HDC dc, HWND child) {
    RECT r = childRectInParent(child);
    if (r.right - r.left < 2)
        return;
    const int pad = ui::scalePx(4);
    InflateRect(&r, pad, pad);
    const ui::Palette &p = ui::palette();
    ui::fillRounded(dc, r, ui::scalePx(9), p.surface, 255, p.border, 255);
}

void paintChrome(HDC dc, int w, int h) {
    const ui::Palette &p = ui::palette();
    RECT all{0, 0, w, h};
    fillSolid(dc, all, p.windowBg);

    const int stripH = g.statusH;
    if (stripH > 0 && h > stripH) {
        RECT strip{0, h - stripH, w, h};
        fillSolid(dc, strip, p.surface);
        RECT line{0, h - stripH, w, h - stripH + 1};
        fillSolid(dc, line, p.border);
        RECT text{ui::scalePx(16), h - stripH, w - ui::scalePx(16), h};
        ui::drawTextLine(dc, g.statusText, text, ui::fontBody(), p.textMuted, DT_LEFT);
        if (!g.cursorText.empty())
            ui::drawTextLine(dc, g.cursorText, text, ui::fontMono(), p.text, DT_RIGHT);
    }

    frameField(dc, g.list);
    frameField(dc, g.edit);
    frameField(dc, g.xmin);
    frameField(dc, g.xmax);
    frameField(dc, g.ymin);
    frameField(dc, g.ymax);

    if (g.sidebarW > 0 && g.sidebarW < w) {
        RECT sep{g.sidebarW, 0, g.sidebarW + 1, std::max(0, h - stripH)};
        fillSolid(dc, sep, p.border);
    }
}

// Sidebar layout in device pixels: every metric is derived from a
// 96-dpi design in `ui::scalePx`, so the panel keeps its proportions on a
// scaled display instead of shrinking to illegible type.
void layoutControls(int w, int h) {
    g.compact = h < ui::scalePx(620) || w < ui::scalePx(560);
    const int pad = ui::scalePx(g.compact ? 12 : 16);
    const int gap = ui::scalePx(g.compact ? 6 : 8);
    const int ctlH = ui::scalePx(g.compact ? 24 : 30);
    const int capH = ui::scalePx(g.compact ? 14 : 16);
    const int capGap = ui::scalePx(g.compact ? 4 : 5);
    const int section = ui::scalePx(g.compact ? 10 : 14);
    const int chkH = ui::scalePx(g.compact ? 22 : 26);
    const int sidebarW = std::min(w / 2, ui::scalePx(304));
    const int statusH = ui::scalePx(28);
    g.sidebarW = sidebarW;
    g.statusH = statusH;
    const int cw = std::max(ui::scalePx(140), sidebarW - pad * 2);
    const int avail = std::max(1, h - statusH);
    int y = pad;

    MoveWindow(g.capRelations, pad, y, cw, capH, TRUE);
    y += capH + capGap;
    const int listTop = y;
    // Everything under the relation list has a fixed height; the list takes
    // whatever is left, down to a minimum before it starts squeezing the
    // controls below it.
    const int below = section + ctlH                                    // Add / Remove / Visible
        + section + capH + capGap + ctlH                                // expression caption + edit
        + section + capH + capGap + ctlH                                // examples
        + section + capH + capGap + ctlH + gap + ctlH + gap + ctlH      // range rows + buttons
        + section + capH + capGap + chkH + gap + chkH                   // display toggles
        + section + capH + capGap + ctlH                                // quality
        + pad;
    const int listMin = ui::scalePx(g.compact ? 48 : 80);
    int listH = std::max(listMin, avail - listTop - below);
    if (g.list)
        MoveWindow(g.list, pad, listTop, cw, listH, TRUE);
    y = listTop + listH + section;

    const int third = (cw - gap * 2) / 3;
    MoveWindow(GetDlgItem(g.hwnd, IDC_BTN_ADD), pad, y, third, ctlH, TRUE);
    MoveWindow(GetDlgItem(g.hwnd, IDC_BTN_REMOVE), pad + third + gap, y, third, ctlH, TRUE);
    MoveWindow(g.chkVisible, pad + (third + gap) * 2, y, third, ctlH, TRUE);
    y += ctlH + section;

    MoveWindow(g.capExpression, pad, y, cw, capH, TRUE);
    y += capH + capGap;
    const int applyW = ui::scalePx(60);
    MoveWindow(g.edit, pad + 2, y + 2, cw - applyW - gap - 4, ctlH - 4, TRUE);
    MoveWindow(GetDlgItem(g.hwnd, IDC_BTN_APPLY), pad + cw - applyW, y, applyW, ctlH, TRUE);
    y += ctlH + section;

    MoveWindow(g.capExamples, pad, y, cw, capH, TRUE);
    y += capH + capGap;
    MoveWindow(g.examples, pad, y, cw, ctlH, TRUE);
    y += ctlH + section;

    MoveWindow(g.capView, pad, y, cw, capH, TRUE);
    y += capH + capGap;
    const int lw = ui::scalePx(34);
    const int ew = std::max(ui::scalePx(52), (cw - gap - (lw + gap) * 2) / 2);
    const int col2 = pad + lw + gap + ew + gap;
    MoveWindow(g.lblXMin, pad, y, lw, ctlH, TRUE);
    MoveWindow(g.xmin, pad + lw + gap + 2, y + 2, ew - 4, ctlH - 4, TRUE);
    MoveWindow(g.lblXMax, col2, y, lw, ctlH, TRUE);
    MoveWindow(g.xmax, col2 + lw + gap + 2, y + 2, ew - 4, ctlH - 4, TRUE);
    y += ctlH + gap;
    MoveWindow(g.lblYMin, pad, y, lw, ctlH, TRUE);
    MoveWindow(g.ymin, pad + lw + gap + 2, y + 2, ew - 4, ctlH - 4, TRUE);
    MoveWindow(g.lblYMax, col2, y, lw, ctlH, TRUE);
    MoveWindow(g.ymax, col2 + lw + gap + 2, y + 2, ew - 4, ctlH - 4, TRUE);
    y += ctlH + gap;
    const int half = (cw - gap) / 2;
    MoveWindow(GetDlgItem(g.hwnd, IDC_BTN_VIEW_APPLY), pad, y, half, ctlH, TRUE);
    MoveWindow(GetDlgItem(g.hwnd, IDC_BTN_VIEW_RESET), pad + half + gap, y, half, ctlH, TRUE);
    y += ctlH + section;

    MoveWindow(g.capDisplay, pad, y, cw, capH, TRUE);
    y += capH + capGap;
    MoveWindow(g.chkGrid, pad, y, half, chkH, TRUE);
    MoveWindow(g.chkAxes, pad + half + gap, y, half, chkH, TRUE);
    y += chkH + gap;
    MoveWindow(g.chkTicks, pad, y, half, chkH, TRUE);
    MoveWindow(g.chkUncertain, pad + half + gap, y, half, chkH, TRUE);
    y += chkH + section;

    MoveWindow(g.capQuality, pad, y, cw, capH, TRUE);
    y += capH + capGap;
    MoveWindow(g.quality, pad, y, cw, ctlH, TRUE);

    if (g.status)
        MoveWindow(g.status, -ui::scalePx(4000), 0, ui::scalePx(10), ui::scalePx(10), TRUE);
    if (g.canvas.hwnd)
        MoveWindow(g.canvas.hwnd, sidebarW + 1, 0, std::max(1, w - sidebarW - 1), avail, TRUE);
}
