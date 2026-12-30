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

void applyRelationEdit() {
    if (g.selected < 0 || g.selected >= int(g.doc.relations.size()))
        return;
    const std::string raw = windowText(g.edit);
    std::string normalized, error, type;
    if (!gu::validateRelation(raw, &normalized, &error, &type)) {
        MessageBoxW(g.hwnd, (L"Invalid relation:\n" + toWide(error)).c_str(),
                    L"GrafeqReborn", MB_ICONERROR | MB_OK);
        return;
    }
    RelationItem &rel = g.doc.relations[std::size_t(g.selected)];
    rel.expression = normalized;
    rel.type = type;
    rel.error.clear();
    rel.valid = true;
    const int polarPref = gu::relationPolarPreference(normalized);
    if (polarPref >= 0) {
        g.doc.polar = polarPref == 1;
        checkMenuState();
    }
    g.doc.modified = true;
    syncList();
    updateTitle();
    scheduleRender();
}

void addRelation() {
    RelationItem rel;
    rel.expression = "y = sin(x)";
    rel.type = "explicit_x";
    rel.color = kPalette[g.doc.relations.size() % (sizeof(kPalette) / sizeof(kPalette[0]))];
    g.doc.relations.push_back(rel);
    g.selected = int(g.doc.relations.size()) - 1;
    g.doc.modified = true;
    syncList();
    updateTitle();
    SetFocus(g.edit);
    scheduleRender();
}

void removeRelation() {
    if (g.doc.relations.size() <= 1) {
        MessageBoxW(g.hwnd, L"At least one relation is required.", kTitle,
                    MB_ICONINFORMATION | MB_OK);
        return;
    }
    if (g.selected < 0)
        return;
    g.doc.relations.erase(g.doc.relations.begin() + g.selected);
    if (g.selected >= int(g.doc.relations.size()))
        g.selected = int(g.doc.relations.size()) - 1;
    g.doc.modified = true;
    syncList();
    updateTitle();
    scheduleRender();
}

void applyVisible() {
    if (g.selected < 0 || g.selected >= int(g.doc.relations.size()))
        return;
    g.doc.relations[std::size_t(g.selected)].visible =
        SendMessageW(g.chkVisible, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g.doc.modified = true;
    syncList();
    updateTitle();
    scheduleRender();
}

bool getDouble(HWND edit, double &out) {
    std::string s = trim(windowText(edit));
    if (s.empty())
        return false;
    char *end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end && *end == '\0' && std::isfinite(out);
}

// A view whose span is only a few ULPs of its coordinates makes every
// arithmetic step a no-op (the grid and tick loops would never advance) and
// cannot produce a meaningful picture.  Require at least 16 distinct doubles
// across each axis.
bool viewSpanUsable(double lo, double hi) {
    if (!std::isfinite(lo) || !std::isfinite(hi) || !(hi > lo))
        return false;
    const double scale = std::max(std::fabs(lo), std::fabs(hi));
    if (scale == 0.0)
        return true;
    const double ulp = std::nextafter(scale, std::numeric_limits<double>::infinity()) - scale;
    return (hi - lo) >= 16.0 * ulp;
}

void applyViewControls() {
    double a, b, c, d;
    if (g.doc.polar) {
        if (!getDouble(g.xmin, a) || !getDouble(g.xmax, b) ||
            !getDouble(g.ymin, c) || !getDouble(g.ymax, d)) {
            MessageBoxW(g.hwnd,
                L"Polar range must be four finite numbers: rmin, rmax, "
                L"theta min and theta max (degrees).",
                kTitle, MB_ICONERROR | MB_OK);
            return;
        }
        const bool radialOk = a >= 0.0 && b >= 0.0 && (b == 0.0 || b > a);
        GraphDoc probe = g.doc;
        probe.polarThetaMin = c;
        probe.polarThetaMax = d;
        double start = 0.0, span = 0.0;
        const bool partial = gu::polarThetaScope(probe, start, span);
        const bool thetaOk = !partial || span > 1e-9;
        if (!radialOk || !thetaOk) {
            MessageBoxW(g.hwnd,
                L"Require rmin >= 0, rmax > rmin (0 means auto), and a "
                L"nonempty theta interval in degrees.",
                kTitle, MB_ICONERROR | MB_OK);
            return;
        }
        g.doc.polarRMin = a;
        g.doc.polarRMax = b;
        g.doc.polarThetaMin = c;
        g.doc.polarThetaMax = d;
        g.doc.modified = true;
        g.canvas.invalidate();
        updateViewControls();
        updateTitle();
        scheduleRender();
        return;
    }
    if (!getDouble(g.xmin, a) || !getDouble(g.xmax, b) ||
        !getDouble(g.ymin, c) || !getDouble(g.ymax, d) ||
        !viewSpanUsable(a, b) || !viewSpanUsable(c, d)) {
        MessageBoxW(g.hwnd, L"View range must be four numbers with xmax > xmin and ymax > ymin.",
                    kTitle, MB_ICONERROR | MB_OK);
        return;
    }
    g.doc.xmin = a; g.doc.xmax = b; g.doc.ymin = c; g.doc.ymax = d;
    g.doc.modified = true;
    g.canvas.invalidate();
    updateTitle();
    scheduleRender();
}

void resetView() {
    g.doc.xmin = -10.0; g.doc.xmax = 10.0;
    g.doc.ymin = -8.0; g.doc.ymax = 8.0;
    if (g.doc.polar) {
        g.doc.polarRMin = 0.0;
        g.doc.polarRMax = 0.0; // auto: default 0..10 for the -10..10 view
        g.doc.polarThetaMin = 0.0;
        g.doc.polarThetaMax = 360.0;
        g.doc.polarPanX = 0.0;
        g.doc.polarPanY = 0.0;
    }
    g.doc.modified = true;
    g.canvas.invalidate();
    updateViewControls();
    updateTitle();
    scheduleRender();
}

void zoomView(double factor) {
    if (g.doc.polar) {
        if (!gu::zoomPolarScope(g.doc, factor))
            return;
        g.doc.modified = true;
        g.canvas.invalidate();
        g.canvas.setRendering(true);
        updateViewControls();
        updateTitle();
        scheduleRender();
        return;
    }
    const double cx = (g.doc.xmin + g.doc.xmax) * 0.5;
    const double cy = (g.doc.ymin + g.doc.ymax) * 0.5;
    const double nxmin = cx + (g.doc.xmin - cx) * factor;
    const double nxmax = cx + (g.doc.xmax - cx) * factor;
    const double nymin = cy + (g.doc.ymin - cy) * factor;
    const double nymax = cy + (g.doc.ymax - cy) * factor;
    if (!viewSpanUsable(nxmin, nxmax) || !viewSpanUsable(nymin, nymax))
        return;
    g.doc.xmin = nxmin; g.doc.xmax = nxmax;
    g.doc.ymin = nymin; g.doc.ymax = nymax;
    g.doc.modified = true;
    g.canvas.invalidate();
    updateViewControls();
    updateTitle();
    scheduleRender();
}

void toggleDisplay(int cmd) {
    bool rebind = false;
    if (cmd == CMD_GRID) g.doc.grid = !g.doc.grid;
    else if (cmd == CMD_POLAR) g.doc.polar = !g.doc.polar;
    else if (cmd == CMD_AXES) g.doc.axes = !g.doc.axes;
    else if (cmd == CMD_TICKS) g.doc.ticks = !g.doc.ticks;
    else if (cmd == CMD_UNCERTAIN) g.doc.uncertain = !g.doc.uncertain;
    else if (cmd == CMD_GPU) g.doc.gpuPreview = !g.doc.gpuPreview;
    else if (cmd == CMD_BINDING) {
        g.doc.bindingNormal = !g.doc.bindingNormal;
        rebind = true;
    }
    if (rebind) {
        gq_set_binding_mode(g.doc.bindingNormal ? 1 : 0);
        // The same expression text can mean a different function under the
        // other binding mode, so cached leaves of the old reading are not
        // reusable.
        g.leafCache.clear();
        for (RelationItem &rel : g.doc.relations) {
            std::string normalized, err, type;
            if (gu::validateRelation(rel.expression, &normalized, &err, &type)) {
                rel.expression = normalized;
                rel.type = type;
                rel.valid = true;
                rel.error.clear();
            } else {
                rel.valid = false;
                rel.error = err;
            }
        }
        syncList();
    }
    g.doc.modified = true;
    updateViewControls();
    checkMenuState();
    g.canvas.invalidate();
    updateTitle();
    if (rebind || cmd == CMD_POLAR)
        scheduleRender();
}

void chooseBackground() {
    CHOOSECOLORW cc{};
    static COLORREF custom[16] = {};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = g.hwnd;
    cc.lpCustColors = custom;
    cc.rgbResult = g.doc.background;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc)) {
        g.doc.background = cc.rgbResult;
        g.doc.modified = true;
        g.canvas.invalidate();
        updateTitle();
    }
}

// wrong.
constexpr int kDocumentVersion = 1;

bool saveJson(const std::string &path) {
    std::ostringstream out;
    // Round-trip every double exactly: the default 6 significant digits
    // collapsed a zoomed view such as 0.1000001..0.1000002 to a zero-width
    // range.  The classic locale keeps the decimal separator stable.
    out.imbue(std::locale::classic());
    out << std::setprecision(17);
    out << "{\n"
        << "    \"format\": \"gqjson\",\n"
        << "    \"version\": " << kDocumentVersion << ",\n"
        << "    \"view\": {\n"
        << "        \"xmin\": " << g.doc.xmin << ",\n"
        << "        \"xmax\": " << g.doc.xmax << ",\n"
        << "        \"ymin\": " << g.doc.ymin << ",\n"
        << "        \"ymax\": " << g.doc.ymax << "\n"
        << "    },\n"
        << "    \"display\": {\n"
        << "        \"grid\": " << (g.doc.grid ? "true" : "false") << ",\n"
        << "        \"polar\": " << (g.doc.polar ? "true" : "false") << ",\n"
        << "        \"polarRMin\": " << g.doc.polarRMin << ",\n"
        << "        \"polarRMax\": " << g.doc.polarRMax << ",\n"
        << "        \"polarThetaMin\": " << g.doc.polarThetaMin << ",\n"
        << "        \"polarThetaMax\": " << g.doc.polarThetaMax << ",\n"
        << "        \"polarPanX\": " << g.doc.polarPanX << ",\n"
        << "        \"polarPanY\": " << g.doc.polarPanY << ",\n"
        << "        \"axes\": " << (g.doc.axes ? "true" : "false") << ",\n"
        << "        \"ticks\": " << (g.doc.ticks ? "true" : "false") << ",\n"
        << "        \"uncertain\": " << (g.doc.uncertain ? "true" : "false") << ",\n"
        << "        \"blendColors\": " << (g.doc.blendColors ? "true" : "false") << ",\n"
        << "        \"bindingNormal\": " << (g.doc.bindingNormal ? "true" : "false") << ",\n"
        << "        \"gpuPreview\": " << (g.doc.gpuPreview ? "true" : "false") << ",\n"
        << "        \"background\": \"" << colorHex(g.doc.background) << "\"\n"
        << "    },\n"
        << "    \"relations\": [\n";
    for (std::size_t i = 0; i < g.doc.relations.size(); ++i) {
        const RelationItem &rel = g.doc.relations[i];
        out << "        {\n"
            << "            \"expression\": " << mj::quote(rel.expression) << ",\n"
            << "            \"color\": \"" << colorHex(rel.color) << "\",\n"
            << "            \"visible\": " << (rel.visible ? "true" : "false") << ",\n"
            << "            \"lineWidth\": " << rel.lineWidth << ",\n"
            << "            \"dashed\": " << (rel.dashed ? "true" : "false") << ",\n"
            << "            \"opacity\": " << rel.opacity << "\n"
            << "        }" << (i + 1 == g.doc.relations.size() ? "\n" : ",\n");
    }
    out << "    ]\n}\n";
    if (!writeFileUtf8(path, out.str()))
        return false;
    g.doc.path = path;
    g.doc.modified = false;
    updateTitle();
    return true;
}

bool loadJson(const std::string &path, std::string &error) {
    std::string text;
    if (!readFileUtf8(path, text, error))
        return false;
    mj::Value root;
    if (!mj::parse(text, root, &error))
        return false;
    // Gate on the schema before reading a single field.  A file written by a
    // newer build (or by another tool) must not be reinterpreted silently.
    // Early builds wrote `format: "grafeq-reborn"`; accept that spelling so
    // existing documents keep opening, and let the next save rewrite it.
    if (const mj::Value *fmt = root.find("format");
        fmt && fmt->isString() && fmt->string != "gqjson" &&
        fmt->string != "grafeq-reborn") {
        error = "Not a GrafEq Reborn document (format \"" + fmt->string + "\")";
        return false;
    }
    int version = 1;
    if (const mj::Value *v = root.find("version")) {
        if (!v->isNumber() || !std::isfinite(v->number) ||
            std::floor(v->number) != v->number) {
            error = "Invalid document version";
            return false;
        }
        if (v->number < 1 || v->number > kDocumentVersion) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.17g", v->number);
            error = std::string("Unsupported document version ") + buf +
                    " (this build reads version 1)";
            return false;
        }
        version = static_cast<int>(v->number);
    }
    // Every field read below belongs to version 1.  A future field needs an
    // explicit `version >= 2` gate here, not a bare name lookup.
    (void)version;
    GraphDoc doc;
    if (const mj::Value *view = root.find("view"); view && view->isObject()) {
        auto readBound = [&](const char *name, double &target) {
            const mj::Value *v = view->find(name);
            if (!v)
                return true;
            if (!v->isNumber() || !std::isfinite(v->number))
                return false;
            target = v->number;
            return true;
        };
        if (!readBound("xmin", doc.xmin) || !readBound("xmax", doc.xmax) ||
            !readBound("ymin", doc.ymin) || !readBound("ymax", doc.ymax)) {
            error = "Invalid view bounds";
            return false;
        }
    }
    if (const mj::Value *disp = root.find("display"); disp && disp->isObject()) {
        if (const mj::Value *v = disp->find("grid"); v && v->isBool()) doc.grid = v->boolean;
        if (const mj::Value *v = disp->find("polar"); v && v->isBool()) doc.polar = v->boolean;
        if (const mj::Value *v = disp->find("polarRMin");
            v && v->isNumber() && std::isfinite(v->number) && v->number >= 0.0)
            doc.polarRMin = v->number;
        if (const mj::Value *v = disp->find("polarRMax");
            v && v->isNumber() && std::isfinite(v->number) && v->number >= 0.0)
            doc.polarRMax = v->number;
        if (const mj::Value *v = disp->find("polarThetaMin");
            v && v->isNumber() && std::isfinite(v->number))
            doc.polarThetaMin = v->number;
        if (const mj::Value *v = disp->find("polarThetaMax");
            v && v->isNumber() && std::isfinite(v->number))
            doc.polarThetaMax = v->number;
        if (const mj::Value *v = disp->find("polarPanX");
            v && v->isNumber() && std::isfinite(v->number))
            doc.polarPanX = std::clamp(v->number, -100.0, 100.0);
        if (const mj::Value *v = disp->find("polarPanY");
            v && v->isNumber() && std::isfinite(v->number))
            doc.polarPanY = std::clamp(v->number, -100.0, 100.0);
        if (const mj::Value *v = disp->find("axes"); v && v->isBool()) doc.axes = v->boolean;
        if (const mj::Value *v = disp->find("ticks"); v && v->isBool()) doc.ticks = v->boolean;
        if (const mj::Value *v = disp->find("uncertain"); v && v->isBool()) doc.uncertain = v->boolean;
        if (const mj::Value *v = disp->find("blendColors"); v && v->isBool()) doc.blendColors = v->boolean;
        if (const mj::Value *v = disp->find("bindingNormal"); v && v->isBool()) doc.bindingNormal = v->boolean;
        if (const mj::Value *v = disp->find("gpuPreview"); v && v->isBool()) doc.gpuPreview = v->boolean;
        if (const mj::Value *v = disp->find("background"); v && v->isString())
            doc.background = parseColor(v->string, doc.background);
    }
    if (!viewSpanUsable(doc.xmin, doc.xmax) ||
        !viewSpanUsable(doc.ymin, doc.ymax)) {
        error = "Invalid view bounds";
        return false;
    }
    const mj::Value *rels = root.find("relations");
    if (!rels || !rels->isArray() || rels->array.empty()) {
        error = "No relations found in file";
        return false;
    }
    // Only change the process-wide binding mode once the file is known to be
    // structurally valid; a failed load must not change how the current
    // document is parsed.
    const int oldBindingMode = gq_get_binding_mode();
    gq_set_binding_mode(doc.bindingNormal ? 1 : 0);
    {
        for (const mj::Value &rv : rels->array) {
            if (!rv.isObject())
                continue;
            RelationItem rel;
            if (const mj::Value *v = rv.find("expression"); v && v->isString())
                rel.expression = v->string;
            if (const mj::Value *v = rv.find("color"); v && v->isString())
                rel.color = parseColor(v->string, rel.color);
            if (const mj::Value *v = rv.find("visible"); v && v->isBool())
                rel.visible = v->boolean;
            // Per-relation styling (P3-2).  Older documents have none of
            // these keys and keep the defaults.
            if (const mj::Value *v = rv.find("lineWidth"); v && v->isNumber())
                rel.lineWidth = std::clamp(int(std::lround(v->number)), 1, 8);
            if (const mj::Value *v = rv.find("dashed"); v && v->isBool())
                rel.dashed = v->boolean;
            if (const mj::Value *v = rv.find("opacity"); v && v->isNumber())
                rel.opacity = std::clamp(int(std::lround(v->number)), 0, 100);
            rel.color = rel.color;
            std::string normalized, err, type;
            if (gu::validateRelation(rel.expression, &normalized, &err, &type)) {
                rel.expression = normalized;
                rel.type = type;
            } else {
                rel.valid = false;
                rel.error = err;
            }
            doc.relations.push_back(std::move(rel));
        }
    }
    if (doc.relations.empty()) {
        gq_set_binding_mode(oldBindingMode);
        error = "No relations found in file";
        return false;
    }
    doc.path = path;
    doc.modified = false;
    g.doc = std::move(doc);
    g.selected = 0;
    updateAllControls();
    g.canvas.layers.clear();
    g.leafCache.clear();
    g.canvas.invalidate();
    scheduleRender();
    return true;
}

bool openGqs(const std::string &path, std::string &error) {
    GqsView view;
    const std::vector<GqsRelation> imported = importGqsFile(path, &error, &view);
    if (imported.empty())
        return false;
    GraphDoc doc;
    doc.grid = false;
    doc.axes = false;
    doc.ticks = false;
    if (view.present) {
        doc.xmin = view.xmin; doc.xmax = view.xmax;
        doc.ymin = view.ymin; doc.ymax = view.ymax;
    }
    doc.blendColors = view.blendColors;
    doc.bindingNormal = false;
    if (view.hasBackground)
        doc.background = RGB(view.backgroundRed, view.backgroundGreen,
                             view.backgroundBlue);
    // The extension record carries the GUI-only state a classic GrafEq file
    // cannot represent: the polar scope, the display toggles and the exact
    // view bounds (which may lie outside the 12-byte range encoding).  A file
    // written by another program has no such record and keeps the defaults.
    if (!view.extraJson.empty()) {
        mj::Value extra;
        std::string extraError;
        if (mj::parse(view.extraJson, extra, &extraError) && extra.isObject()) {
            auto readBool = [&](const char *name, bool &target) {
                if (const mj::Value *v = extra.find(name); v && v->isBool())
                    target = v->boolean;
            };
            auto readNumber = [&](const char *name, double &target, bool clampPan) {
                if (const mj::Value *v = extra.find(name);
                    v && v->isNumber() && std::isfinite(v->number))
                    target = clampPan ? std::clamp(v->number, -100.0, 100.0)
                                      : v->number;
            };
            readNumber("xmin", doc.xmin, false);
            readNumber("xmax", doc.xmax, false);
            readNumber("ymin", doc.ymin, false);
            readNumber("ymax", doc.ymax, false);
            readBool("grid", doc.grid);
            readBool("polar", doc.polar);
            readBool("axes", doc.axes);
            readBool("ticks", doc.ticks);
            readBool("uncertain", doc.uncertain);
            readBool("gpuPreview", doc.gpuPreview);
            readBool("bindingNormal", doc.bindingNormal);
            readNumber("polarRMin", doc.polarRMin, false);
            readNumber("polarRMax", doc.polarRMax, false);
            readNumber("polarThetaMin", doc.polarThetaMin, false);
            readNumber("polarThetaMax", doc.polarThetaMax, false);
            readNumber("polarPanX", doc.polarPanX, true);
            readNumber("polarPanY", doc.polarPanY, true);
            if (doc.polarRMin < 0.0)
                doc.polarRMin = 0.0;
            if (doc.polarRMax < 0.0)
                doc.polarRMax = 0.0;
        }
    }
    if (!viewSpanUsable(doc.xmin, doc.xmax) ||
        !viewSpanUsable(doc.ymin, doc.ymax)) {
        error = "Invalid view bounds in the .gqs file";
        return false;
    }
    gq_set_binding_mode(doc.bindingNormal ? 1 : 0);
    for (std::size_t i = 0; i < imported.size(); ++i) {
        RelationItem rel;
        rel.name = imported[i].name;
        rel.expression = imported[i].expression;
        rel.color = imported[i].hasColor
            ? RGB(imported[i].red, imported[i].green, imported[i].blue)
            : kPalette[i % (sizeof(kPalette) / sizeof(kPalette[0]))];
        rel.visible = imported[i].active;
        std::string normalized, err, type;
        if (gu::validateRelation(rel.expression, &normalized, &err, &type)) {
            rel.expression = normalized;
            rel.type = type;
        } else {
            rel.valid = false;
            rel.error = err;
        }
        doc.relations.push_back(std::move(rel));
    }
    // An imported .gqs is never edited in place: saving asks for a .gqjson
    // name so the original file cannot be overwritten with another format.
    doc.path.clear();
    doc.modified = true;
    g.doc = std::move(doc);
    g.selected = 0;
    updateAllControls();
    g.canvas.layers.clear();
    g.leafCache.clear();
    g.canvas.invalidate();
    scheduleRender();
    return true;
}

std::string gqsExtraJson(const GraphDoc &doc) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17);
    out << "{\"xmin\":" << doc.xmin << ",\"xmax\":" << doc.xmax
        << ",\"ymin\":" << doc.ymin << ",\"ymax\":" << doc.ymax
        << ",\"grid\":" << (doc.grid ? "true" : "false")
        << ",\"polar\":" << (doc.polar ? "true" : "false")
        << ",\"polarRMin\":" << doc.polarRMin
        << ",\"polarRMax\":" << doc.polarRMax
        << ",\"polarThetaMin\":" << doc.polarThetaMin
        << ",\"polarThetaMax\":" << doc.polarThetaMax
        << ",\"polarPanX\":" << doc.polarPanX
        << ",\"polarPanY\":" << doc.polarPanY
        << ",\"axes\":" << (doc.axes ? "true" : "false")
        << ",\"ticks\":" << (doc.ticks ? "true" : "false")
        << ",\"uncertain\":" << (doc.uncertain ? "true" : "false")
        << ",\"gpuPreview\":" << (doc.gpuPreview ? "true" : "false")
        << ",\"bindingNormal\":" << (doc.bindingNormal ? "true" : "false")
        << "}";
    return out.str();
}

std::wstring gqsExtensionNotice(const GraphDoc &doc, bool ask) {
    std::vector<std::wstring> ignored;
    if (doc.polar)
        ignored.push_back(L"polar scope");
    if (!doc.grid)
        ignored.push_back(L"grid off");
    if (!doc.axes)
        ignored.push_back(L"axes off");
    if (!doc.ticks)
        ignored.push_back(L"ticks off");
    if (!doc.uncertain)
        ignored.push_back(L"uncertain-pixel shading off");
    if (!doc.gpuPreview)
        ignored.push_back(L"GPU preview off");
    if (doc.bindingNormal)
        ignored.push_back(L"standard binding (classic GrafEq reads compatibility binding)");
    for (const RelationItem &rel : doc.relations) {
        if (rel.lineWidth != 1 || rel.dashed || rel.opacity != 100) {
            ignored.push_back(L"per-relation style (width/dash/opacity)");
            break;
        }
    }
    if (ignored.empty())
        return {};
    std::wstring msg = L"Classic GrafEq ignores these settings (this program keeps them in an extension record):\n";
    for (std::size_t i = 0; i < ignored.size(); ++i) {
        if (i)
            msg += L", ";
        msg += ignored[i];
    }
    if (ask)
        msg += L"\n\nExport anyway?";
    return msg;
}

bool writeCurrentGqs(const std::string &path, std::string &error) {
    std::vector<GqsRelation> relations;
    relations.reserve(g.doc.relations.size());
    for (const RelationItem &rel : g.doc.relations) {
        GqsRelation out;
        out.name = rel.name;
        out.expression = rel.expression;
        out.active = rel.visible;
        out.hasColor = true;
        out.red = GetRValue(rel.color);
        out.green = GetGValue(rel.color);
        out.blue = GetBValue(rel.color);
        relations.push_back(std::move(out));
    }
    GqsView view;
    view.present = true;
    view.blendColors = g.doc.blendColors;
    view.xmin = g.doc.xmin;
    view.xmax = g.doc.xmax;
    view.ymin = g.doc.ymin;
    view.ymax = g.doc.ymax;
    view.hasBackground = true;
    view.backgroundRed = GetRValue(g.doc.background);
    view.backgroundGreen = GetGValue(g.doc.background);
    view.backgroundBlue = GetBValue(g.doc.background);
    view.extraJson = gqsExtraJson(g.doc);
    return exportGqsFile(path, relations, view, &error);
}

std::string lowerExtension(const std::string &path) {
    const std::size_t dot = path.find_last_of('.');
    const std::size_t slash = path.find_last_of("/\\");
    if (dot == std::string::npos ||
        (slash != std::string::npos && dot < slash))
        return {};
    std::string ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return char(std::tolower(c)); });
    return ext;
}

std::wstring fileDialog(bool save, const wchar_t *filter, const wchar_t *defExt,
                        const std::wstring &initial) {
    // Long paths: the classic dialog limit of MAX_PATH is too small for
    // deeply nested projects, so give the common dialog the extended buffer
    // it supports.
    std::vector<wchar_t> buffer(32768, L'\0');
    if (!initial.empty())
        wcsncpy(buffer.data(), initial.c_str(), buffer.size() - 1);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buffer.data();
    ofn.nMaxFile = static_cast<DWORD>(buffer.size());
    ofn.lpstrDefExt = defExt;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
    if (save)
        ofn.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY;
    if (save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn))
        return std::wstring(buffer.data());
    return {};
}

// Ask before replacing a document that has unsaved edits.  Returns false when
// the user cancels, or when a Save they asked for did not complete.
bool confirmDiscardChanges() {
    if (!g.doc.modified)
        return true;
    const int r = MessageBoxW(g.hwnd,
                              L"Save changes before continuing?", kTitle,
                              MB_ICONQUESTION | MB_YESNOCANCEL);
    if (r == IDCANCEL)
        return false;
    if (r == IDYES) {
        doSave(false);
        if (g.doc.modified)
            return false;
    }
    return true;
}

void doOpen() {
    const std::wstring path = fileDialog(false,
        L"GrafeqReborn (*.gqjson)\0*.gqjson\0GrafEq graph (*.gqs;*.gqf)\0*.gqs;*.gqf\0All Files (*.*)\0*.*\0",
        L"gqjson", {});
    if (path.empty())
        return;
    if (!confirmDiscardChanges())
        return;
    std::string error;
    const std::string p = toUtf8(path);
    const std::string ext = lowerExtension(p);
    const bool ok = (ext == ".gqs" || ext == ".gqf") ? openGqs(p, error)
                                                     : loadJson(p, error);
    if (!ok)
        MessageBoxW(g.hwnd, (L"Could not open file:\n" + toWide(error)).c_str(),
                    kTitle, MB_ICONERROR | MB_OK);
}

void doImportGqs() {
    const std::wstring path = fileDialog(false,
        L"GrafEq graph (*.gqs;*.gqf)\0*.gqs;*.gqf\0All Files (*.*)\0*.*\0",
        L"gqs", {});
    if (path.empty())
        return;
    if (!confirmDiscardChanges())
        return;
    std::string error;
    if (!openGqs(toUtf8(path), error))
        MessageBoxW(g.hwnd, (L"Could not import file:\n" + toWide(error)).c_str(),
                    kTitle, MB_ICONERROR | MB_OK);
}

void doSaveGqs() {
    std::wstring initial = L"graph.gqs";
    if (!g.doc.path.empty()) {
        std::filesystem::path src(pathFromUtf8(g.doc.path));
        initial = src.replace_extension(L".gqs").filename().wstring();
    }
    const std::wstring chosen = fileDialog(true,
        L"GrafEq graph (*.gqs)\0*.gqs\0All Files (*.*)\0*.*\0", L"gqs", initial);
    if (chosen.empty())
        return;
    const std::wstring notice = gqsExtensionNotice(g.doc);
    if (!notice.empty() &&
        MessageBoxW(g.hwnd, notice.c_str(), kTitle,
                    MB_ICONINFORMATION | MB_OKCANCEL) != IDOK)
        return;
    std::string error;
    if (!writeCurrentGqs(toUtf8(chosen), error))
        MessageBoxW(g.hwnd, (L"Could not export .gqs:\n" + toWide(error)).c_str(),
                    kTitle, MB_ICONERROR | MB_OK);
}

void doSave(bool saveAs) {
    std::string path = g.doc.path;
    if (saveAs || path.empty()) {
        std::wstring initial = path.empty() ? L"graph.gqjson" : toWide(path);
        const std::wstring chosen = fileDialog(true,
            L"GrafeqReborn (*.gqjson)\0*.gqjson\0All Files (*.*)\0*.*\0",
            L"gqjson", initial);
        if (chosen.empty())
            return;
        path = toUtf8(chosen);
    }
    if (!saveJson(path))
        MessageBoxW(g.hwnd, L"Could not save graph.", kTitle, MB_ICONERROR | MB_OK);
}

// Start a fresh document: no path, standard binding, default view/display.
// Callers that build a specific document (New, an example) add their content
// after this, so nothing from the previously open file can leak through.
void resetDocument() {
    g.doc = GraphDoc{};
    gq_set_binding_mode(1);
    g.selected = 0;
    g.canvas.layers.clear();
    g.leafCache.clear();
}
