#include "ui_theme.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include <windowsx.h>

namespace ui {
namespace {

Palette g_palette;
Metrics g_metrics;
int g_dpi = 96;
HFONT g_fontBody = nullptr;
HFONT g_fontCaption = nullptr;
HFONT g_fontSemibold = nullptr;
HFONT g_fontTitle = nullptr;
HFONT g_fontMono = nullptr;

const wchar_t *kButtonClass = L"GqButton";
const wchar_t *kCheckClass = L"GqCheck";

struct CtlState {
    bool isCheck = false;
    bool primary = false;
    bool checked = false;
    bool hover = false;
    bool pressed = false;
    bool tracking = false;
    bool focused = false;
    HFONT font = nullptr;
};

CtlState *stateOf(HWND hwnd) {
    return reinterpret_cast<CtlState *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

// Mix two colours: percent 0 keeps `a`, 100 returns `b`.
COLORREF blendColor(COLORREF a, COLORREF b, int percent) {
    auto mix = [percent](int x, int y) { return x + ((y - x) * percent + 50) / 100; };
    return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)),
               mix(GetBValue(a), GetBValue(b)));
}

bool highContrastActive() {
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0))
        return false;
    return (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

void buildPalette() {
    if (highContrastActive()) {
        // High contrast: take the main roles from the system colour scheme
        // so the UI keeps the user's contrast settings.  Hover/pressed tints
        // are blended from the window and text colours, which stays readable
        // in every high-contrast theme.
        const COLORREF win = GetSysColor(COLOR_WINDOW);
        const COLORREF winText = GetSysColor(COLOR_WINDOWTEXT);
        g_palette.windowBg = win;
        g_palette.surface = win;
        g_palette.surfaceHover = blendColor(win, winText, 8);
        g_palette.surfacePressed = blendColor(win, winText, 16);
        g_palette.border = GetSysColor(COLOR_BTNSHADOW);
        g_palette.borderStrong = GetSysColor(COLOR_BTNTEXT);
        g_palette.text = winText;
        g_palette.textMuted = winText;
        g_palette.textDisabled = GetSysColor(COLOR_GRAYTEXT);
        g_palette.accent = GetSysColor(COLOR_HIGHLIGHT);
        g_palette.accentSoft = blendColor(win, winText, 18);
        g_palette.primary = GetSysColor(COLOR_HIGHLIGHT);
        g_palette.primaryHover = GetSysColor(COLOR_HIGHLIGHT);
        g_palette.primaryPressed = GetSysColor(COLOR_HIGHLIGHT);
        g_palette.textOnPrimary = GetSysColor(COLOR_HIGHLIGHTTEXT);
        g_palette.danger = GetSysColor(COLOR_HIGHLIGHT);
        g_palette.shadow = GetSysColor(COLOR_BTNSHADOW);
        return;
    }
    g_palette.windowBg = RGB(246, 247, 249);
    g_palette.surface = RGB(255, 255, 255);
    g_palette.surfaceHover = RGB(242, 244, 247);
    g_palette.surfacePressed = RGB(232, 235, 240);
    g_palette.border = RGB(227, 231, 236);
    g_palette.borderStrong = RGB(203, 210, 219);
    g_palette.text = RGB(27, 33, 48);
    g_palette.textMuted = RGB(102, 112, 133);
    g_palette.textDisabled = RGB(152, 160, 175);
    g_palette.accent = RGB(46, 107, 230);
    g_palette.accentSoft = RGB(232, 240, 254);
    g_palette.primary = RGB(27, 33, 48);
    g_palette.primaryHover = RGB(42, 50, 66);
    g_palette.primaryPressed = RGB(17, 22, 36);
    g_palette.textOnPrimary = RGB(255, 255, 255);
    g_palette.danger = RGB(217, 45, 32);
    g_palette.shadow = RGB(208, 214, 222);
}

HFONT makeFont(int point100, int weight, const wchar_t *face) {
    return CreateFontW(-MulDiv(point100, g_dpi, 7200), 0, 0, 0, weight, FALSE, FALSE,
                       FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}

void destroyFonts() {
    HFONT *fonts[] = {&g_fontBody, &g_fontCaption, &g_fontSemibold, &g_fontTitle,
                      &g_fontMono};
    for (HFONT *f : fonts) {
        if (*f) {
            DeleteObject(*f);
            *f = nullptr;
        }
    }
}

void createFonts() {
    destroyFonts();
    g_fontBody = makeFont(950, FW_NORMAL, L"Segoe UI");
    g_fontCaption = makeFont(780, FW_SEMIBOLD, L"Segoe UI");
    g_fontSemibold = makeFont(950, FW_SEMIBOLD, L"Segoe UI");
    g_fontTitle = makeFont(1300, FW_SEMIBOLD, L"Segoe UI");
    g_fontMono = makeFont(950, FW_NORMAL, L"Consolas");
    if (!g_fontBody)
        g_fontBody = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    if (!g_fontCaption)
        g_fontCaption = g_fontBody;
    if (!g_fontSemibold)
        g_fontSemibold = g_fontBody;
    if (!g_fontTitle)
        g_fontTitle = g_fontBody;
    if (!g_fontMono)
        g_fontMono = g_fontBody;
}

// Signed distance to a rounded rectangle centred on (cx, cy).
inline double roundedSdf(double x, double y, double cx, double cy, double hw,
                         double hh, double radius) {
    double dx = std::fabs(x - cx) - (hw - radius);
    double dy = std::fabs(y - cy) - (hh - radius);
    if (dx < 0.0)
        dx = 0.0;
    if (dy < 0.0)
        dy = 0.0;
    if (dx == 0.0 && dy == 0.0)
        return -radius;
    return std::sqrt(dx * dx + dy * dy) - radius;
}

bool isEnabledWindow(HWND hwnd) {
    return (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_DISABLED) == 0;
}

void notifyParent(HWND hwnd) {
    SendMessageW(GetParent(hwnd), WM_COMMAND,
                 MAKEWPARAM(GetDlgCtrlID(hwnd), BN_CLICKED),
                 reinterpret_cast<LPARAM>(hwnd));
}

void click(HWND hwnd) {
    CtlState *s = stateOf(hwnd);
    if (!s || !isEnabledWindow(hwnd))
        return;
    if (s->isCheck) {
        s->checked = !s->checked;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    notifyParent(hwnd);
}

void paintButton(HDC dc, HWND hwnd, const CtlState &s) {
    const Palette &p = palette();
    RECT rc;
    GetClientRect(hwnd, &rc);
    HBRUSH bg = CreateSolidBrush(p.windowBg);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    const bool enabled = isEnabledWindow(hwnd);
    COLORREF fill;
    COLORREF stroke;
    COLORREF text;
    if (!enabled) {
        fill = p.surface;
        stroke = p.border;
        text = p.textDisabled;
    } else if (s.primary) {
        fill = s.pressed ? p.primaryPressed : (s.hover ? p.primaryHover : p.primary);
        stroke = fill;
        text = p.textOnPrimary;
    } else {
        fill = s.pressed ? p.surfacePressed : (s.hover ? p.surfaceHover : p.surface);
        stroke = s.hover ? p.accent : p.borderStrong;
        text = p.text;
    }
    fillRounded(dc, rc, scalePx(metrics().radius), fill, 255, stroke, 255);
    if (s.focused && enabled)
        fillRounded(dc, rc, scalePx(metrics().radius), p.accent, 0, p.accent, 190);
    wchar_t label[256];
    GetWindowTextW(hwnd, label, 256);
    RECT tr = rc;
    if (s.pressed)
        OffsetRect(&tr, 0, scalePx(1));
    drawTextLine(dc, label, tr, s.font ? s.font : fontBody(), text, DT_CENTER);
}

void paintCheck(HDC dc, HWND hwnd, const CtlState &s) {
    const Palette &p = palette();
    RECT rc;
    GetClientRect(hwnd, &rc);
    HBRUSH bg = CreateSolidBrush(p.windowBg);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    const bool enabled = isEnabledWindow(hwnd);
    const int box = scalePx(16);
    const int top = rc.top + ((rc.bottom - rc.top) - box) / 2;
    RECT br{rc.left + scalePx(1), top, rc.left + scalePx(1) + box, top + box};
    const int radius = scalePx(4);
    if (s.checked) {
        const COLORREF fill = enabled ? (s.hover ? p.primaryHover : p.primary) : p.borderStrong;
        fillRounded(dc, br, radius, fill, 255, fill, 255);
        HPEN pen = CreatePen(PS_SOLID, std::max(2, scalePx(2)), p.textOnPrimary);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        const double x0 = br.left + box * 0.24, y0 = br.top + box * 0.52;
        const double x1 = br.left + box * 0.43, y1 = br.top + box * 0.70;
        const double x2 = br.left + box * 0.76, y2 = br.top + box * 0.30;
        POINT pts[3] = {{static_cast<LONG>(std::lround(x0)),
                         static_cast<LONG>(std::lround(y0))},
                        {static_cast<LONG>(std::lround(x1)),
                         static_cast<LONG>(std::lround(y1))},
                        {static_cast<LONG>(std::lround(x2)),
                         static_cast<LONG>(std::lround(y2))}};
        Polyline(dc, pts, 3);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
    } else {
        const COLORREF fill = s.pressed ? p.surfacePressed : p.surface;
        const COLORREF stroke = s.hover && enabled ? p.accent : p.borderStrong;
        fillRounded(dc, br, radius, fill, 255, stroke, 255);
    }
    if (s.focused && enabled)
        fillRounded(dc, br, radius, p.accent, 0, p.accent, 190);
    wchar_t label[256];
    GetWindowTextW(hwnd, label, 256);
    RECT lr{br.right + scalePx(8), rc.top, rc.right, rc.bottom};
    drawTextLine(dc, label, lr, s.font ? s.font : fontBody(),
                 enabled ? p.text : p.textDisabled, DT_LEFT);
}

void startTracking(HWND hwnd, CtlState &s) {
    if (s.tracking)
        return;
    TRACKMOUSEEVENT tme{};
    tme.cbSize = sizeof(tme);
    tme.dwFlags = TME_LEAVE;
    tme.hwndTrack = hwnd;
    TrackMouseEvent(&tme);
    s.tracking = true;
}

LRESULT CALLBACK controlProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    CtlState *s = stateOf(hwnd);
    switch (msg) {
    case WM_NCCREATE: {
        auto *state = new CtlState();
        wchar_t cls[64];
        GetClassNameW(hwnd, cls, 64);
        // A control is a checkbox when it is a GqCheck *or* when it was
        // created with a checkbox button style, so callers can keep writing
        // the familiar CreateWindowW(L"BUTTON", ..., BS_AUTOCHECKBOX) idiom
        // and still get the themed glyph instead of a push button that never
        // reports its check state.
        const LONG buttonType = GetWindowLongPtrW(hwnd, GWL_STYLE) & BS_TYPEMASK;
        state->isCheck =
            wcscmp(cls, kCheckClass) == 0 || buttonType == BS_AUTOCHECKBOX ||
            buttonType == BS_CHECKBOX || buttonType == BS_AUTO3STATE ||
            buttonType == BS_3STATE;
        state->primary = (GetWindowLongPtrW(hwnd, GWL_STYLE) & BS_DEFPUSHBUTTON) != 0;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        // Hand WM_NCCREATE to the default procedure: the window keeps its
        // own title storage only when the class defers here, and the caption
        // passed to CreateWindowExW is what the control paints.
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_GETDLGCODE:
        return DLGC_BUTTON | DLGC_WANTCHARS;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (s) {
            if (s->isCheck)
                paintCheck(dc, hwnd, *s);
            else
                paintButton(dc, hwnd, *s);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (s && isEnabledWindow(hwnd)) {
            s->pressed = true;
            SetCapture(hwnd);
            SetFocus(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        if (s && s->pressed) {
            s->pressed = false;
            if (GetCapture() == hwnd)
                ReleaseCapture();
            RECT rc;
            GetClientRect(hwnd, &rc);
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            InvalidateRect(hwnd, nullptr, FALSE);
            if (PtInRect(&rc, pt))
                click(hwnd);
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (s) {
            startTracking(hwnd, *s);
            if (!s->hover) {
                s->hover = true;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        if (s) {
            s->tracking = false;
            s->hover = false;
            if (!s->pressed)
                InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (s) {
            if (wp == VK_SPACE) {
                s->pressed = true;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (wp == VK_RETURN && !s->isCheck) {
                click(hwnd);
                return 0;
            }
        }
        break;
    case WM_KEYUP:
        if (s && wp == VK_SPACE && s->pressed) {
            s->pressed = false;
            InvalidateRect(hwnd, nullptr, FALSE);
            click(hwnd);
            return 0;
        }
        break;
    case WM_SETFOCUS:
        if (s)
            s->focused = true;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_KILLFOCUS:
        if (s) {
            s->focused = false;
            s->pressed = false;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_ENABLE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_SETTEXT:
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    case WM_SETFONT:
        if (s)
            s->font = reinterpret_cast<HFONT>(wp);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_GETFONT:
        return s ? reinterpret_cast<LRESULT>(s->font) : 0;
    case BM_GETCHECK:
        return s && s->checked ? BST_CHECKED : BST_UNCHECKED;
    case BM_SETCHECK:
        if (s) {
            s->checked = wp == BST_CHECKED;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case BM_CLICK:
        click(hwnd);
        return 0;
    case WM_DESTROY:
        delete s;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

void init(HWND hwnd) {
    typedef UINT(WINAPI * GetDpiForWindowFn)(HWND);
    HMODULE user = GetModuleHandleW(L"user32.dll");
    auto getDpi = reinterpret_cast<GetDpiForWindowFn>(
        user ? reinterpret_cast<void *>(GetProcAddress(user, "GetDpiForWindow")) : nullptr);
    UINT dpiNow = getDpi && hwnd ? getDpi(hwnd) : 96;
    if (dpiNow == 0)
        dpiNow = 96;
    if (dpiNow == static_cast<UINT>(g_dpi) && g_fontBody)
        return;
    g_dpi = static_cast<int>(dpiNow);
    g_metrics.scale = MulDiv(100, g_dpi, 96);
    buildPalette();
    createFonts();
}

void refreshPalette() {
    buildPalette();
}

void shutdown() {
    destroyFonts();
}

int dpi() { return g_dpi; }

int scalePx(int dip) { return MulDiv(dip, g_dpi, 96); }

double scaleF(int dip) { return double(dip) * double(g_dpi) / 96.0; }

const Palette &palette() { return g_palette; }

const Metrics &metrics() { return g_metrics; }

HFONT fontBody() { return g_fontBody; }

HFONT fontCaption() { return g_fontCaption; }

HFONT fontSemibold() { return g_fontSemibold; }

HFONT fontTitle() { return g_fontTitle; }

HFONT fontMono() { return g_fontMono; }

void fillRounded(HDC dc, RECT r, int radiusPx, COLORREF fill, int fillAlpha,
                 COLORREF stroke, int strokeAlpha) {
    const int w = r.right - r.left;
    const int h = r.bottom - r.top;
    if (w <= 0 || h <= 0 || dc == nullptr)
        return;
    fillAlpha = std::clamp(fillAlpha, 0, 255);
    strokeAlpha = std::clamp(strokeAlpha, 0, 255);
    if (fillAlpha == 0 && strokeAlpha == 0)
        return;
    const double rad = std::clamp(double(radiusPx), 0.0,
                                  std::min(double(w), double(h)) * 0.5);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!mem || !bmp || !bits) {
        if (bmp)
            DeleteObject(bmp);
        if (mem)
            DeleteDC(mem);
        if (fillAlpha == 255) {
            HBRUSH brush = CreateSolidBrush(fill);
            FillRect(dc, &r, brush);
            DeleteObject(brush);
        }
        return;
    }
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    const unsigned char fr = GetRValue(fill), fg = GetGValue(fill), fb = GetBValue(fill);
    const unsigned char sr = GetRValue(stroke), sg = GetGValue(stroke),
                        sb = GetBValue(stroke);
    auto *px = static_cast<unsigned char *>(bits);
    const double cx = w * 0.5, cy = h * 0.5, hw = w * 0.5, hh = h * 0.5;
    const int kSamples = 4;
    const double step = 1.0 / kSamples;
    const double fa0 = fillAlpha / 255.0;
    const double sa0 = strokeAlpha / 255.0;
    for (int y = 0; y < h; ++y) {
        unsigned char *row = px + std::size_t(y) * std::size_t(w) * 4;
        for (int x = 0; x < w; ++x) {
            const double d = roundedSdf(x + 0.5, y + 0.5, cx, cy, hw, hh, rad);
            double fc = 0.0, sc = 0.0;
            if (d <= -0.75) {
                fc = 1.0;
            } else if (d < 0.75) {
                int inside = 0, onEdge = 0;
                for (int sy = 0; sy < kSamples; ++sy) {
                    for (int sx = 0; sx < kSamples; ++sx) {
                        const double dd = roundedSdf(x + (sx + 0.5) * step,
                                                     y + (sy + 0.5) * step, cx, cy,
                                                     hw, hh, rad);
                        if (dd <= 0.0)
                            ++inside;
                        if (dd > -0.55 && dd <= 0.55)
                            ++onEdge;
                    }
                }
                fc = double(inside) / double(kSamples * kSamples);
                sc = double(onEdge) / double(kSamples * kSamples);
            }
            const double fa = fa0 * fc;
            const double sa = sa0 * sc;
            const double a = sa + fa * (1.0 - sa);
            if (a <= 0.0) {
                row[x * 4 + 0] = 0;
                row[x * 4 + 1] = 0;
                row[x * 4 + 2] = 0;
                row[x * 4 + 3] = 0;
                continue;
            }
            row[x * 4 + 0] = static_cast<unsigned char>(std::clamp(
                sb * sa + fb * fa * (1.0 - sa), 0.0, 255.0));
            row[x * 4 + 1] = static_cast<unsigned char>(std::clamp(
                sg * sa + fg * fa * (1.0 - sa), 0.0, 255.0));
            row[x * 4 + 2] = static_cast<unsigned char>(std::clamp(
                sr * sa + fr * fa * (1.0 - sa), 0.0, 255.0));
            row[x * 4 + 3] = static_cast<unsigned char>(std::lround(a * 255.0));
        }
    }
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    AlphaBlend(dc, r.left, r.top, w, h, mem, 0, 0, w, h, bf);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void fillRectAlpha(HDC dc, RECT r, COLORREF fill, int alpha) {
    fillRounded(dc, r, 0, fill, alpha, fill, 0);
}

void drawTextLine(HDC dc, const std::wstring &text, RECT r, HFONT font,
                  COLORREF color, UINT extraFlags) {
    HGDIOBJ oldFont = SelectObject(dc, font ? font : fontBody());
    const int oldMode = SetBkMode(dc, TRANSPARENT);
    const COLORREF oldColor = SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), int(text.size()), &r,
              extraFlags | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SetTextColor(dc, oldColor);
    SetBkMode(dc, oldMode);
    SelectObject(dc, oldFont);
}

const wchar_t *kComboClass = L"GqCombo";

// A drop-down that answers the CB_* messages the rest of the app already
// uses, so callers keep writing CB_ADDSTRING / CB_SETCURSEL / CB_GETCURSEL
// while the field itself is a themed card instead of a 3D system combo.
struct ComboState {
    std::vector<std::wstring> items;
    int sel = -1;
    bool hover = false;
    bool tracking = false;
    HFONT font = nullptr;
};

ComboState *comboOf(HWND hwnd) {
    return reinterpret_cast<ComboState *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

void comboNotify(HWND hwnd, int code) {
    SendMessageW(GetParent(hwnd), WM_COMMAND,
                 MAKEWPARAM(GetDlgCtrlID(hwnd), code),
                 reinterpret_cast<LPARAM>(hwnd));
}

void comboPaint(HDC dc, HWND hwnd, const ComboState &s) {
    const Palette &p = palette();
    RECT rc;
    GetClientRect(hwnd, &rc);
    HBRUSH bg = CreateSolidBrush(p.windowBg);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    const bool enabled = isEnabledWindow(hwnd);
    const bool open = GetCapture() == hwnd;
    const COLORREF fill = open ? p.surfacePressed : (s.hover ? p.surfaceHover : p.surface);
    const COLORREF stroke = !enabled ? p.border : (s.hover || open ? p.accent : p.borderStrong);
    fillRounded(dc, rc, scalePx(metrics().radius), fill, 255, stroke, 255);

    // Chevron: a flat "v" in the muted text colour, not a beveled arrow.
    const int cx = rc.right - scalePx(15);
    const int cy = (rc.top + rc.bottom) / 2;
    const int a = scalePx(4);
    HPEN pen = CreatePen(PS_SOLID, std::max(1, scalePx(2)),
                         enabled ? p.textMuted : p.textDisabled);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    POINT chev[3] = {{cx - a, cy - a / 2}, {cx, cy + a}, {cx + a, cy - a / 2}};
    Polyline(dc, chev, 3);
    SelectObject(dc, oldPen);
    DeleteObject(pen);

    RECT tr{rc.left + scalePx(12), rc.top, cx - a - scalePx(4), rc.bottom};
    const std::wstring text = (s.sel >= 0 && s.sel < int(s.items.size()))
                                  ? s.items[std::size_t(s.sel)]
                                  : std::wstring();
    drawTextLine(dc, text, tr, s.font ? s.font : fontBody(),
                 enabled ? p.text : p.textDisabled, DT_LEFT | DT_END_ELLIPSIS);
}

void comboCommit(HWND hwnd, int index) {
    ComboState *s = comboOf(hwnd);
    if (!s || index < 0 || index >= int(s->items.size()) || index == s->sel)
        return;
    s->sel = index;
    InvalidateRect(hwnd, nullptr, FALSE);
    comboNotify(hwnd, CBN_SELCHANGE);
}

void comboOpen(HWND hwnd) {
    ComboState *s = comboOf(hwnd);
    if (!s || !isEnabledWindow(hwnd) || s->items.empty())
        return;
    RECT rc;
    GetWindowRect(hwnd, &rc);
    HMENU menu = CreatePopupMenu();
    for (int i = 0; i < int(s->items.size()); ++i)
        AppendMenuW(menu, MF_STRING | (i == s->sel ? MF_CHECKED : MF_UNCHECKED),
                    UINT_PTR(i + 1), s->items[std::size_t(i)].c_str());
    SetForegroundWindow(hwnd);
    const UINT flags = TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_NONOTIFY;
    const int cmd = int(TrackPopupMenuEx(menu, flags, rc.left, rc.bottom + scalePx(2), hwnd,
                                         nullptr));
    DestroyMenu(menu);
    if (cmd > 0)
        comboCommit(hwnd, cmd - 1);
}

LRESULT CALLBACK comboProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ComboState *s = comboOf(hwnd);
    switch (msg) {
    case WM_NCCREATE: {
        auto *state = new ComboState();
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (s)
            comboPaint(dc, hwnd, *s);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (s && isEnabledWindow(hwnd)) {
            SetFocus(hwnd);
            comboOpen(hwnd);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (s) {
            if (!s->tracking) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                s->tracking = true;
            }
            if (!s->hover) {
                s->hover = true;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        if (s) {
            s->tracking = false;
            s->hover = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (s && isEnabledWindow(hwnd)) {
            if (wp == VK_SPACE || wp == VK_RETURN ||
                (wp == VK_DOWN && (GetKeyState(VK_MENU) & 0x8000))) {
                comboOpen(hwnd);
                return 0;
            }
            if (wp == VK_DOWN || wp == VK_RIGHT) {
                comboCommit(hwnd, s->sel + 1);
                return 0;
            }
            if (wp == VK_UP || wp == VK_LEFT) {
                comboCommit(hwnd, s->sel - 1);
                return 0;
            }
        }
        break;
    case CB_ADDSTRING: {
        if (!s)
            return 0;
        const wchar_t *text = reinterpret_cast<const wchar_t *>(lp);
        s->items.emplace_back(text ? text : L"");
        InvalidateRect(hwnd, nullptr, FALSE);
        return LRESULT(s->items.size()) - 1;
    }
    case CB_RESETCONTENT:
        if (s) {
            s->items.clear();
            s->sel = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case CB_GETCOUNT:
        return s ? LRESULT(s->items.size()) : 0;
    case CB_SETCURSEL:
        if (s) {
            const LRESULT old = s->sel;
            s->sel = int(wp);
            InvalidateRect(hwnd, nullptr, FALSE);
            return old;
        }
        return 0;
    case CB_GETCURSEL:
        return s ? LRESULT(s->sel) : -1;
    case CB_GETLBTEXT: {
        if (!s || !lp)
            return 0;
        const int index = int(wp);
        if (index < 0 || index >= int(s->items.size()))
            return 0;
        wchar_t *buf = reinterpret_cast<wchar_t *>(lp);
        const std::wstring &text = s->items[std::size_t(index)];
        for (std::size_t i = 0; i < text.size(); ++i)
            buf[i] = text[i];
        buf[text.size()] = L'\0';
        return LRESULT(text.size());
    }
    case WM_SETTEXT:
        // The caption CreateWindowExW hands over at creation is empty for a
        // drop-down (its choices arrive through CB_ADDSTRING), so an empty
        // caption must not become item 0.
        if (s && wp && reinterpret_cast<const wchar_t *>(wp)[0]) {
            s->items.assign(1, reinterpret_cast<const wchar_t *>(wp));
            s->sel = 0;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return TRUE;
    case WM_GETTEXT: {
        if (!s || !lp || wp == 0)
            return 0;
        const std::wstring text = (s->sel >= 0 && s->sel < int(s->items.size()))
                                      ? s->items[std::size_t(s->sel)]
                                      : std::wstring();
        const std::size_t n = std::min(text.size(), std::size_t(wp) - 1);
        wchar_t *buf = reinterpret_cast<wchar_t *>(lp);
        for (std::size_t i = 0; i < n; ++i)
            buf[i] = text[i];
        buf[n] = L'\0';
        return LRESULT(n);
    }
    case WM_SETFONT:
        if (s) {
            s->font = reinterpret_cast<HFONT>(wp);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_GETFONT:
        return s ? reinterpret_cast<LRESULT>(s->font) : 0;
    case WM_ENABLE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_DESTROY:
        delete s;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool registerControls(HINSTANCE instance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = controlProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kButtonClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;
    wc.lpszClassName = kCheckClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;
    wc.lpfnWndProc = comboProc;
    wc.lpszClassName = kComboClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;
    return true;
}

bool isChecked(HWND control) {
    CtlState *s = stateOf(control);
    return s && s->checked;
}

void setChecked(HWND control, bool value) {
    CtlState *s = stateOf(control);
    if (!s || s->checked == value)
        return;
    s->checked = value;
    InvalidateRect(control, nullptr, FALSE);
}

void setPrimary(HWND control, bool primary) {
    CtlState *s = stateOf(control);
    if (!s || s->primary == primary)
        return;
    s->primary = primary;
    InvalidateRect(control, nullptr, FALSE);
}

} // namespace ui