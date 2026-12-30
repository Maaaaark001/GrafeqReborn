#pragma once

// Shared state and interfaces of the native Win32 front end.  main.cpp used to
// hold the whole application in one translation unit; the pieces now live in
// app_state.cpp (document-free helpers), render_jobs.cpp (the render queue),
// documents.cpp (open/save and view commands), dialogs.cpp (modal dialogs and
// export/copy/print) and main_window.cpp (controls, menus, window procedure).
#include "app_model.h"
#include "graph_canvas.h"
#include "gqs_import.h"
#include "ui_theme.h"

#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

enum : int {
    CMD_NEW = 1001, CMD_OPEN, CMD_SAVE, CMD_SAVEAS, CMD_EXPORT, CMD_COPYIMAGE,
    CMD_IMPORTGQS, CMD_SAVEGQS, CMD_EXIT,
    CMD_ZOOMIN, CMD_ZOOMOUT, CMD_RESETVIEW, CMD_GRID, CMD_AXES, CMD_TICKS, CMD_UNCERTAIN,
    CMD_BG, CMD_PRINT, CMD_POLAR, CMD_POLARSCOPE, CMD_GPU, CMD_BINDING, CMD_ABOUT, CMD_PAGESETUP,
    CMD_STYLE,
};

enum : int {
    IDC_REL_LIST = 2001, IDC_REL_EDIT, IDC_BTN_ADD, IDC_BTN_REMOVE, IDC_BTN_APPLY,
    IDC_CHK_VISIBLE, IDC_EXAMPLES, IDC_XMIN, IDC_XMAX, IDC_YMIN, IDC_YMAX,
    IDC_BTN_VIEW_APPLY, IDC_BTN_VIEW_RESET, IDC_CHK_GRID, IDC_CHK_AXES,
    IDC_CHK_TICKS, IDC_CHK_UNCERTAIN, IDC_QUALITY, IDC_STATUS,
};

enum : int {
    IDC_PS_RMIN = 3001, IDC_PS_RMAX, IDC_PS_TMIN, IDC_PS_TMAX,
};
enum : int { IDC_PG_MARGIN = 3101 };
enum : int { IDC_RS_WIDTH = 3301, IDC_RS_OPACITY, IDC_RS_DASHED };

constexpr wchar_t kPolarScopeClass[] = L"GrafEqRebornPolarScope";
constexpr wchar_t kPageSetupClass[] = L"GrafEqRebornPageSetup";
constexpr wchar_t kRelationStyleClass[] = L"GrafEqRebornRelationStyle";

constexpr UINT_PTR kRenderTimer = 1;
constexpr wchar_t kMainClass[] = L"GrafEqRebornMain";
// Resource id of the application icon; mirrors IDI_APPICON in native/app.rc.
constexpr int kAppIconId = 101;
constexpr wchar_t kTitle[] = L"GrafeqReborn";

const COLORREF kPalette[] = {
    RGB(229, 72, 77), RGB(37, 99, 235), RGB(5, 150, 105), RGB(245, 158, 11),
    RGB(124, 58, 237), RGB(8, 145, 178), RGB(219, 39, 119), RGB(100, 116, 139),
};

// Refuse absurdly large files before allocating anything.
constexpr unsigned long long kMaxFileBytes = 64ull * 1024ull * 1024ull;

struct AppState {
    HINSTANCE instance = nullptr;
    HWND hwnd = nullptr;
    HWND list = nullptr;
    HWND edit = nullptr;
    HWND status = nullptr;
    HWND quality = nullptr;
    HWND examples = nullptr;
    HWND xmin = nullptr, xmax = nullptr, ymin = nullptr, ymax = nullptr;
    HWND chkVisible = nullptr, chkGrid = nullptr, chkAxes = nullptr;
    HWND chkTicks = nullptr, chkUncertain = nullptr;
    HWND capRelations = nullptr, capExpression = nullptr, capExamples = nullptr;
    HWND capView = nullptr, capDisplay = nullptr, capQuality = nullptr;
    HWND lblXMin = nullptr, lblXMax = nullptr, lblYMin = nullptr, lblYMax = nullptr;
    int sidebarW = 0;
    int statusH = 0;
    bool compact = false;
    std::wstring statusText = L"Ready";
    std::wstring cursorText;   // live pointer readout, right side of the strip
    HBRUSH bgBrush = nullptr;    // sidebar surface, used by WM_CTLCOLOR*
    HBRUSH fieldBrush = nullptr; // edit / list surface
    HFONT font = nullptr;
    HACCEL accel = nullptr;
    GraphCanvas canvas;
    GraphDoc doc;
    int selected = 0;
    double qualityTarget = 99.9;
    double printMarginInches = 0.25;
    int exportTimeoutMs = 300000;
    // Interactive renders get a real budget; -1 meant "never stop" and a
    // hard relation could pin a core forever with the status stuck on
    // "Rendering...".  The progressive pass reports the timeout as a stop
    // reason instead of pretending it finished.
    int renderTimeoutMs = 4000;
    int generation = 0;
    std::atomic<int> liveGeneration{0};
    std::vector<int> layerUncertain;
    std::vector<int> layerTotal;
    std::vector<unsigned char> layerFinal;
    // GqStopReason of the last rigorous pass per layer, so the status bar can
    // say whether the leftovers are undecidable or merely unaffordable.
    std::vector<int> layerStop;
    std::vector<unsigned char> previewShowing;
    // A rigorous frame has been displayed for this layer: a late GPU preview
    // must not replace it.
    std::vector<unsigned char> rigorousShown;
    // Document relation index shown in each canvas layer, so the cursor
    // readout can name the relation whose pixel verdict it reports.
    std::vector<int> layerRelations;
    // Previous-frame reuse (P1-6): leaves of the last frame per expression.
    // Only touched from the UI thread; the vectors are immutable once
    // published, so a render worker can read them without a lock.
    struct LeafCache {
        double xmin = 0.0, xmax = 0.0, ymin = 0.0, ymax = 0.0;
        std::shared_ptr<const std::vector<GqPrevLeaf>> leaves;
    };
    std::map<std::string, LeafCache> leafCache;
    int pendingLayers = 0;
    bool exportInProgress = false;
    // The export and print jobs are joinable workers with cancellation flags.
    // Closing the window stops them instead of letting a detached thread write
    // half a PNG or talk to a printer after the process is already shutting down.
    std::thread exportThread;
    std::shared_ptr<std::atomic<bool>> exportCancel;
    std::thread printThread;
    std::shared_ptr<std::atomic<bool>> printCancel;
    // Copy image is a joinable worker too: the render runs off the UI thread,
    // the DIB is placed on the clipboard back on it.
    std::thread copyThread;
    std::shared_ptr<std::atomic<bool>> copyCancel;
    bool copyInProgress = false;
    HDC printDc = nullptr;
};
extern AppState g;

struct ExportDone {
    std::wstring path;
    std::string error;
    int errorCode = 0;
    RenderSummary summary;
    int requestedAA = 0;
};

struct PrintDone {
    std::vector<unsigned char> bgra;
    int imgW = 0;
    int imgH = 0;
    HDC dc = nullptr;
    int pageW = 0;
    int pageH = 0;
    int marginX = 0;
    int marginY = 0;
    std::string error;
    int errorCode = 0;
    RenderSummary summary;
    bool rendered = false;
};

struct CopyDone {
    std::vector<unsigned char> bgra;
    int width = 0;
    int height = 0;
    std::string error;
    int errorCode = 0;
};

struct ProgressJob {
    HWND hwnd = nullptr;
    int generation = 0;
    int layerIndex = 0;
    int width = 0, height = 0;
    double target = 99.9;
    int timeoutMs = 4000;
    RelationItem rel;
    GraphDoc doc;
    // Previous-frame reuse (P1-6): boxes of an earlier frame whose view
    // contains this one, plus this frame's leaves to publish afterwards.
    std::shared_ptr<const std::vector<GqPrevLeaf>> seed;
    double seedXMin = 0.0, seedXMax = 0.0, seedYMin = 0.0, seedYMax = 0.0;
    double viewXMin = 0.0, viewXMax = 0.0, viewYMin = 0.0, viewYMax = 0.0;
    std::vector<GqPrevLeaf> leaves;
};

struct GpuPreviewBatch {
    HWND hwnd = nullptr;
    int generation = 0;
    int width = 0, height = 0;
    double xmin = 0.0, xmax = 0.0, ymin = 0.0, ymax = 0.0;
    struct Item {
        int layerIndex = 0;
        std::string expression;
        COLORREF color = RGB(0, 0, 0);
        int lineWidth = 1;
        bool dashed = false;
        int opacity = 100;
    };
    std::vector<Item> items;
};

struct ExportChoice {
    RenderSettings settings;
    bool accepted = false;
};

// ---- helpers ----
std::wstring toWide(const std::string &s);
std::string toUtf8(const std::wstring &s);
std::string windowText(HWND hwnd);
void setWindowText(HWND hwnd, const std::string &text);
std::string trim(std::string s);
std::filesystem::path pathFromUtf8(const std::string &s);
bool readFileUtf8(const std::string &path, std::string &out, std::string &error);
bool writeFileUtf8(const std::string &path, const std::string &data);
COLORREF parseColor(const std::string &s, COLORREF fallback);
std::string colorHex(COLORREF c);

// ---- window chrome and controls ----
void setStatus(const std::wstring &text);
void updateTitle();
void syncList();
void updateViewControls();
void checkMenuState();
void updateAllControls();
void fillSolid(HDC dc, RECT r, COLORREF color);
RECT childRectInParent(HWND child);
void frameField(HDC dc, HWND child);
void paintChrome(HDC dc, int w, int h);
void layoutControls(int w, int h);
void createControls(HWND hwnd);
void createMenu(HWND hwnd);
void updateRenderStatus();
LRESULT CALLBACK editShortcutProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR id, DWORD_PTR);
LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

// ---- render pipeline ----
void queueFrame(HWND hwnd, RenderOutput *out);
void gpuPreviewThread(GpuPreviewBatch *batch);
int progressiveCallback(const unsigned char *rgba, const unsigned char *state,
                        int width, int height, const GqStats *stats, void *user);
void postRenderFinal(ProgressJob *job, const GqStats &stats, const std::string &error);
void startRender();
void runCpuTask(ProgressJob &job);
void renderWorkerLoop();
void previewWorkerLoop();
void drainFrames();
void stopRenderWorker();
void scheduleRender();
void handleRenderOutput(RenderOutput *out);

// ---- document commands ----
bool saveJson(const std::string &path);
bool loadJson(const std::string &path, std::string &error);
bool openGqs(const std::string &path, std::string &error);
std::string gqsExtraJson(const GraphDoc &doc);
std::wstring gqsExtensionNotice(const GraphDoc &doc, bool ask = true);
bool writeCurrentGqs(const std::string &path, std::string &error);
std::string lowerExtension(const std::string &path);
std::wstring fileDialog(bool save, const wchar_t *filter, const wchar_t *defExt,
                        const std::wstring &initial);
bool confirmDiscardChanges();
void doOpen();
void doImportGqs();
void doSaveGqs();
void doSave(bool saveAs);
void resetDocument();
void applyRelationEdit();
void addRelation();
void removeRelation();
void applyVisible();
bool getDouble(HWND edit, double &out);
bool viewSpanUsable(double lo, double hi);
void applyViewControls();
void resetView();
void zoomView(double factor);
void toggleDisplay(int cmd);
void chooseBackground();

// ---- dialogs ----
LRESULT CALLBACK polarScopeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
void choosePolarScope();
LRESULT CALLBACK pageSetupProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
void choosePageSetup();
LRESULT CALLBACK relationStyleProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
void chooseRelationStyle();
HBRUSH dialogBrush();
HWND addLabel(HWND dlg, const wchar_t *text, int x, int y, int w, int h);
HWND addEdit(HWND dlg, int id, const wchar_t *text, int x, int y, int w);
HWND addDialogButton(HWND dlg, int id, const wchar_t *text, int x, int y, int w,
                     int h, bool primary);
std::wstring formatDouble(double value);
LRESULT CALLBACK exportDlgProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
bool showExportDialog(ExportChoice &choice);
void doExport();
bool putClipboardDib(const std::vector<unsigned char> &bgra, int w, int h,
                     std::wstring &error);
void doCopyImage();
void doPrint();
void doNew();
void doAbout();
