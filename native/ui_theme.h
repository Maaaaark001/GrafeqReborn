#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>

// Shared visual language for the Win32 front end.  Everything is measured in
// DIPs (device independent pixels, 96 = 100%) and scaled once per monitor DPI,
// so the sidebar keeps the same proportions on a 150% display as on a 100%
// one.  Painting helpers draw anti-aliased rounded shapes by supersampling
// into a 32-bit DIB and compositing with AlphaBlend; GDI has no such primitive.
namespace ui {

struct Palette {
    COLORREF windowBg;      // sidebar panel behind the controls
    COLORREF surface;       // cards, fields, buttons
    COLORREF surfaceHover;
    COLORREF surfacePressed;
    COLORREF border;
    COLORREF borderStrong;
    COLORREF text;
    COLORREF textMuted;
    COLORREF textDisabled;
    COLORREF accent;        // focus ring, selection bar
    COLORREF accentSoft;    // selection tint
    COLORREF primary;       // primary button fill
    COLORREF primaryHover;
    COLORREF primaryPressed;
    COLORREF textOnPrimary;
    COLORREF danger;
    COLORREF shadow;        // soft drop shadow under cards
};

struct Metrics {
    int scale = 100;        // percent of 96 DPI
    int pad = 16;           // sidebar inner padding
    int gap = 8;            // control spacing
    int radius = 6;         // corner radius
    int controlH = 30;      // button / field height
    int rowH = 30;          // list row height
    int captionH = 16;
    int statusH = 28;
    int sidebarW = 304;
};

// Reads the DPI of the monitor hosting `hwnd`, creates the fonts and caches
// the palette.  Safe to call again after WM_DPICHANGED.
void init(HWND hwnd);
void shutdown();
// Rebuilds the cached palette from the current Windows colour / high-contrast
// settings without recreating the fonts.  The caller repaints its windows.
void refreshPalette();

int scalePx(int dip);
double scaleF(int dip);
const Palette &palette();
const Metrics &metrics();
int dpi();

HFONT fontBody();
HFONT fontCaption();
HFONT fontSemibold();
HFONT fontTitle();
HFONT fontMono();

// Rounded rectangle filled with `fill` at `fillAlpha` (0..255) plus an
// optional 1px inner stroke.  Drawn anti-aliased and blended over whatever
// is already in `dc`.
void fillRounded(HDC dc, RECT r, int radiusPx, COLORREF fill, int fillAlpha,
                 COLORREF stroke, int strokeAlpha);
void fillRectAlpha(HDC dc, RECT r, COLORREF fill, int alpha);

// Single line of text vertically centred in `r`, clipped to it.
void drawTextLine(HDC dc, const std::wstring &text, RECT r, HFONT font,
                  COLORREF color, UINT extraFlags = DT_LEFT);

// Registers the GqButton / GqCheck window classes.  GqButton is a push
// button (BS_DEFPUSHBUTTON marks the primary action); GqCheck is an
// auto-toggling checkbox that answers BM_GETCHECK / BM_SETCHECK so the rest
// of the app can treat it like a real BUTTON control.
bool registerControls(HINSTANCE instance);
bool isChecked(HWND control);
void setChecked(HWND control, bool value);
// Marks a GqButton as the primary (filled) action.
void setPrimary(HWND control, bool primary);

} // namespace ui
