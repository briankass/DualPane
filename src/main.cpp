// DualPane: a small, portable dual-pane file manager for Windows.
//
// Each pane is a Windows shell folder view (IExplorerBrowser), the same view
// File Explorer and the Open/Save dialogs use. So thumbnails, right-click
// menus, drag and drop, rename, undo and copy progress all work as usual, but
// the app runs in its own process: if it crashes, File Explorer is unaffected.

#include <windows.h>
#include <windowsx.h>

#include <commctrl.h>
#include <dwmapi.h>
#include <oleacc.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <propsys.h>
#include <propvarutil.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <uxtheme.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <atomic>
#include <functional>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <memory>
#include <thread>
#include <tuple>
#include <set>
#include <string>
#include <vector>

#include "duplicates.h"
#include "file_check.h"
#include "file_locks.h"
#include "folder_sizes.h"
#include "photo_dates.h"
#include "similar_photos.h"
#include "video_player.h"
#include "video_join.h"
#include "video_trim.h"
#include "update_check.h"

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

// Newer SDK values, in case the headers are older.
constexpr int kEboNoBorder = 0x40;              // EBO_NOBORDER
constexpr DWORD kFofxAddUndoRecord = 0x20000000;  // FOFX_ADDUNDORECORD

constexpr WCHAR kAppName[] = L"DualPane";
constexpr WCHAR kMainClass[] = L"DualPaneMainWindow";
constexpr WCHAR kPaneClass[] = L"DualPanePane";
constexpr WCHAR kCrumbClass[] = L"DualPanePathBar";
constexpr WCHAR kFavoritesClass[] = L"DualPaneFavorites";
constexpr WCHAR kSyncClass[] = L"DualPaneSyncDialog";
constexpr WCHAR kPreviewHostClass[] = L"DualPanePreviewHost";
constexpr WCHAR kMessageClass[] = L"DualPaneMessage";

enum : int {
    ID_SWAP = 1001,
    ID_MIRROR,
    ID_COPY,
    ID_MOVE,
    ID_SORT,
    ID_VIEW,
    ID_SYNC,
    ID_PREVIEW,
    ID_MORE,
    ID_UPDATE,
    ID_INBOX,
    ID_RECENT,
    ID_PAIR,
    ID_FAVORITES_MENU,
    ID_BASKET,
    ID_BACK = 2001,
    ID_FORWARD,
    ID_UP,
    ID_PATH,
    ID_REFRESH,
    ID_SEARCH,
    ID_FAVORITE,
};

constexpr UINT_PTR kFilterTimer = 1;   // On a pane: typing pause in the search box
constexpr UINT_PTR kStatusTimer = 2;   // On the main window: status bar refresh

// Segoe Fluent Icons / Segoe MDL2 Assets glyphs.
constexpr WCHAR kGlyphBack = 0xE72B;
constexpr WCHAR kGlyphForward = 0xE72A;
constexpr WCHAR kGlyphUp = 0xE74A;
constexpr WCHAR kGlyphRefresh = 0xE72C;
constexpr WCHAR kGlyphSwap = 0xE8AB;
constexpr WCHAR kGlyphMirror = 0xE89A;
constexpr WCHAR kGlyphCopy = 0xE8C8;
constexpr WCHAR kGlyphMove = 0xE8DE;
constexpr WCHAR kGlyphSort = 0xE8CB;
constexpr WCHAR kGlyphView = 0xE8A9;
constexpr WCHAR kGlyphChevronDown = 0xE70D;
constexpr WCHAR kGlyphStar = 0xE734;
constexpr WCHAR kGlyphSync = 0xE895;
constexpr WCHAR kGlyphPreview = 0xE8A1;
constexpr WCHAR kGlyphCheckbox = 0xE739;
constexpr WCHAR kGlyphCheckboxChecked = 0xE73A;
constexpr WCHAR kGlyphStarFilled = 0xE735;
constexpr WCHAR kGlyphHistory = 0xE81C;
constexpr WCHAR kGlyphPair = 0xE71B;
constexpr WCHAR kGlyphTerminal = 0xE756;

// Menu commands for the Sort and View menus.
enum : UINT {
    IDM_SORT_FIELD = 3000,  // + index into kSortFields
    IDM_SORT_ASCENDING = 3100,
    IDM_SORT_DESCENDING,
    IDM_GROUP_NONE = 3200,
    IDM_GROUP_FIELD,  // + index into kSortFields
    IDM_VIEW_MODE = 3300,  // + index into kViewModes
    IDM_NAVIGATION_PANE = 3400,
    IDM_SHOW_EXTENSIONS,
    IDM_SHOW_HIDDEN,
    IDM_SHOW_CHECKBOXES,
    IDM_KEEP_BOTH_ALWAYS,
    IDM_FAVORITES_BAR,
    IDM_CHECK_UPDATES,
    IDM_AUTO_UPDATES,
    IDM_GITHUB,
    IDM_ABOUT,
    IDM_CLASSIC_MENU,
    IDM_JUMP,
    IDM_SHOW_INBOX,
    IDM_RECENT,
    IDM_DROP_REPORT,
    IDM_DUPLICATES,
    IDM_SIMILAR,
    IDM_SIZES,
    IDM_SORT_PHOTOS,
};

////////////////////////////////////////////////////////////////////////////////
// Small helpers

template <class T>
class ComPtr {
   public:
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& other) noexcept : p_(other.p_) { other.p_ = nullptr; }
    ComPtr& operator=(ComPtr&& other) noexcept {
        std::swap(p_, other.p_);
        return *this;
    }
    ~ComPtr() { Reset(); }

    void Reset() {
        if (p_) {
            p_->Release();
            p_ = nullptr;
        }
    }
    T** Put() {
        Reset();
        return &p_;
    }
    T* Get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }

   private:
    T* p_ = nullptr;
};

// Owns a PIDL allocated by the shell.
class Pidl {
   public:
    Pidl() = default;
    explicit Pidl(PIDLIST_ABSOLUTE p) : p_(p) {}
    Pidl(const Pidl&) = delete;
    Pidl& operator=(const Pidl&) = delete;
    Pidl(Pidl&& other) noexcept : p_(other.p_) { other.p_ = nullptr; }
    Pidl& operator=(Pidl&& other) noexcept {
        std::swap(p_, other.p_);
        return *this;
    }
    ~Pidl() { CoTaskMemFree(p_); }

    PIDLIST_ABSOLUTE* Put() {
        CoTaskMemFree(p_);
        p_ = nullptr;
        return &p_;
    }
    PCIDLIST_ABSOLUTE Get() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }

   private:
    PIDLIST_ABSOLUTE p_ = nullptr;
};

bool IsWindowClass(HWND hWnd, PCWSTR className) {
    WCHAR buffer[64];
    return hWnd && GetClassNameW(hWnd, buffer, ARRAYSIZE(buffer)) &&
           _wcsicmp(buffer, className) == 0;
}

bool IsKeyDown(int key) {
    return (GetKeyState(key) & 0x8000) != 0;
}

DWORD ReadUserDword(PCWSTR subKey, PCWSTR value, DWORD fallback) {
    DWORD data = 0;
    DWORD size = sizeof(data);
    if (RegGetValueW(HKEY_CURRENT_USER, subKey, value, RRF_RT_REG_DWORD,
                     nullptr, &data, &size) == ERROR_SUCCESS) {
        return data;
    }
    return fallback;
}

std::wstring PidlName(PCIDLIST_ABSOLUTE pidl, SIGDN form) {
    std::wstring result;
    PWSTR name = nullptr;
    if (pidl && SUCCEEDED(SHGetNameFromIDList(pidl, form, &name))) {
        result = name;
        CoTaskMemFree(name);
    }
    return result;
}

////////////////////////////////////////////////////////////////////////////////
// App state

struct Pane;

struct Colors {
    COLORREF window;
    COLORREF bar;
    COLORREF text;
    COLORREF subtle;
    COLORREF hover;
    COLORREF pressed;
    COLORREF editBackground;
    COLORREF border;
    COLORREF accent;
    COLORREF onAccent;  // Text and icons on an accent-filled button
};

struct App {
    HINSTANCE instance = nullptr;
    HWND main = nullptr;
    HWND tooltip = nullptr;
    HWND swapButton = nullptr;
    HWND syncButton = nullptr;
    int toolbarSeparatorX = 0;
    Pane* panes[2] = {};
    int active = 0;
    double ratio = 0.5;
    bool showNavigationPane = false;
    bool keepBothOnConflict = false;
    bool favoritesOnBar = false;  // Also as buttons, not just in the menu
    HWND favoritesBar = nullptr;  // The header, except for its right end
    int previewPaused = 0;  // While files have to be let go of (PreviewPause)
    double previewRatio = 0.36;
    HWND moreButton = nullptr;
    HWND updateButton = nullptr;
    bool autoCheckUpdates = true;
    bool classicMenu = false;     // Right-click shows the classic menu
    bool menuLabels = false;      // Text under the buttons on that menu
    bool menuQuickShare = true;   // Quick Share button on the right-click menu
    bool menuNanaZip = true;      // NanaZip on the right-click menu
    HWND inboxButton = nullptr;   // Quick Share
    HWND basketButton = nullptr;
    HWND recentButton = nullptr;  // On the header, with the next two
    HWND favoritesButton = nullptr;
    HWND pairButton = nullptr;
    bool showInbox = true;
    std::wstring inboxFolder;     // Empty: Downloads (or Downloads\Quick Share)
    ULONGLONG inboxSeen = 0;      // Files created after this are new
    int inboxNew = -1;
    ULONGLONG inboxCheckedAt = 0;
    bool restartAfterExit = false;
    HFONT monoFont = nullptr;
    HFONT boldFont = nullptr;
    bool draggingDivider = false;
    RECT dividerRect = {};
    HWND lastFocus = nullptr;

    UINT dpi = 96;
    bool dark = false;
    Colors colors = {};
    HBRUSH windowBrush = nullptr;
    HBRUSH barBrush = nullptr;
    HBRUSH editBrush = nullptr;
    HFONT textFont = nullptr;
    HFONT iconFont = nullptr;
    HFONT smallIconFont = nullptr;
    HIMAGELIST smallImages = nullptr;
    int iconSize = 16;
    int textHeight = 16;

    std::wstring iniPath;
} g;

int S(int value) {
    return MulDiv(value, g.dpi, 96);
}

class BrowserEvents;

class NameFilter;

// One folder in a pane's clickable path bar.
struct Crumb {
    Pidl pidl;
    std::wstring name;
    RECT textRect = {};
    RECT chevronRect = {};
};

struct Pane {
    int index = 0;
    HWND hwnd = nullptr;
    HWND back = nullptr;
    HWND forward = nullptr;
    HWND up = nullptr;
    HWND path = nullptr;     // Text box, shown while typing a path
    HWND crumbs = nullptr;   // Clickable path bar
    HWND search = nullptr;
    HWND refresh = nullptr;
    HWND star = nullptr;
    HWND sort = nullptr;
    HWND view = nullptr;
    HWND preview = nullptr;
    int separatorX = 0;       // Before those three; 0 if there's no room
    RECT pathBox = {};
    RECT searchBox = {};
    RECT statusRect = {};
    ComPtr<IExplorerBrowser> browser;
    BrowserEvents* events = nullptr;
    DWORD eventsCookie = 0;

    // Path bar
    bool editingPath = false;
    std::vector<Crumb> crumbList;
    int firstVisibleCrumb = 0;
    int folderIcon = -1;
    int hotPart = -1;
    RECT iconRect = {};
    RECT rootChevronRect = {};
    RECT overflowRect = {};

    // Filter and search
    NameFilter* filter = nullptr;
    ComPtr<IFolderFilterSite> filterSite;
    bool filterActive = false;
    bool suppressSearchChange = false;
    bool expectSearchResults = false;
    bool inSearchResults = false;
    Pidl searchOrigin;
    struct ShownSearch {
        Pidl results;
        Pidl origin;
    };
    std::vector<ShownSearch> shownSearches;  // To know them after Back

    // Preview column
    bool showPreview = false;
    RECT previewRect = {};
    RECT previewSplitter = {};
    RECT previewArea = {};    // Where the picture or preview goes
    bool draggingSplitter = false;
    HWND previewHost = nullptr;   // Holds a Windows preview handler
    HWND previewText = nullptr;   // Text files
    ComPtr<IPreviewHandler> previewHandler;
    Pidl previewItem;
    int previewSelectedCount = -1;
    // After rotating a photo: the file to watch for the change, how it was
    // before, and until when.
    std::wstring previewWatch;
    WIN32_FILE_ATTRIBUTE_DATA previewBefore = {};
    ULONGLONG previewWatchUntil = 0;
    UINT previewGeneration = 0;
    bool previewLoading = false;
    HBITMAP previewBitmap = nullptr;
    std::wstring previewName;
    std::wstring previewMessage;
    std::vector<std::pair<std::wstring, std::wstring>> previewDetails;

    // Files to select once the folder has listed them (Quick Share button)
    std::vector<std::wstring> pendingSelect;
    std::wstring pendingSelectFolder;
    ULONGLONG pendingSelectUntil = 0;
    bool pendingMove = false;
    bool sortNewestFirst = false;  // Sort the Recent view once it opens

    // Status bar
    std::wstring statusText;
    std::wstring selectedSizeText;
    std::wstring freeSpaceText;
    int lastSelectedCount = -1;
    ULONGLONG lastSizeCheckAt = 0;
    ULONGLONG freeSpaceCheckedAt = 0;
};

// A folder on the favorites bar. pidl is empty while the folder can't be
// found, for example on a USB drive that isn't plugged in.
struct Favorite {
    Pidl pidl;
    std::wstring path;   // As saved: a parsing name, like C:\Users\Me\Music
    std::wstring name;
    int icon = -1;
    RECT rect = {};

    // A saved pair: the folder above opens on the left and this on the right.
    bool pair = false;
    Pidl rightPidl;
    std::wstring rightPath;
    std::wstring givenName;  // Empty: named after the folders

    bool Found() const { return pidl && (!pair || rightPidl); }
};
std::vector<Favorite> g_favorites;

Pane* ActivePane() {
    return g.panes[g.active];
}

Pane* OtherPane() {
    return g.panes[1 - g.active];
}

void OnPaneNavigated(Pane* pane, PCIDLIST_ABSOLUTE pidl);
void OnPaneNavigationPending(Pane* pane);
void BeginPathEdit(Pane* pane);
void EndPathEdit(Pane* pane);
void RebuildCrumbs(Pane* pane, PCIDLIST_ABSOLUTE pidl);
void UpdateSearchCue(Pane* pane, PCIDLIST_ABSOLUTE pidl);
void UpdateStatus(Pane* pane);
void UpdateFavoriteButton(Pane* pane);
void UpdatePairButton();
bool AskName(const std::wstring& heading,
             const std::wstring& body,
             std::wstring& name);
void RunCommand(int id);
void ShowSyncDialog();
void UpdatePreview(Pane* pane);
void ClearPreview(Pane* pane);
void WatchPreviewFile(Pane* pane, const std::wstring& path);
void LayoutPreviewContents(Pane* pane);
void LayoutPane(Pane* pane);
void PaintPreview(Pane* pane, HDC dc);
void OnPreviewReady(Pane* pane, LPARAM result);
void TogglePreview(Pane* pane);
bool AllInBasket(const std::vector<std::wstring>& paths);
void ToggleInBasket(const std::vector<std::wstring>& paths);
void HideBasketPanel(bool activateMain = true);
void ShowSortMenu(HWND button);
void ShowViewMenu(HWND button);
void ShowSavedFoldersMenu(HWND button, bool pairs);
void ShowMoreMenu();
void OfferUpdate();
void OnStartupUpdateCheck();
void HookPaneView(Pane* pane);
void FinishPaneDrop();
bool IsFolderPath(const std::wstring& path);
void CopySelectedPaths(Pane* pane);
void RememberFolder(PCIDLIST_ABSOLUTE pidl);
void SaveRecentFolders();
void SaveInboxSettings();
void HideSuggestions();
void UpdateSuggestions(Pane* pane);
void ShowRecentFiles(Pane* pane);
void ApplyRecentSort(Pane* pane);
void SetInboxButtonShown(bool show);
bool ShowBatchRename(Pane* pane);
void AppendTerminalMenu(HMENU menu, Pane* pane);
void ShowFindDuplicates();
void ShowFindSimilar();
void ShowOpenFolderSizes();
void SortOpenFolderPhotos();
void TidyAfterUndo();
bool HandleTerminalCommand(UINT command, const std::wstring& folder);
std::wstring TerminalFolder(Pane* pane);
constexpr UINT kStartupUpdateChecked = WM_APP + 12;
constexpr UINT kPaneDrop = WM_APP + 15;
constexpr UINT kPreviewReady = WM_APP + 2;
void LayoutMain();
void SaveSettings();

// Receives navigation events from a pane's folder view.
class BrowserEvents : public IExplorerBrowserEvents {
   public:
    explicit BrowserEvents(Pane* pane) : pane_(pane) {}

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_IExplorerBrowserEvents) {
            *ppv = static_cast<IExplorerBrowserEvents*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override {
        return InterlockedIncrement(&refs_);
    }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG refs = InterlockedDecrement(&refs_);
        if (refs == 0) {
            delete this;
        }
        return refs;
    }

    IFACEMETHODIMP OnNavigationPending(PCIDLIST_ABSOLUTE) override {
        if (pane_) {
            OnPaneNavigationPending(pane_);
        }
        return S_OK;
    }
    IFACEMETHODIMP OnViewCreated(IShellView*) override { return S_OK; }
    IFACEMETHODIMP OnNavigationComplete(PCIDLIST_ABSOLUTE pidl) override {
        if (pane_) {
            OnPaneNavigated(pane_, pidl);
        }
        return S_OK;
    }
    IFACEMETHODIMP OnNavigationFailed(PCIDLIST_ABSOLUTE) override {
        if (pane_) {
            pane_->expectSearchResults = false;
        }
        return S_OK;
    }

    void Detach() { pane_ = nullptr; }

   private:
    virtual ~BrowserEvents() = default;

    LONG refs_ = 1;
    Pane* pane_;
};

////////////////////////////////////////////////////////////////////////////////
// Theme and fonts

bool SystemUsesDarkApps() {
    return ReadUserDword(
               L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\"
               L"Personalize",
               L"AppsUseLightTheme", 1) == 0;
}

COLORREF SystemAccentColor() {
    // Stored as 0xAABBGGRR.
    DWORD value = ReadUserDword(L"Software\\Microsoft\\Windows\\DWM",
                                L"AccentColor", 0xFFD77800);
    return RGB(value & 0xFF, (value >> 8) & 0xFF, (value >> 16) & 0xFF);
}

// Windows keeps lighter and darker shades of the accent color. Dark mode
// uses a light one (the "Light 2" shade) for highlights, light mode a dark
// one ("Dark 1"), so they stand out against the background.
bool AccentPaletteColor(int index, COLORREF& color) {
    BYTE palette[32] = {};
    DWORD size = sizeof(palette);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
                     L"AccentPalette", RRF_RT_REG_BINARY, nullptr, palette,
                     &size) != ERROR_SUCCESS ||
        size < 32) {
        return false;
    }
    color = RGB(palette[index * 4], palette[index * 4 + 1],
                palette[index * 4 + 2]);
    return true;
}

double RelativeLuminance(COLORREF color) {
    auto channel = [](int value) {
        double c = value / 255.0;
        return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(GetRValue(color)) +
           0.7152 * channel(GetGValue(color)) +
           0.0722 * channel(GetBValue(color));
}

double ContrastRatio(COLORREF a, COLORREF b) {
    double x = RelativeLuminance(a);
    double y = RelativeLuminance(b);
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

COLORREF MixColors(COLORREF a, COLORREF b, double amount) {
    auto mix = [amount](int x, int y) {
        return static_cast<int>(x + (y - x) * amount + 0.5);
    };
    return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)),
               mix(GetBValue(a), GetBValue(b)));
}

// Lightens (or darkens) a color until it's easy to see on the background.
COLORREF WithContrast(COLORREF color, COLORREF background, double ratio) {
    COLORREF target = RelativeLuminance(background) < 0.5 ? RGB(255, 255, 255)
                                                          : RGB(0, 0, 0);
    for (int step = 0; step < 20 && ContrastRatio(color, background) < ratio;
         step++) {
        color = MixColors(color, target, 0.1);
    }
    return color;
}

// Lets the shell's own controls (folder views, scroll bars, menus) follow the
// system's dark mode. These uxtheme exports are undocumented but have been
// stable since Windows 10 1903; if they're missing, the app stays light.
void AllowDarkModeForApp() {
    HMODULE uxtheme =
        LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!uxtheme) {
        return;
    }
    using SetPreferredAppMode_t = int(WINAPI*)(int mode);
    auto setPreferredAppMode = reinterpret_cast<SetPreferredAppMode_t>(
        GetProcAddress(uxtheme, MAKEINTRESOURCEA(135)));
    if (setPreferredAppMode) {
        setPreferredAppMode(1);  // AllowDark
    }
    using FlushMenuThemes_t = void(WINAPI*)();
    auto flushMenuThemes = reinterpret_cast<FlushMenuThemes_t>(
        GetProcAddress(uxtheme, MAKEINTRESOURCEA(136)));
    if (flushMenuThemes) {
        flushMenuThemes();
    }
}

void AllowDarkModeForWindow(HWND hWnd, bool allow) {
    static auto allowDarkModeForWindow = []() {
        using AllowDarkModeForWindow_t = BOOL(WINAPI*)(HWND, BOOL);
        HMODULE uxtheme = GetModuleHandleW(L"uxtheme.dll");
        return uxtheme ? reinterpret_cast<AllowDarkModeForWindow_t>(
                             GetProcAddress(uxtheme, MAKEINTRESOURCEA(133)))
                       : nullptr;
    }();
    if (allowDarkModeForWindow) {
        allowDarkModeForWindow(hWnd, allow);
    }
}

void UpdateColors() {
    g.dark = SystemUsesDarkApps();
    COLORREF accent = SystemAccentColor();
    AccentPaletteColor(g.dark ? 1 : 4, accent);
    if (g.dark) {
        g.colors = {RGB(25, 25, 25),  RGB(32, 32, 32),  RGB(255, 255, 255),
                    RGB(140, 140, 140), RGB(55, 55, 55), RGB(45, 45, 45),
                    RGB(45, 45, 45),  RGB(75, 75, 75),  accent, 0};
    } else {
        g.colors = {RGB(229, 229, 229), RGB(243, 243, 243), RGB(26, 26, 26),
                    RGB(150, 150, 150), RGB(226, 226, 226), RGB(212, 212, 212),
                    RGB(255, 255, 255), RGB(200, 200, 200), accent, 0};
    }
    // Make sure it stands out against the toolbar, and pick black or white
    // text for buttons filled with it, whichever reads better.
    g.colors.accent = WithContrast(g.colors.accent, g.colors.bar, 4.5);
    g.colors.onAccent =
        ContrastRatio(g.colors.accent, RGB(0, 0, 0)) >=
                ContrastRatio(g.colors.accent, RGB(255, 255, 255))
            ? RGB(0, 0, 0)
            : RGB(255, 255, 255);

    for (HBRUSH* brush : {&g.windowBrush, &g.barBrush, &g.editBrush}) {
        if (*brush) {
            DeleteObject(*brush);
        }
    }
    g.windowBrush = CreateSolidBrush(g.colors.window);
    g.barBrush = CreateSolidBrush(g.colors.bar);
    g.editBrush = CreateSolidBrush(g.colors.editBackground);
}

bool FontExists(PCWSTR face) {
    LOGFONTW lf = {};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(lf.lfFaceName, face);
    bool found = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(
        dc, &lf,
        [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM param) -> int {
            *reinterpret_cast<bool*>(param) = true;
            return 0;
        },
        reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}

void UpdateFonts() {
    if (g.textFont) {
        DeleteObject(g.textFont);
    }
    if (g.iconFont) {
        DeleteObject(g.iconFont);
    }

    NONCLIENTMETRICSW ncm = {sizeof(ncm)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0,
                               g.dpi);
    g.textFont = CreateFontIndirectW(&ncm.lfMessageFont);

    static const bool hasFluentIcons = FontExists(L"Segoe Fluent Icons");
    LOGFONTW iconFont = {};
    iconFont.lfHeight = -S(16);
    iconFont.lfCharSet = DEFAULT_CHARSET;
    iconFont.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(iconFont.lfFaceName,
             hasFluentIcons ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets");
    g.iconFont = CreateFontIndirectW(&iconFont);
    if (g.smallIconFont) {
        DeleteObject(g.smallIconFont);
    }
    iconFont.lfHeight = -S(10);
    g.smallIconFont = CreateFontIndirectW(&iconFont);

    LOGFONTW textLog = {};
    GetObjectW(g.textFont, sizeof(textLog), &textLog);
    if (g.boldFont) {
        DeleteObject(g.boldFont);
    }
    LOGFONTW boldLog = textLog;
    boldLog.lfWeight = FW_SEMIBOLD;
    g.boldFont = CreateFontIndirectW(&boldLog);
    if (g.monoFont) {
        DeleteObject(g.monoFont);
    }
    LOGFONTW monoLog = textLog;
    wcscpy_s(monoLog.lfFaceName,
             FontExists(L"Cascadia Mono") ? L"Cascadia Mono" : L"Consolas");
    g.monoFont = CreateFontIndirectW(&monoLog);

    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, g.textFont);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    g.textHeight = tm.tmHeight;
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
}

////////////////////////////////////////////////////////////////////////////////
// Buttons (owner-drawn, so they match light and dark mode)

LRESULT CALLBACK ButtonHoverProc(HWND hWnd,
                                 UINT uMsg,
                                 WPARAM wParam,
                                 LPARAM lParam,
                                 UINT_PTR,
                                 DWORD_PTR) {
    switch (uMsg) {
        case WM_MOUSEMOVE:
            if (!GetPropW(hWnd, L"hot")) {
                SetPropW(hWnd, L"hot", reinterpret_cast<HANDLE>(1));
                TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hWnd, 0};
                TrackMouseEvent(&tme);
                InvalidateRect(hWnd, nullptr, FALSE);
            }
            break;
        case WM_MOUSELEAVE:
            RemovePropW(hWnd, L"hot");
            InvalidateRect(hWnd, nullptr, FALSE);
            break;
        case WM_NCDESTROY:
            RemovePropW(hWnd, L"hot");
            RemovePropW(hWnd, L"glyph");
            RemovePropW(hWnd, L"dropdown");
            RemovePropW(hWnd, L"accent");
            RemovePropW(hWnd, L"checked");
            RemovePropW(hWnd, L"primary");
            RemovePropW(hWnd, L"compact");
            RemovePropW(hWnd, L"filled");
            RemoveWindowSubclass(hWnd, ButtonHoverProc, 0);
            break;
    }
    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

void AddTooltip(HWND control, PCWSTR text) {
    if (!text) {
        return;
    }
    TTTOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = GetParent(control);
    ti.uId = reinterpret_cast<UINT_PTR>(control);
    ti.lpszText = const_cast<PWSTR>(text);
    SendMessageW(g.tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
}

HWND CreateButton(HWND parent,
                  int id,
                  WCHAR glyph,
                  PCWSTR label,
                  PCWSTR tooltip) {
    HWND button = CreateWindowExW(
        0, L"BUTTON", label, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0,
        parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g.instance,
        nullptr);
    SetPropW(button, L"glyph", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(glyph)));
    SetWindowSubclass(button, ButtonHoverProc, 0, 0);
    AddTooltip(button, tooltip);
    return button;
}

int LabelButtonWidth(HWND button);

void DrawButton(const DRAWITEMSTRUCT* dis) {
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    bool pressed = dis->itemState & ODS_SELECTED;
    bool disabled = dis->itemState & ODS_DISABLED;
    bool hot = GetPropW(dis->hwndItem, L"hot") != nullptr;

    FillRect(dc, &rc, g.barBrush);
    bool checked = GetPropW(dis->hwndItem, L"checked") != nullptr;
    bool primary = GetPropW(dis->hwndItem, L"primary") != nullptr && !disabled;
    // Always with a background, and the text in the middle.
    bool filled = GetPropW(dis->hwndItem, L"filled") != nullptr;
    if (primary) {
        // Filled with the accent color, like Windows' main buttons.
        COLORREF fill = g.colors.accent;
        if (pressed) {
            fill = MixColors(fill, g.colors.bar, 0.25);
        } else if (hot) {
            fill = MixColors(fill, g.colors.bar, 0.12);
        }
        HBRUSH brush = CreateSolidBrush(fill);
        HGDIOBJ oldBrush = SelectObject(dc, brush);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, rc.left, rc.top, rc.right + 1, rc.bottom + 1, S(8),
                  S(8));
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(brush);
    } else if ((pressed || hot || checked || filled) && !disabled) {
        HBRUSH brush = CreateSolidBrush(
            pressed || (hot && (checked || filled)) ? g.colors.pressed
                                                    : g.colors.hover);
        HGDIOBJ oldBrush = SelectObject(dc, brush);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, rc.left, rc.top, rc.right + 1, rc.bottom + 1, S(8),
                  S(8));
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(brush);
    }

    if ((dis->itemState & ODS_FOCUS) && !(dis->itemState & ODS_NOFOCUSRECT)) {
        HPEN pen = CreatePen(PS_SOLID, std::max(1, S(2)),
                             primary ? g.colors.text : g.colors.accent);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, rc.left + 1, rc.top + 1, rc.right, rc.bottom, S(8),
                  S(8));
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
    }

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, disabled ? g.colors.subtle : g.colors.text);
    if ((GetPropW(dis->hwndItem, L"accent") || checked) && !disabled) {
        SetTextColor(dc, g.colors.accent);
    }
    if (primary) {
        SetTextColor(dc, g.colors.onAccent);
    }

    WCHAR glyph[2] = {static_cast<WCHAR>(reinterpret_cast<UINT_PTR>(
                          GetPropW(dis->hwndItem, L"glyph"))),
                      0};
    WCHAR label[64];
    int labelLength = GetWindowTextW(dis->hwndItem, label, ARRAYSIZE(label));
    if (GetPropW(dis->hwndItem, L"compact")) {
        labelLength = 0;
    }

    HGDIOBJ oldFont = SelectObject(dc, g.iconFont);
    if (labelLength == 0) {
        DrawTextW(dc, glyph, 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        if (filled) {
            rc.left += std::max(0, static_cast<int>(rc.right - rc.left) -
                                       LabelButtonWidth(dis->hwndItem)) /
                       2;
        }
        RECT glyphRect = rc;
        glyphRect.left += S(10);
        glyphRect.right = glyphRect.left + S(18);
        DrawTextW(dc, glyph, 1, &glyphRect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        // Only the icon takes the accent color; the text stays readable.
        SetTextColor(dc, disabled  ? g.colors.subtle
                         : primary ? g.colors.onAccent
                                   : g.colors.text);
        SelectObject(dc, g.textFont);
        RECT textRect = rc;
        textRect.left = glyphRect.right + S(8);
        DrawTextW(dc, label, labelLength, &textRect,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        if (GetPropW(dis->hwndItem, L"dropdown")) {
            // A small down arrow, like File Explorer's Sort and View buttons.
            LOGFONTW chevronFont = {};
            GetObjectW(g.iconFont, sizeof(chevronFont), &chevronFont);
            chevronFont.lfHeight = -S(10);
            HFONT smallFont = CreateFontIndirectW(&chevronFont);
            SelectObject(dc, smallFont);
            RECT chevronRect = rc;
            chevronRect.right -= S(10);
            chevronRect.left = chevronRect.right - S(12);
            WCHAR chevron[2] = {kGlyphChevronDown, 0};
            DrawTextW(dc, chevron, 1, &chevronRect,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dc, g.textFont);
            DeleteObject(smallFont);
        }
    }
    SelectObject(dc, oldFont);
}

// Shows just a button's icon, for when there's little room.
void SetCompactButton(HWND button, bool compact) {
    if (compact == (GetPropW(button, L"compact") != nullptr)) {
        return;
    }
    if (compact) {
        SetPropW(button, L"compact", reinterpret_cast<HANDLE>(1));
    } else {
        RemovePropW(button, L"compact");
    }
    InvalidateRect(button, nullptr, FALSE);
}

int LabelButtonWidth(HWND button) {
    if (GetPropW(button, L"compact")) {
        return S(36);
    }
    WCHAR label[64];
    int length = GetWindowTextW(button, label, ARRAYSIZE(label));
    HDC dc = GetDC(button);
    HGDIOBJ old = SelectObject(dc, g.textFont);
    SIZE size = {};
    GetTextExtentPoint32W(dc, label, length, &size);
    SelectObject(dc, old);
    ReleaseDC(button, dc);
    int width = S(10) + S(18) + S(8) + size.cx + S(12);
    if (GetPropW(button, L"dropdown")) {
        width += S(18);
    }
    return width;
}

////////////////////////////////////////////////////////////////////////////////
// Pane actions

Pidl GetPaneFolder(Pane* pane) {
    Pidl pidl;
    ComPtr<IFolderView> folderView;
    ComPtr<IShellItem> folder;
    if (pane->browser &&
        SUCCEEDED(pane->browser->GetCurrentView(IID_PPV_ARGS(folderView.Put()))) &&
        SUCCEEDED(folderView->GetFolder(IID_PPV_ARGS(folder.Put())))) {
        SHGetIDListFromObject(folder.Get(), pidl.Put());
    }
    return pidl;
}

// The single selected folder in a pane, if exactly one folder is selected.
Pidl GetSelectedFolder(Pane* pane) {
    Pidl pidl;
    ComPtr<IFolderView2> folderView;
    ComPtr<IShellItemArray> selection;
    ComPtr<IShellItem> item;
    DWORD count = 0;
    SFGAOF attributes = 0;
    if (pane->browser &&
        SUCCEEDED(pane->browser->GetCurrentView(IID_PPV_ARGS(folderView.Put()))) &&
        SUCCEEDED(folderView->GetSelection(FALSE, selection.Put())) &&
        selection && SUCCEEDED(selection->GetCount(&count)) && count == 1 &&
        SUCCEEDED(selection->GetItemAt(0, item.Put())) &&
        SUCCEEDED(item->GetAttributes(SFGAO_FOLDER, &attributes)) &&
        (attributes & SFGAO_FOLDER)) {
        SHGetIDListFromObject(item.Get(), pidl.Put());
    }
    return pidl;
}

void FocusView(Pane* pane) {
    ComPtr<IShellView> view;
    HWND viewWindow = nullptr;
    if (pane->browser &&
        SUCCEEDED(pane->browser->GetCurrentView(IID_PPV_ARGS(view.Put()))) &&
        SUCCEEDED(view->GetWindow(&viewWindow)) && viewWindow) {
        SetFocus(viewWindow);
    }
}

void UpdateTitle() {
    Pidl folder = GetPaneFolder(ActivePane());
    std::wstring name = PidlName(folder.Get(), SIGDN_NORMALDISPLAY);
    std::wstring title =
        name.empty() ? std::wstring(kAppName) : name + L" - " + kAppName;
    SetWindowTextW(g.main, title.c_str());
}

void SetActivePane(int index) {
    if (g.active == index) {
        return;
    }
    g.active = index;
    for (Pane* pane : g.panes) {
        InvalidateRect(pane->hwnd, nullptr, FALSE);
    }
    UpdateTitle();
}

void Navigate(Pane* pane, PCIDLIST_ABSOLUTE pidl) {
    if (pane->browser && pidl) {
        pane->browser->BrowseToIDList(pidl, SBSP_ABSOLUTE);
    }
}

// Opens a typed path: folders (including zip files) open in the pane, other
// files open in their default app.
bool OpenPath(Pane* pane, PCWSTR text) {
    WCHAR expanded[4096];
    if (!ExpandEnvironmentStringsW(text, expanded, ARRAYSIZE(expanded))) {
        wcscpy_s(expanded, text);
    }
    StrTrimW(expanded, L" \t\"");
    if (!*expanded) {
        return false;
    }

    Pidl pidl;
    SFGAOF attributes = 0;
    if (FAILED(SHParseDisplayName(expanded, nullptr, pidl.Put(), SFGAO_FOLDER,
                                  &attributes))) {
        return false;
    }

    if (attributes & SFGAO_FOLDER) {
        Navigate(pane, pidl.Get());
    } else {
        SHELLEXECUTEINFOW sei = {sizeof(sei)};
        sei.fMask = SEE_MASK_IDLIST;
        sei.hwnd = g.main;
        sei.lpIDList = const_cast<LPITEMIDLIST>(
            reinterpret_cast<LPCITEMIDLIST>(pidl.Get()));
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
    }
    return true;
}

void ResetPathText(Pane* pane) {
    Pidl folder = GetPaneFolder(pane);
    SetWindowTextW(pane->path,
                   PidlName(folder.Get(), SIGDN_DESKTOPABSOLUTEEDITING).c_str());
}

Pidl ClonePidl(PCIDLIST_ABSOLUTE pidl);

// Works out whether the pane now shows search results, and for which folder:
// a new search, or an earlier one after Back or Forward.
void NoteSearchResults(Pane* pane, PCIDLIST_ABSOLUTE pidl) {
    pane->inSearchResults = pane->expectSearchResults;
    pane->expectSearchResults = false;
    auto& shown = pane->shownSearches;
    auto known = shown.end();
    if (!shown.empty() && PidlName(pidl, SIGDN_FILESYSPATH).empty()) {
        known = std::find_if(shown.begin(), shown.end(), [&](const auto& entry) {
            return ILIsEqual(entry.results.Get(), pidl);
        });
    }
    if (pane->inSearchResults && pane->searchOrigin) {
        if (known != shown.end()) {
            shown.erase(known);
        }
        constexpr size_t kMaxShownSearches = 50;
        if (shown.size() >= kMaxShownSearches) {
            shown.erase(shown.begin());
        }
        shown.push_back({ClonePidl(pidl), ClonePidl(pane->searchOrigin.Get())});
    } else if (known != shown.end()) {
        pane->inSearchResults = true;
        pane->searchOrigin = ClonePidl(known->origin.Get());
    } else if (!pane->inSearchResults) {
        pane->searchOrigin = Pidl();
    }
}

void OnPaneNavigated(Pane* pane, PCIDLIST_ABSOLUTE pidl) {
    NoteSearchResults(pane, pidl);

    SetWindowTextW(pane->path,
                   PidlName(pidl, SIGDN_DESKTOPABSOLUTEEDITING).c_str());
    RebuildCrumbs(pane, pidl);
    UpdateSearchCue(pane, pidl);
    pane->freeSpaceCheckedAt = 0;
    pane->lastSelectedCount = -1;
    UpdateStatus(pane);
    UpdateFavoriteButton(pane);
    UpdatePairButton();
    HookPaneView(pane);
    RememberFolder(pidl);
    ApplyRecentSort(pane);
    if (pane == ActivePane()) {
        UpdateTitle();
    }
}

void GoBack(Pane* pane) {
    pane->browser->BrowseToIDList(nullptr, SBSP_NAVIGATEBACK);
}

void GoForward(Pane* pane) {
    pane->browser->BrowseToIDList(nullptr, SBSP_NAVIGATEFORWARD);
}

void GoUp(Pane* pane) {
    pane->browser->BrowseToIDList(nullptr, SBSP_PARENT);
}

void Refresh(Pane* pane) {
    ComPtr<IShellView> view;
    if (SUCCEEDED(pane->browser->GetCurrentView(IID_PPV_ARGS(view.Put())))) {
        view->Refresh();
    }
}

void SwapPanes() {
    Pidl left = GetPaneFolder(g.panes[0]);
    Pidl right = GetPaneFolder(g.panes[1]);
    Navigate(g.panes[0], right.Get());
    Navigate(g.panes[1], left.Get());
}

// Shows the selected folder (or, with nothing selected, the current folder) in
// the other pane.
void ShowInOtherPane() {
    Pidl folder = GetSelectedFolder(ActivePane());
    if (!folder) {
        folder = GetPaneFolder(ActivePane());
    }
    Navigate(OtherPane(), folder.Get());
}

// Asking what to do when names clash. Windows' own "Replace or Skip Files"
// dialog needs two steps to keep both files, so DualPane asks first, in a slim
// bar near the bottom of its window.

enum class ConflictChoice { Cancel, KeepBoth, Replace, Skip, Compare, KeepBothAlways };

constexpr WCHAR kConflictClass[] = L"DualPaneConflictDialog";

struct ConflictDialog {
    std::wstring summary;
    std::wstring message;
    bool folder = false;
    bool rounded = false;
    HFONT messageFont = nullptr;
    HFONT glyphFont = nullptr;
    HFONT badgeFont = nullptr;
    HWND firstButton = nullptr;
    RECT iconRect = {};
    RECT summaryRect = {};
    RECT messageRect = {};
    ConflictChoice result = ConflictChoice::Cancel;
    bool done = false;
};

void SaveSettings();

void DrawGlyph(HDC dc, WCHAR glyph, HFONT font, RECT rc, COLORREF color);

// The buttons in the bar always have a background, and the first one is tinted
// with the accent color.
void DrawConflictButton(const DRAWITEMSTRUCT* dis) {
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    bool pressed = dis->itemState & ODS_SELECTED;
    bool hot = GetPropW(dis->hwndItem, L"hot") != nullptr;
    COLORREF fill = pressed || hot ? g.colors.pressed : g.colors.hover;
    COLORREF line = g.colors.border;
    if (dis->CtlID == 1) {
        fill = MixColors(g.colors.bar, g.colors.accent,
                         pressed ? 0.2 : hot ? 0.4 : 0.3);
        line = MixColors(g.colors.bar, g.colors.accent, 0.5);
    }
    bool focus = (dis->itemState & ODS_FOCUS) &&
                 !(dis->itemState & ODS_NOFOCUSRECT);

    FillRect(dc, &rc, g.barBrush);
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_INSIDEFRAME, focus ? std::max(1, S(2)) : 1,
                         focus ? g.colors.accent : line);
    HGDIOBJ oldBrush = SelectObject(dc, brush);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, S(10), S(10));
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);

    auto glyph = static_cast<WCHAR>(
        reinterpret_cast<UINT_PTR>(GetPropW(dis->hwndItem, L"glyph")));
    if (glyph) {
        DrawGlyph(dc, glyph, g.iconFont, rc, g.colors.text);
        return;
    }
    WCHAR label[64];
    int length = GetWindowTextW(dis->hwndItem, label, ARRAYSIZE(label));
    HGDIOBJ oldFont = SelectObject(dc, g.textFont);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, g.colors.text);
    DrawTextW(dc, label, length, &rc,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldFont);
}

LRESULT CALLBACK ConflictWndProc(HWND hWnd,
                                 UINT uMsg,
                                 WPARAM wParam,
                                 LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog = reinterpret_cast<ConflictDialog*>(
        GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }

    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            FillRect(dc, &rc, g.barBrush);
            SetBkMode(dc, TRANSPARENT);
            // An outline, so the bar stands out from the panes behind it
            HPEN line = CreatePen(
                PS_INSIDEFRAME, 1,
                MixColors(g.colors.bar, g.colors.text, g.dark ? 0.3 : 0.25));
            HGDIOBJ oldPen = SelectObject(dc, line);
            HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
            int corner = dialog->rounded ? S(16) : 0;
            RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, corner, corner);
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
            DeleteObject(line);
            // The file or folder, with a warning sign on its corner
            RECT icon = dialog->iconRect;
            DrawGlyph(dc, dialog->folder ? 0xE8B7 : 0xE8A5, dialog->glyphFont,
                      icon, g.colors.subtle);
            RECT badge = {icon.right - S(15), icon.bottom - S(15), icon.right,
                          icon.bottom};
            FillRect(dc, &badge, g.barBrush);
            DrawGlyph(dc, 0xE7BA, dialog->badgeFont, badge,
                      g.dark ? RGB(255, 185, 60) : RGB(157, 93, 0));
            HGDIOBJ oldFont = SelectObject(dc, g.textFont);
            SetTextColor(dc, g.colors.subtle);
            DrawTextW(dc, dialog->summary.c_str(), -1, &dialog->summaryRect,
                      DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
            SelectObject(dc, dialog->messageFont);
            SetTextColor(dc, g.colors.text);
            DrawTextW(dc, dialog->message.c_str(), -1, &dialog->messageRect,
                      DT_LEFT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
            SelectObject(dc, oldFont);
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_DRAWITEM:
            DrawConflictButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;

        case WM_NCHITTEST:
            return HTCAPTION;  // It can be dragged out of the way

        case WM_SETFOCUS:
            // Back from another program
            SetFocus(dialog->firstButton);
            return 0;

        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED && LOWORD(wParam) >= 1 &&
                LOWORD(wParam) <= 6) {
                static const ConflictChoice choices[] = {
                    ConflictChoice::KeepBoth, ConflictChoice::Replace,
                    ConflictChoice::Skip, ConflictChoice::Compare,
                    ConflictChoice::KeepBothAlways, ConflictChoice::Cancel};
                dialog->result = choices[LOWORD(wParam) - 1];
                dialog->done = true;
                return 0;
            }
            break;

        case WM_CLOSE:
            dialog->result = ConflictChoice::Cancel;
            dialog->done = true;
            return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

int MeasureTextHeight(HFONT font, const std::wstring& text, int width) {
    HDC dc = GetDC(g.main);
    HGDIOBJ old = SelectObject(dc, font);
    RECT rc = {0, 0, width, 0};
    DrawTextW(dc, text.c_str(), -1, &rc,
              DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
    SelectObject(dc, old);
    ReleaseDC(g.main, dc);
    return rc.bottom;
}

SIZE MeasureLine(HFONT font, const std::wstring& text) {
    HDC dc = GetDC(g.main);
    HGDIOBJ old = SelectObject(dc, font);
    SIZE size = {};
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()),
                          &size);
    SelectObject(dc, old);
    ReleaseDC(g.main, dc);
    return size;
}

// Leaves out the middle of a very long name, so its end can still be read.
std::wstring ShortName(const std::wstring& name) {
    constexpr size_t kStart = 32, kEnd = 16;
    if (name.size() <= kStart + kEnd + 1) {
        return name;
    }
    return name.substr(0, kStart) + L"\x2026" + name.substr(name.size() - kEnd);
}

ConflictChoice AskAboutConflicts(const std::wstring& summary,
                                 const std::wstring& message,
                                 bool plural,
                                 bool folder) {
    ConflictDialog dialog;
    dialog.summary = summary;
    dialog.message = message;
    dialog.folder = folder;

    LOGFONTW font = {};
    GetObjectW(g.textFont, sizeof(font), &font);
    font.lfHeight = font.lfHeight * 7 / 6;
    dialog.messageFont = CreateFontIndirectW(&font);
    GetObjectW(g.iconFont, sizeof(font), &font);
    font.lfHeight = -S(26);
    dialog.glyphFont = CreateFontIndirectW(&font);
    font.lfHeight = -S(14);
    dialog.badgeFont = CreateFontIndirectW(&font);

    struct Option {
        PCWSTR label;
        PCWSTR tooltip;
    };
    const Option options[] = {
        {L"Keep both", plural ? L"Add a number to the new names"
                              : L"Add a number to the new name"},
        {L"Replace", plural ? L"Replace the ones in the destination"
                            : L"Replace the one in the destination"},
        {L"Skip", plural ? L"Leave these where they are"
                         : L"Leave this one where it is"},
        {L"Compare", L"See both side by side"},
        {L"Always keep both", L"Keep both from now on, without asking. To turn it off, use View."},
    };
    constexpr int kOptions = static_cast<int>(ARRAYSIZE(options));

    // Everything in one line if there's room for it, or else the buttons go
    // below the text.
    RECT area;
    GetClientRect(g.main, &area);
    MapWindowPoints(g.main, nullptr, reinterpret_cast<POINT*>(&area), 2);
    int margin = S(16);
    int gap = S(8);
    int iconSize = S(32);
    int buttonHeight = S(34);
    int closeSize = buttonHeight;
    int maxWidth = std::max<int>(area.right - area.left - 2 * S(20), S(340));
    int widths[kOptions];
    int buttonsWidth = -gap;
    for (int i = 0; i < kOptions; i++) {
        widths[i] = MeasureLine(g.textFont, options[i].label).cx + 2 * S(13);
        buttonsWidth += widths[i] + gap;
    }
    int textLeft = margin + iconSize + S(14);
    int lineWidth =
        std::max(MeasureLine(g.textFont, summary).cx,
                 MeasureLine(dialog.messageFont, message).cx) + S(2);
    int fixed = textLeft + S(20) + buttonsWidth + gap + closeSize + margin;
    bool oneLine = fixed + std::min(lineWidth, S(260)) <= maxWidth;
    int width, textWidth;
    if (oneLine) {
        textWidth = std::min({lineWidth, S(460), maxWidth - fixed});
        width = fixed + textWidth;
    } else {
        int around = textLeft + gap + closeSize + margin;
        width = std::min(maxWidth, std::max(around + std::min(lineWidth, S(460)),
                                            2 * margin + buttonsWidth));
        textWidth = width - around;
    }

    int summaryHeight = MeasureTextHeight(g.textFont, summary, textWidth);
    int messageHeight =
        MeasureTextHeight(dialog.messageFont, message, textWidth);
    int textHeight = summaryHeight + S(3) + messageHeight;
    int rowHeight = std::max({textHeight, iconSize, buttonHeight});
    int textTop = margin + (rowHeight - textHeight) / 2;
    dialog.summaryRect = {textLeft, textTop, textLeft + textWidth,
                          textTop + summaryHeight};
    dialog.messageRect = {textLeft, textTop + summaryHeight + S(3),
                          textLeft + textWidth, textTop + textHeight};
    int iconTop = margin + (rowHeight - iconSize) / 2;
    dialog.iconRect = {margin, iconTop, margin + iconSize, iconTop + iconSize};

    POINT places[kOptions];
    int height = margin + rowHeight + margin;
    int x = oneLine ? textLeft + textWidth + S(20) : margin;
    int y = oneLine ? margin + (rowHeight - buttonHeight) / 2
                    : margin + rowHeight + S(12);
    for (int i = 0; i < kOptions; i++) {
        if (!oneLine && x > margin && x + widths[i] > width - margin) {
            x = margin;
            y += buttonHeight + gap;
        }
        places[i] = {x, y};
        x += widths[i] + gap;
    }
    if (!oneLine) {
        height = y + buttonHeight + margin;
    }

    int left = area.left + (area.right - area.left - width) / 2;
    int top = area.bottom - S(44) - height;
    MONITORINFO monitor = {sizeof(monitor)};
    if (GetMonitorInfoW(MonitorFromWindow(g.main, MONITOR_DEFAULTTONEAREST),
                        &monitor)) {
        const RECT& work = monitor.rcWork;
        left = std::max<int>(work.left, std::min<int>(left, work.right - width));
        top = std::max<int>(work.top, std::min<int>(top, work.bottom - height));
    }

    HWND window = CreateWindowExW(
        0, kConflictClass, L"Replace or Skip Files", WS_POPUP | WS_CLIPCHILDREN,
        left, top, width, height, g.main, nullptr, g.instance, &dialog);
    auto deleteFonts = [&] {
        DeleteObject(dialog.messageFont);
        DeleteObject(dialog.glyphFont);
        DeleteObject(dialog.badgeFont);
    };
    if (!window) {
        deleteFonts();
        return ConflictChoice::Cancel;
    }
    BOOL dark = g.dark;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                          sizeof(dark));
    // Rounded corners with a shadow. Windows 10 doesn't have them.
    int corners = 2;  // DWMWCP_ROUND
    dialog.rounded = SUCCEEDED(DwmSetWindowAttribute(
        window, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corners,
        sizeof(corners)));
    COLORREF noBorder = 0xFFFFFFFE;  // DWMWA_COLOR_NONE: it draws its own
    DwmSetWindowAttribute(window, 34 /* DWMWA_BORDER_COLOR */, &noBorder,
                          sizeof(noBorder));

    for (int i = 0; i <= kOptions; i++) {
        bool close = i == kOptions;
        HWND button = CreateButton(window, i + 1, close ? 0xE711 : 0,
                                   close ? L"" : options[i].label,
                                   close ? L"Cancel (Esc)" : options[i].tooltip);
        SetWindowLongPtrW(button, GWL_STYLE,
                          GetWindowLongPtrW(button, GWL_STYLE) | WS_TABSTOP);
        if (close) {
            SetWindowPos(button, nullptr, width - margin - closeSize,
                         oneLine ? places[0].y : margin, closeSize, closeSize,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        } else {
            SetWindowPos(button, nullptr, places[i].x, places[i].y, widths[i],
                         buttonHeight, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (i == 0) {
            dialog.firstButton = button;
        }
    }

    EnableWindow(g.main, FALSE);
    ShowWindow(window, SW_SHOW);
    SetFocus(dialog.firstButton);

    MSG msg;
    bool quit = false;
    while (!dialog.done) {
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {
            quit = true;
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            dialog.result = ConflictChoice::Cancel;
            dialog.done = true;
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            IsChild(window, msg.hwnd)) {
            SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
            continue;
        }
        if (IsDialogMessageW(window, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    EnableWindow(g.main, TRUE);
    DestroyWindow(window);
    deleteFonts();
    SetActiveWindow(g.main);
    if (quit) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        return ConflictChoice::Cancel;
    }

    if (dialog.result == ConflictChoice::KeepBothAlways) {
        g.keepBothOnConflict = true;
        SaveSettings();
        return ConflictChoice::KeepBoth;
    }
    return dialog.result;
}

std::wstring FileSystemPath(IShellItem* item) {
    std::wstring result;
    PWSTR path = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        result = path;
        CoTaskMemFree(path);
    }
    return result;
}

// The name File Explorer gives a kept copy: "Report (2).pdf", or (3), (4)...
// if those are taken too. `taken` holds names already given out in this
// operation, in lowercase.
std::wstring NumberedName(const std::wstring& folder,
                          const std::wstring& name,
                          bool isFolder,
                          std::set<std::wstring>& taken) {
    std::wstring base = name;
    std::wstring extension;
    if (!isFolder) {
        PCWSTR dot = PathFindExtensionW(name.c_str());
        if (*dot && dot != name.c_str()) {
            extension = dot;
            base = name.substr(0, dot - name.c_str());
        }
    }

    for (int n = 2; n < 10000; n++) {
        std::wstring candidate =
            base + L" (" + std::to_wstring(n) + L")" + extension;
        std::wstring lower = candidate;
        CharLowerBuffW(lower.data(), static_cast<DWORD>(lower.size()));
        if (taken.count(lower) ||
            GetFileAttributesW((folder + L"\\" + candidate).c_str()) !=
                INVALID_FILE_ATTRIBUTES) {
            continue;
        }
        taken.insert(lower);
        return candidate;
    }
    return name;
}

// Lets go of the files DualPane's own previews have open, and doesn't open
// any until this goes away.
struct PreviewPause {
    PreviewPause() {
        g.previewPaused++;
        for (Pane* pane : g.panes) {
            if (pane) {
                ClearPreview(pane);
            }
        }
    }
    ~PreviewPause() { g.previewPaused--; }
    PreviewPause(const PreviewPause&) = delete;
    PreviewPause& operator=(const PreviewPause&) = delete;
};

// Shows what keeps these from being moved or renamed, if that's why they are
// still there.
void OfferWhatsUsing(const std::vector<std::wstring>& paths,
                     const std::function<void()>& retry);

// Before moving: if programs have some of these open, offers to close them.
// Returns false to call the move off. `skip` gets the items to leave behind.
bool FreeForMove(const std::vector<std::wstring>& paths,
                 std::set<std::wstring>& skip);

// The folder a file or folder is in; empty for a drive.
std::wstring ParentPath(std::wstring path) {
    if (path.empty() || PathIsRootW(path.c_str())) {
        return L"";
    }
    PathRemoveFileSpecW(path.data());
    path.resize(wcslen(path.c_str()));
    return path;
}

// The ones that exist, as shell items.
ComPtr<IShellItemArray> ItemsFromPaths(const std::vector<std::wstring>& paths) {
    std::vector<Pidl> pidls;
    std::vector<PCIDLIST_ABSOLUTE> list;
    for (const std::wstring& path : paths) {
        Pidl pidl;
        if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, pidl.Put(), 0,
                                         nullptr))) {
            list.push_back(pidl.Get());
            pidls.push_back(std::move(pidl));
        }
    }
    ComPtr<IShellItemArray> items;
    if (!list.empty()) {
        SHCreateShellItemArrayFromIDLists(static_cast<UINT>(list.size()),
                                          list.data(), items.Put());
    }
    return items;
}

// Something to copy or move, and what has the same name there.
struct Clash {
    std::wstring source;
    std::wstring destination;
};

bool CompareClashes(const std::vector<Clash>& clashes,
                    const std::wstring& destinationName,
                    bool move,
                    std::vector<ConflictChoice>& choices);

// Where files put in this folder go on disk. For a library, like Pictures,
// that's one of the folders in it. Empty if it isn't on disk.
std::wstring SaveFolderPath(PCIDLIST_ABSOLUTE pidl) {
    std::wstring path = PidlName(pidl, SIGDN_FILESYSPATH);
    ComPtr<IShellItem> item;
    ComPtr<IShellLibrary> library;
    ComPtr<IShellItem> folder;
    if (path.empty() && pidl &&
        SUCCEEDED(SHCreateItemFromIDList(pidl, IID_PPV_ARGS(item.Put()))) &&
        SUCCEEDED(CoCreateInstance(CLSID_ShellLibrary, nullptr,
                                   CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(library.Put()))) &&
        SUCCEEDED(library->LoadLibraryFromItem(item.Get(), STGM_READ)) &&
        SUCCEEDED(library->GetDefaultSaveFolder(DSFT_DETECT,
                                                IID_PPV_ARGS(folder.Put())))) {
        path = FileSystemPath(folder.Get());
    }
    return path;
}

std::wstring LowerText(std::wstring text);

// Copies or moves items into a folder, with the usual Windows progress and
// undo handling, and DualPane's own question when names clash. `result` gets
// the names they have there.
void TransferItems(IShellItemArray* selection,
                   PCIDLIST_ABSOLUTE destinationFolder,
                   const std::wstring& sourceName,
                   bool move,
                   std::vector<std::wstring>* result = nullptr) {
    DWORD count = 0;
    if (!selection || FAILED(selection->GetCount(&count)) || count == 0) {
        MessageBeep(MB_ICONINFORMATION);
        return;
    }

    Pidl destinationPidl =
        destinationFolder ? ClonePidl(destinationFolder) : Pidl();
    std::wstring destinationPath = SaveFolderPath(destinationPidl.Get());
    if (!destinationPath.empty() &&
        PidlName(destinationPidl.Get(), SIGDN_FILESYSPATH).empty()) {
        Pidl folder;
        if (SUCCEEDED(SHParseDisplayName(destinationPath.c_str(), nullptr,
                                         folder.Put(), 0, nullptr))) {
            destinationPidl = std::move(folder);
        }
    }
    ComPtr<IShellItem> destination;
    if (!destinationPidl ||
        FAILED(SHCreateItemFromIDList(destinationPidl.Get(),
                                      IID_PPV_ARGS(destination.Put())))) {
        MessageBeep(MB_ICONWARNING);
        return;
    }

    // Look for items that already exist in the destination. Only for normal
    // folders on disk; anything else is left to Windows' own dialog.
    std::vector<bool> conflicts(count, false);
    std::vector<std::wstring> names(count);
    std::vector<bool> isFolder(count, false);
    std::vector<bool> inSameFolder(count, false);
    // Items from different folders can have the same name as each other.
    std::vector<bool> repeated(count, false);
    std::set<std::wstring> seen;
    bool anyRepeated = false;
    int conflictCount = 0;
    int sameFolderCount = 0;
    std::vector<std::wstring> sources(count);
    std::wstring firstConflictName;
    int conflictFolders = 0;
    for (DWORD i = 0; i < count && !destinationPath.empty(); i++) {
        ComPtr<IShellItem> item;
        if (FAILED(selection->GetItemAt(i, item.Put()))) {
            continue;
        }
        std::wstring path = FileSystemPath(item.Get());
        if (path.empty()) {
            continue;
        }
        std::wstring parent = path;
        parent.resize(wcslen(parent.c_str()));
        PathRemoveFileSpecW(parent.data());
        parent.resize(wcslen(parent.c_str()));
        PCWSTR name = PathFindFileNameW(path.c_str());
        names[i] = name;
        DWORD sourceAttributes = GetFileAttributesW(path.c_str());
        isFolder[i] = sourceAttributes != INVALID_FILE_ATTRIBUTES &&
                      (sourceAttributes & FILE_ATTRIBUTE_DIRECTORY);
        if (_wcsicmp(parent.c_str(), destinationPath.c_str()) == 0) {
            // Already in that folder: a copy gets a numbered name without
            // asking, and a move has nothing to do.
            inSameFolder[i] = true;
            sameFolderCount++;
            continue;
        }
        sources[i] = path;
        if (!seen.insert(LowerText(name)).second) {
            repeated[i] = true;
            anyRepeated = true;
        }
        DWORD attributes = GetFileAttributesW(
            (destinationPath + L"\\" + name).c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES) {
            conflicts[i] = true;
            if (conflictCount++ == 0) {
                firstConflictName = name;
            }
            if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
                conflictFolders++;
            }
        }
    }
    if (move && sameFolderCount == static_cast<int>(count)) {
        MessageBeep(MB_ICONINFORMATION);  // Everything is already there.
        return;
    }

    std::vector<ConflictChoice> choices(count, ConflictChoice::KeepBoth);
    if (conflictCount > 0) {
        if (!g.keepBothOnConflict) {
            std::wstring summary =
                std::wstring(move ? L"Moving " : L"Copying ") +
                std::to_wstring(count) + (count == 1 ? L" item" : L" items") +
                L" from " + sourceName;
            std::wstring destinationName =
                PidlName(destinationPidl.Get(), SIGDN_NORMALDISPLAY);
            std::wstring where = L" in " + destinationName;
            std::wstring message =
                conflictCount == 1
                    ? L"\"" + ShortName(firstConflictName) +
                          L"\" already exists" + where
                    : std::to_wstring(conflictCount) +
                          (conflictFolders ? L" items" : L" files") +
                          L" already exist" + where;
            for (;;) {
                ConflictChoice choice =
                    AskAboutConflicts(summary, message, conflictCount > 1,
                                      conflictFolders == conflictCount);
                if (choice == ConflictChoice::Cancel) {
                    return;
                }
                if (choice != ConflictChoice::Compare) {
                    choices.assign(count, choice);
                    break;
                }
                std::vector<Clash> clashes;
                for (DWORD i = 0; i < count; i++) {
                    if (conflicts[i]) {
                        clashes.push_back(
                            {sources[i], destinationPath + L"\\" + names[i]});
                    }
                }
                std::vector<ConflictChoice> compared;
                if (CompareClashes(clashes, destinationName, move, compared)) {
                    size_t next = 0;
                    for (DWORD i = 0; i < count; i++) {
                        if (conflicts[i]) {
                            choices[i] = compared[next++];
                        }
                    }
                    break;
                }
                // Back to the question
            }
        }
    }

    std::unique_ptr<PreviewPause> pause;
    std::set<std::wstring> inUse;  // To leave behind
    if (move) {
        for (DWORD i = 0; i < count; i++) {
            if (conflicts[i] && choices[i] == ConflictChoice::Skip) {
                sources[i].clear();  // It's meant to stay behind
            }
        }
        // A file in the preview can't be moved.
        pause = std::make_unique<PreviewPause>();
        std::vector<std::wstring> moving = sources;
        std::erase(moving, L"");
        if (!FreeForMove(moving, inUse)) {
            return;
        }
    }

    ComPtr<IFileOperation> operation;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(operation.Put())))) {
        return;
    }
    operation->SetOwnerWindow(g.main);
    DWORD flags = FOF_ALLOWUNDO | FOF_NOCONFIRMMKDIR | kFofxAddUndoRecord;
    for (DWORD i = 0; i < count; i++) {
        if (conflicts[i] && choices[i] == ConflictChoice::Replace) {
            flags |= FOF_NOCONFIRMATION;
        }
    }
    operation->SetOperationFlags(flags);

    HRESULT hr = S_OK;
    if (conflictCount == 0 && sameFolderCount == 0 && !anyRepeated &&
        inUse.empty()) {
        hr = move ? operation->MoveItems(selection, destination.Get())
                  : operation->CopyItems(selection, destination.Get());
        if (result) {
            *result = names;
        }
    } else {
        // Names that stay as they are can't be used for numbered copies.
        std::set<std::wstring> taken;
        for (DWORD i = 0; i < count; i++) {
            if (!conflicts[i] && !inSameFolder[i] && !names[i].empty()) {
                std::wstring lower = names[i];
                CharLowerBuffW(lower.data(), static_cast<DWORD>(lower.size()));
                taken.insert(lower);
            }
        }
        bool any = false;
        for (DWORD i = 0; i < count && SUCCEEDED(hr); i++) {
            if (inUse.count(sources[i])) {
                continue;
            }
            std::wstring newName;
            if (inSameFolder[i]) {
                if (move) {
                    continue;
                }
                newName =
                    NumberedName(destinationPath, names[i], isFolder[i], taken);
            } else if (conflicts[i]) {
                if (choices[i] == ConflictChoice::Skip) {
                    continue;
                }
                if (choices[i] == ConflictChoice::KeepBoth || repeated[i]) {
                    newName = NumberedName(destinationPath, names[i],
                                           isFolder[i], taken);
                }
                // Replacing keeps the name.
            } else if (repeated[i]) {
                newName =
                    NumberedName(destinationPath, names[i], isFolder[i], taken);
            }
            ComPtr<IShellItem> item;
            if (FAILED(selection->GetItemAt(i, item.Put()))) {
                continue;
            }
            PCWSTR newNameOrNull = newName.empty() ? nullptr : newName.c_str();
            hr = move ? operation->MoveItem(item.Get(), destination.Get(),
                                            newNameOrNull, nullptr)
                      : operation->CopyItem(item.Get(), destination.Get(),
                                            newNameOrNull, nullptr);
            any = true;
            if (result) {
                result->push_back(newName.empty() ? names[i] : newName);
            }
        }
        if (!any) {
            return;
        }
    }
    if (FAILED(hr)) {
        return;
    }
    operation->PerformOperations();
    if (!move) {
        return;
    }
    pause.reset();
    std::erase_if(sources, [&](const std::wstring& path) {
        return path.empty() || inUse.count(path);
    });
    auto folder = std::make_shared<Pidl>(std::move(destinationPidl));
    OfferWhatsUsing(sources, [sources, folder, sourceName] {
        ComPtr<IShellItemArray> left = ItemsFromPaths(sources);
        if (left) {
            TransferItems(left.Get(), folder->Get(), sourceName, true);
        }
    });
}

// Copies or moves the active pane's selection into the other pane's folder.
void TransferSelection(bool move) {
    ComPtr<IFolderView2> folderView;
    ComPtr<IShellItemArray> selection;
    if (SUCCEEDED(ActivePane()->browser->GetCurrentView(
            IID_PPV_ARGS(folderView.Put())))) {
        folderView->GetSelection(FALSE, selection.Put());
    }
    TransferItems(
        selection.Get(), GetPaneFolder(OtherPane()).Get(),
        PidlName(GetPaneFolder(ActivePane()).Get(), SIGDN_NORMALDISPLAY), move);
}

void FocusPathBox(Pane* pane) {
    BeginPathEdit(pane);
}

////////////////////////////////////////////////////////////////////////////////
// Settings, kept in DualPane.ini next to the .exe (or in %APPDATA%\DualPane
// if that folder can't be written to)

std::wstring ExeDirectoryIniPath() {
    WCHAR path[MAX_PATH];
    DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (length == 0 || length == ARRAYSIZE(path)) {
        return L"";
    }
    PathRemoveFileSpecW(path);
    return std::wstring(path) + L"\\DualPane.ini";
}

std::wstring AppDataIniPath() {
    PWSTR appData = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr,
                                       &appData))) {
        result = std::wstring(appData) + L"\\DualPane";
        CoTaskMemFree(appData);
        CreateDirectoryW(result.c_str(), nullptr);
        result += L"\\DualPane.ini";
    }
    return result;
}

// Creates the file as UTF-16 so folder names in any language are kept.
bool EnsureUnicodeIni(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return true;
    }
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    const WCHAR bom = 0xFEFF;
    DWORD written = 0;
    WriteFile(file, &bom, sizeof(bom), &written, nullptr);
    CloseHandle(file);
    return true;
}

void ChooseIniPath() {
    std::wstring exeIni = ExeDirectoryIniPath();
    if (!exeIni.empty() &&
        GetFileAttributesW(exeIni.c_str()) != INVALID_FILE_ATTRIBUTES) {
        g.iniPath = exeIni;
        return;
    }
    std::wstring appDataIni = AppDataIniPath();
    if (!appDataIni.empty() &&
        GetFileAttributesW(appDataIni.c_str()) != INVALID_FILE_ATTRIBUTES) {
        g.iniPath = appDataIni;
        return;
    }
    g.iniPath = EnsureUnicodeIni(exeIni) ? exeIni : appDataIni;
}

int ReadIniInt(PCWSTR key, int fallback) {
    return GetPrivateProfileIntW(L"DualPane", key, fallback,
                                 g.iniPath.c_str());
}

std::wstring ReadIniString(PCWSTR key) {
    WCHAR buffer[4096] = {};
    GetPrivateProfileStringW(L"DualPane", key, L"", buffer, ARRAYSIZE(buffer),
                             g.iniPath.c_str());
    return buffer;
}

void WriteIniString(PCWSTR key, const std::wstring& value) {
    WritePrivateProfileStringW(L"DualPane", key, value.c_str(),
                               g.iniPath.c_str());
}

void WriteIniInt(PCWSTR key, int value) {
    WriteIniString(key, std::to_wstring(value));
}

void SaveSettings() {
    if (g.iniPath.empty() || !EnsureUnicodeIni(g.iniPath)) {
        return;
    }

    for (int i = 0; i < 2; i++) {
        Pidl folder = GetPaneFolder(g.panes[i]);
        std::wstring path = PidlName(folder.Get(), SIGDN_DESKTOPABSOLUTEPARSING);
        if (!path.empty()) {
            WriteIniString(i == 0 ? L"LeftFolder" : L"RightFolder", path);
        }
    }

    WriteIniInt(L"ActivePane", g.active);
    WriteIniInt(L"SplitPercent", static_cast<int>(g.ratio * 100 + 0.5));
    WriteIniInt(L"ShowNavigationPane", g.showNavigationPane ? 1 : 0);
    WriteIniInt(L"KeepBothOnConflict", g.keepBothOnConflict ? 1 : 0);
    WriteIniInt(L"FavoritesOnBar", g.favoritesOnBar ? 1 : 0);
    WriteIniInt(L"ShowPreviewLeft", g.panes[0] && g.panes[0]->showPreview);
    WriteIniInt(L"ShowPreviewRight", g.panes[1] && g.panes[1]->showPreview);
    WriteIniInt(L"AutoCheckUpdates", g.autoCheckUpdates ? 1 : 0);
    WriteIniInt(L"ClassicContextMenu", g.classicMenu ? 1 : 0);
    WriteIniInt(L"MenuButtonLabels", g.menuLabels ? 1 : 0);
    WriteIniInt(L"MenuQuickShare", g.menuQuickShare ? 1 : 0);
    WriteIniInt(L"MenuNanaZip", g.menuNanaZip ? 1 : 0);
    SaveInboxSettings();
    SaveRecentFolders();
    WriteIniInt(L"PreviewPercent", static_cast<int>(g.previewRatio * 100 + 0.5));

    WINDOWPLACEMENT wp = {sizeof(wp)};
    if (GetWindowPlacement(g.main, &wp)) {
        WriteIniInt(L"WindowLeft", wp.rcNormalPosition.left);
        WriteIniInt(L"WindowTop", wp.rcNormalPosition.top);
        WriteIniInt(L"WindowRight", wp.rcNormalPosition.right);
        WriteIniInt(L"WindowBottom", wp.rcNormalPosition.bottom);
        WriteIniInt(L"WindowMaximized", wp.showCmd == SW_SHOWMAXIMIZED ||
                                            (wp.flags & WPF_RESTORETOMAXIMIZED));
    }
}

////////////////////////////////////////////////////////////////////////////////
// Clickable path bar ("This PC > OS (C:) > Users > Downloads")
//
// Click a folder to go there, click the arrow after it to pick one of its
// subfolders, or click the empty space to type a path.

enum : int {
    kPartNone = -1,
    kPartRootChevron = -3,
    kPartOverflow = -4,
    // A crumb's name is part 2*i, the arrow after it 2*i+1.
};

int IconIndexForPidl(PCIDLIST_ABSOLUTE pidl) {
    SHFILEINFOW info = {};
    if (SHGetFileInfoW(reinterpret_cast<PCWSTR>(pidl), 0, &info, sizeof(info),
                       SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_SMALLICON)) {
        return info.iIcon;
    }
    return -1;
}

Pidl ClonePidl(PCIDLIST_ABSOLUTE pidl) {
    return Pidl(pidl ? reinterpret_cast<PIDLIST_ABSOLUTE>(ILClone(
                           reinterpret_cast<PCUIDLIST_RELATIVE>(pidl)))
                     : nullptr);
}

void LayoutCrumbs(Pane* pane) {
    RECT rc;
    GetClientRect(pane->crumbs, &rc);
    int height = rc.bottom;
    int x = S(6);

    pane->iconRect = {x, (height - g.iconSize) / 2, x + g.iconSize,
                      (height - g.iconSize) / 2 + g.iconSize};
    x += g.iconSize + S(2);
    pane->rootChevronRect = {x, 0, x + S(18), height};
    x += S(18);

    int count = static_cast<int>(pane->crumbList.size());
    int chevronWidth = S(18);
    std::vector<int> widths(count);
    HDC dc = GetDC(pane->crumbs);
    HGDIOBJ oldFont = SelectObject(dc, g.textFont);
    int total = 0;
    for (int i = 0; i < count; i++) {
        SIZE size = {};
        const std::wstring& name = pane->crumbList[i].name;
        GetTextExtentPoint32W(dc, name.c_str(), static_cast<int>(name.size()),
                              &size);
        widths[i] = size.cx + S(12);
        total += widths[i] + chevronWidth;
    }
    SelectObject(dc, oldFont);
    ReleaseDC(pane->crumbs, dc);

    // Leave some empty space to click for typing a path.
    int available = rc.right - x - S(24);
    int first = 0;
    int overflowWidth = S(24);
    if (total > available) {
        available -= overflowWidth;
        while (first < count - 1 && total > available) {
            total -= widths[first] + chevronWidth;
            first++;
        }
    }
    pane->firstVisibleCrumb = first;

    pane->overflowRect = {};
    if (first > 0) {
        pane->overflowRect = {x, 0, x + overflowWidth, height};
        x += overflowWidth;
    }
    for (int i = 0; i < count; i++) {
        Crumb& crumb = pane->crumbList[i];
        if (i < first) {
            crumb.textRect = {};
            crumb.chevronRect = {};
            continue;
        }
        int width = widths[i];
        if (x + width + chevronWidth > rc.right) {
            width = std::max(S(24), static_cast<int>(rc.right) - x -
                                        chevronWidth);
        }
        crumb.textRect = {x, 0, x + width, height};
        x += width;
        crumb.chevronRect = {x, 0, x + chevronWidth, height};
        x += chevronWidth;
    }
}

void RebuildCrumbs(Pane* pane, PCIDLIST_ABSOLUTE pidl) {
    pane->crumbList.clear();
    pane->hotPart = kPartNone;
    Pidl current = ClonePidl(pidl);
    // Walk up from the folder to the desktop; the desktop itself isn't shown.
    while (current && current.Get()->mkid.cb != 0) {
        Crumb crumb;
        crumb.pidl = ClonePidl(current.Get());
        crumb.name = PidlName(current.Get(), SIGDN_NORMALDISPLAY);
        pane->crumbList.insert(pane->crumbList.begin(), std::move(crumb));
        if (!ILRemoveLastID(reinterpret_cast<PUIDLIST_RELATIVE>(
                const_cast<PIDLIST_ABSOLUTE>(current.Get())))) {
            break;
        }
    }
    pane->folderIcon = IconIndexForPidl(pidl);
    LayoutCrumbs(pane);
    InvalidateRect(pane->crumbs, nullptr, FALSE);
}

RECT CrumbPartRect(Pane* pane, int part) {
    if (part == kPartRootChevron) {
        return pane->rootChevronRect;
    }
    if (part == kPartOverflow) {
        return pane->overflowRect;
    }
    int index = part / 2;
    if (part < 0 || index >= static_cast<int>(pane->crumbList.size())) {
        return {};
    }
    return part % 2 == 0 ? pane->crumbList[index].textRect
                         : pane->crumbList[index].chevronRect;
}

int CrumbHitTest(Pane* pane, POINT pt) {
    if (PtInRect(&pane->rootChevronRect, pt)) {
        return kPartRootChevron;
    }
    if (PtInRect(&pane->overflowRect, pt)) {
        return kPartOverflow;
    }
    for (int i = pane->firstVisibleCrumb;
         i < static_cast<int>(pane->crumbList.size()); i++) {
        if (PtInRect(&pane->crumbList[i].textRect, pt)) {
            return 2 * i;
        }
        if (PtInRect(&pane->crumbList[i].chevronRect, pt)) {
            return 2 * i + 1;
        }
    }
    return kPartNone;
}

void DrawGlyph(HDC dc, WCHAR glyph, HFONT font, RECT rc, COLORREF color) {
    WCHAR text[2] = {glyph, 0};
    HGDIOBJ old = SelectObject(dc, font);
    // When Windows redraws a single menu item, the DC starts out opaque.
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, old);
}

constexpr WCHAR kGlyphChevronRight = 0xE76C;
constexpr WCHAR kGlyphSearch = 0xE721;

void PaintCrumbs(Pane* pane, HDC dc) {
    RECT rc;
    GetClientRect(pane->crumbs, &rc);
    FillRect(dc, &rc, g.editBrush);
    SetBkMode(dc, TRANSPARENT);

    if (pane->hotPart != kPartNone) {
        RECT hot = CrumbPartRect(pane, pane->hotPart);
        InflateRect(&hot, 0, -S(2));
        HBRUSH brush = CreateSolidBrush(g.colors.hover);
        HGDIOBJ oldBrush = SelectObject(dc, brush);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, hot.left, hot.top, hot.right + 1, hot.bottom + 1, S(6),
                  S(6));
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(brush);
    }

    if (g.smallImages && pane->folderIcon >= 0) {
        ImageList_Draw(g.smallImages, pane->folderIcon, dc,
                       pane->iconRect.left, pane->iconRect.top,
                       ILD_TRANSPARENT);
    }
    DrawGlyph(dc, kGlyphChevronRight, g.smallIconFont, pane->rootChevronRect,
              g.colors.text);

    if (pane->firstVisibleCrumb > 0) {
        HGDIOBJ old = SelectObject(dc, g.textFont);
        SetTextColor(dc, g.colors.text);
        DrawTextW(dc, L"\u00AB", 1, &pane->overflowRect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, old);
    }

    HGDIOBJ oldFont = SelectObject(dc, g.textFont);
    for (int i = pane->firstVisibleCrumb;
         i < static_cast<int>(pane->crumbList.size()); i++) {
        const Crumb& crumb = pane->crumbList[i];
        SelectObject(dc, g.textFont);
        SetTextColor(dc, g.colors.text);
        RECT textRect = crumb.textRect;
        DrawTextW(dc, crumb.name.c_str(), static_cast<int>(crumb.name.size()),
                  &textRect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
        DrawGlyph(dc, kGlyphChevronRight, g.smallIconFont, crumb.chevronRect,
                  g.colors.text);
    }
    SelectObject(dc, oldFont);
}

struct MenuFolder {
    Pidl pidl;
    std::wstring name;
    int icon = -1;
};

// One item of a path bar menu. These menus are drawn by DualPane itself (see
// MeasureFolderMenuItem and DrawFolderMenuItem) so they follow its light or
// dark colors, with folder icons.
struct FolderMenuItem {
    std::wstring text;
    int icon = -1;
    bool bold = false;
    bool disabled = false;
    bool separator = false;
};

HFONT g_menuBoldFont = nullptr;

void MeasureFolderMenuItem(MEASUREITEMSTRUCT* measure) {
    auto* item = reinterpret_cast<const FolderMenuItem*>(measure->itemData);
    if (!item) {
        return;
    }
    if (item->separator) {
        measure->itemWidth = S(40);
        measure->itemHeight = S(9);
        return;
    }
    HDC dc = GetDC(g.main);
    HGDIOBJ oldFont = SelectObject(
        dc, item->bold && g_menuBoldFont ? g_menuBoldFont : g.textFont);
    SIZE size = {};
    GetTextExtentPoint32W(dc, item->text.c_str(),
                          static_cast<int>(item->text.size()), &size);
    SelectObject(dc, oldFont);
    ReleaseDC(g.main, dc);
    measure->itemWidth = S(10) + g.iconSize + S(10) + size.cx + S(24);
    measure->itemHeight =
        std::max(g.iconSize, static_cast<int>(size.cy)) + S(10);
}

void DrawFolderMenuItem(const DRAWITEMSTRUCT* draw) {
    auto* item = reinterpret_cast<const FolderMenuItem*>(draw->itemData);
    if (!item) {
        return;
    }
    HDC dc = draw->hDC;
    RECT rc = draw->rcItem;
    FillRect(dc, &rc, g.barBrush);
    if (item->separator) {
        int y = (rc.top + rc.bottom) / 2;
        RECT line = {rc.left + S(10), y, rc.right - S(10), y + std::max(1, S(1))};
        HBRUSH brush = CreateSolidBrush(g.colors.border);
        FillRect(dc, &line, brush);
        DeleteObject(brush);
        return;
    }

    bool selected = (draw->itemState & ODS_SELECTED) && !item->disabled;
    if (selected) {
        RECT hot = rc;
        InflateRect(&hot, -S(4), -S(1));
        HBRUSH brush = CreateSolidBrush(g.colors.hover);
        HGDIOBJ oldBrush = SelectObject(dc, brush);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, hot.left, hot.top, hot.right + 1, hot.bottom + 1, S(6),
                  S(6));
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(brush);
    }

    int x = rc.left + S(10);
    int height = rc.bottom - rc.top;
    if (g.smallImages && item->icon >= 0) {
        ImageList_Draw(g.smallImages, item->icon, dc, x,
                       rc.top + (height - g.iconSize) / 2, ILD_TRANSPARENT);
    }
    x += g.iconSize + S(10);

    RECT textRect = {x, rc.top, rc.right - S(8), rc.bottom};
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, item->disabled ? g.colors.subtle : g.colors.text);
    HGDIOBJ oldFont = SelectObject(
        dc, item->bold && g_menuBoldFont ? g_menuBoldFont : g.textFont);
    DrawTextW(dc, item->text.c_str(), static_cast<int>(item->text.size()),
              &textRect,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                  DT_NOPREFIX);
    SelectObject(dc, oldFont);
}

// Shows a menu of folders under a crumb, and returns the chosen one's index,
// or -1.
// With separatorAfter, a line follows that many folders.
int ShowFolderListMenu(const std::vector<MenuFolder>& folders,
                       PCIDLIST_ABSOLUTE highlight,
                       RECT anchor,
                       size_t separatorAfter = 0) {
    std::vector<FolderMenuItem> items(std::max<size_t>(folders.size(), 1));
    if (folders.empty()) {
        items[0].text = L"No folders";
        items[0].disabled = true;
    }
    for (size_t i = 0; i < folders.size(); i++) {
        items[i].text = folders[i].name;
        items[i].icon = folders[i].icon;
        items[i].bold =
            highlight && ILIsEqual(folders[i].pidl.Get(), highlight);
    }

    LOGFONTW boldFont = {};
    GetObjectW(g.textFont, sizeof(boldFont), &boldFont);
    boldFont.lfWeight = FW_BOLD;
    g_menuBoldFont = CreateFontIndirectW(&boldFont);

    HMENU menu = CreatePopupMenu();
    MENUINFO info = {sizeof(info)};
    info.fMask = MIM_BACKGROUND;
    info.hbrBack = g.barBrush;
    SetMenuInfo(menu, &info);

    // Long lists break into columns, as File Explorer's do.
    RECT work = {};
    MONITORINFO monitor = {sizeof(monitor)};
    if (GetMonitorInfoW(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST),
                        &monitor)) {
        work = monitor.rcWork;
    }
    int rowHeight = std::max(g.iconSize, g.textHeight) + S(10);
    int rowsPerColumn =
        std::max(8, static_cast<int>(work.bottom - work.top) / rowHeight - 1);

    FolderMenuItem separatorItem;
    separatorItem.separator = true;
    for (size_t i = 0; i < items.size(); i++) {
        if (separatorAfter > 0 && i == separatorAfter) {
            MENUITEMINFOW line = {sizeof(line)};
            line.fMask = MIIM_ID | MIIM_FTYPE | MIIM_DATA | MIIM_STATE;
            line.fType = MFT_OWNERDRAW;
            line.wID = 0;
            line.fState = MFS_DISABLED;
            line.dwItemData = reinterpret_cast<ULONG_PTR>(&separatorItem);
            InsertMenuItemW(menu, GetMenuItemCount(menu), TRUE, &line);
        }
        MENUITEMINFOW mii = {sizeof(mii)};
        mii.fMask = MIIM_ID | MIIM_FTYPE | MIIM_DATA | MIIM_STATE;
        mii.fType = MFT_OWNERDRAW;
        int position = GetMenuItemCount(menu);
        if (position > 0 && position % rowsPerColumn == 0) {
            mii.fType |= MFT_MENUBREAK;
        }
        mii.wID = static_cast<UINT>(i + 1);
        mii.dwItemData = reinterpret_cast<ULONG_PTR>(&items[i]);
        mii.fState = items[i].disabled ? MFS_DISABLED : 0;
        InsertMenuItemW(menu, GetMenuItemCount(menu), TRUE, &mii);
    }

    TPMPARAMS params = {sizeof(params), anchor};
    UINT command = TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_VERTICAL,
        anchor.left, anchor.bottom, g.main, &params);
    DestroyMenu(menu);
    DeleteObject(g_menuBoldFont);
    g_menuBoldFont = nullptr;
    if (command == 0 || folders.empty()) {
        return -1;
    }
    return static_cast<int>(command) - 1;
}

std::vector<MenuFolder> ListSubfolders(PCIDLIST_ABSOLUTE parent) {
    std::vector<MenuFolder> folders;
    bool isRoot = parent->mkid.cb == 0;
    ComPtr<IShellFolder> folder;
    HRESULT hr =
        isRoot ? SHGetDesktopFolder(folder.Put())
               : SHBindToObject(nullptr,
                                reinterpret_cast<PCUIDLIST_RELATIVE>(parent),
                                nullptr, IID_PPV_ARGS(folder.Put()));
    if (FAILED(hr) || !folder) {
        return folders;
    }

    ComPtr<IShellIcon> shellIcon;
    folder->QueryInterface(IID_PPV_ARGS(shellIcon.Put()));

    SHELLSTATEW state = {};
    SHGetSetSettings(&state, SSF_SHOWALLOBJECTS, FALSE);
    SHCONTF flags = SHCONTF_FOLDERS;
    if (state.fShowAllObjects) {
        flags |= SHCONTF_INCLUDEHIDDEN;
    }

    ComPtr<IEnumIDList> items;
    if (folder->EnumObjects(g.main, flags, items.Put()) != S_OK || !items) {
        return folders;
    }

    PITEMID_CHILD child = nullptr;
    while (folders.size() < 1000 && items->Next(1, &child, nullptr) == S_OK) {
        PCUITEMID_CHILD children[1] = {child};
        SFGAOF attributes = SFGAO_FOLDER | SFGAO_STREAM;
        folder->GetAttributesOf(1, children, &attributes);
        // Folders only: zip files are folders too, but listing them here
        // would be noisy.
        if ((attributes & SFGAO_FOLDER) && !(attributes & SFGAO_STREAM)) {
            MenuFolder entry;
            STRRET name;
            WCHAR buffer[MAX_PATH] = {};
            if (SUCCEEDED(folder->GetDisplayNameOf(
                    child, SHGDN_INFOLDER | SHGDN_NORMAL, &name))) {
                StrRetToBufW(&name, child, buffer, ARRAYSIZE(buffer));
            }
            entry.name = buffer;
            entry.pidl = Pidl(ILCombine(parent, child));
            if (!shellIcon ||
                shellIcon->GetIconOf(child, GIL_FORSHELL, &entry.icon) != S_OK) {
                entry.icon = IconIndexForPidl(entry.pidl.Get());
            }
            if (!entry.name.empty() && entry.pidl) {
                folders.push_back(std::move(entry));
            }
        }
        CoTaskMemFree(child);
    }

    if (isRoot) {
        // Some folders appear twice at the top level (for example Downloads,
        // once on its own and once through Home); list each name once.
        std::set<std::wstring> seen;
        std::vector<MenuFolder> unique;
        for (MenuFolder& entry : folders) {
            std::wstring lower = entry.name;
            CharLowerBuffW(lower.data(), static_cast<DWORD>(lower.size()));
            if (seen.insert(lower).second) {
                unique.push_back(std::move(entry));
            }
        }
        folders = std::move(unique);
    } else {
        // The desktop's own order (Home, This PC, Network...) is meaningful;
        // sort everything else by name, the way File Explorer does.
        std::sort(folders.begin(), folders.end(),
                  [](const MenuFolder& a, const MenuFolder& b) {
                      return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
                  });
    }
    return folders;
}

RECT ClientToScreenRect(HWND hWnd, RECT rc) {
    MapWindowPoints(hWnd, nullptr, reinterpret_cast<POINT*>(&rc), 2);
    return rc;
}

void OnCrumbClick(Pane* pane, int part) {
    if (part >= 0 && part % 2 == 0) {
        Navigate(pane, pane->crumbList[part / 2].pidl.Get());
        FocusView(pane);
        return;
    }

    std::vector<MenuFolder> folders;
    PCIDLIST_ABSOLUTE highlight = nullptr;
    size_t favoritesInMenu = 0;
    Pidl root;
    if (part == kPartOverflow) {
        // The folders that didn't fit, nearest first.
        for (int i = pane->firstVisibleCrumb - 1; i >= 0; i--) {
            MenuFolder entry;
            entry.pidl = ClonePidl(pane->crumbList[i].pidl.Get());
            entry.name = pane->crumbList[i].name;
            entry.icon = IconIndexForPidl(entry.pidl.Get());
            folders.push_back(std::move(entry));
        }
    } else {
        PCIDLIST_ABSOLUTE parent = nullptr;
        if (part == kPartRootChevron) {
            SHGetFolderLocation(nullptr, CSIDL_DESKTOP, nullptr, 0, root.Put());
            parent = root.Get();
            if (!pane->crumbList.empty()) {
                highlight = pane->crumbList[0].pidl.Get();
            }
        } else {
            int index = part / 2;
            parent = pane->crumbList[index].pidl.Get();
            if (index + 1 < static_cast<int>(pane->crumbList.size())) {
                highlight = pane->crumbList[index + 1].pidl.Get();
            }
        }
        if (!parent) {
            return;
        }
        HCURSOR oldCursor = SetCursor(LoadCursor(nullptr, IDC_WAIT));
        folders = ListSubfolders(parent);
        SetCursor(oldCursor);

        if (part == kPartRootChevron) {
            // Favorites first, then the top-level places.
            std::vector<MenuFolder> favorites;
            for (const Favorite& favorite : g_favorites) {
                if (favorite.pidl && !favorite.pair) {
                    MenuFolder entry;
                    entry.pidl = ClonePidl(favorite.pidl.Get());
                    entry.name = favorite.name;
                    entry.icon = favorite.icon;
                    favorites.push_back(std::move(entry));
                }
            }
            favoritesInMenu = favorites.size();
            if (favoritesInMenu > 0 && !folders.empty()) {
                for (MenuFolder& entry : folders) {
                    favorites.push_back(std::move(entry));
                }
                folders = std::move(favorites);
            } else {
                favoritesInMenu = 0;
            }
        }
    }

    // Keep the clicked part highlighted while its menu is open.
    pane->hotPart = part;
    InvalidateRect(pane->crumbs, nullptr, FALSE);
    UpdateWindow(pane->crumbs);
    int choice = ShowFolderListMenu(
        folders, highlight,
        ClientToScreenRect(pane->crumbs, CrumbPartRect(pane, part)),
        favoritesInMenu);
    pane->hotPart = kPartNone;
    InvalidateRect(pane->crumbs, nullptr, FALSE);

    if (choice >= 0) {
        Navigate(pane, folders[choice].pidl.Get());
        FocusView(pane);
    }
}

LRESULT CALLBACK CrumbWndProc(HWND hWnd,
                              UINT uMsg,
                              WPARAM wParam,
                              LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* pane =
        reinterpret_cast<Pane*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!pane) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }

    switch (uMsg) {
        case WM_SIZE:
            LayoutCrumbs(pane);
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            PaintCrumbs(pane, dc);
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            int part = CrumbHitTest(
                pane, {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            if (part != pane->hotPart) {
                pane->hotPart = part;
                InvalidateRect(hWnd, nullptr, FALSE);
                TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hWnd, 0};
                TrackMouseEvent(&tme);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            pane->hotPart = kPartNone;
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;

        case WM_LBUTTONDOWN: {
            SetActivePane(pane->index);
            int part = CrumbHitTest(
                pane, {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            if (part == kPartNone) {
                BeginPathEdit(pane);
            } else {
                OnCrumbClick(pane, part);
            }
            return 0;
        }
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

void BeginPathEdit(Pane* pane) {
    SetActivePane(pane->index);
    pane->editingPath = true;
    ResetPathText(pane);
    ShowWindow(pane->crumbs, SW_HIDE);
    ShowWindow(pane->path, SW_SHOW);
    SetFocus(pane->path);
    SendMessageW(pane->path, EM_SETSEL, 0, -1);
}

void EndPathEdit(Pane* pane) {
    if (!pane->editingPath) {
        return;
    }
    pane->editingPath = false;
    ShowWindow(pane->path, SW_HIDE);
    ShowWindow(pane->crumbs, SW_SHOW);
}

////////////////////////////////////////////////////////////////////////////////
// Search box: typing filters the current folder by name; Enter searches it
// and its subfolders with Windows Search.

// Hides items whose names don't contain the filter text. Windows may call it
// from a background thread while the folder is read, hence the lock.
class NameFilter : public IFolderFilter {
   public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_IFolderFilter) {
            *ppv = static_cast<IFolderFilter*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override {
        return InterlockedIncrement(&refs_);
    }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG refs = InterlockedDecrement(&refs_);
        if (refs == 0) {
            delete this;
        }
        return refs;
    }

    IFACEMETHODIMP ShouldShow(IShellFolder* folder,
                              PCIDLIST_ABSOLUTE,
                              PCUITEMID_CHILD item) override {
        std::wstring text;
        AcquireSRWLockShared(&lock_);
        text = text_;
        ReleaseSRWLockShared(&lock_);
        if (text.empty() || !folder) {
            return S_OK;
        }
        STRRET name;
        WCHAR buffer[1024];
        if (FAILED(folder->GetDisplayNameOf(item, SHGDN_INFOLDER | SHGDN_NORMAL,
                                            &name)) ||
            FAILED(StrRetToBufW(&name, item, buffer, ARRAYSIZE(buffer)))) {
            return S_OK;
        }
        return StrStrIW(buffer, text.c_str()) ? S_OK : S_FALSE;
    }

    IFACEMETHODIMP GetEnumFlags(IShellFolder*,
                                PCIDLIST_ABSOLUTE,
                                HWND*,
                                DWORD*) override {
        return S_OK;
    }

    void SetText(const std::wstring& text) {
        AcquireSRWLockExclusive(&lock_);
        text_ = text;
        ReleaseSRWLockExclusive(&lock_);
    }

   private:
    virtual ~NameFilter() = default;

    LONG refs_ = 1;
    SRWLOCK lock_ = SRWLOCK_INIT;
    std::wstring text_;
};

std::wstring GetWindowString(HWND hWnd) {
    int length = GetWindowTextLengthW(hWnd);
    std::wstring text(length, L'\0');
    if (length > 0) {
        GetWindowTextW(hWnd, text.data(), length + 1);
    }
    return text;
}

std::wstring Trimmed(std::wstring text) {
    size_t start = text.find_first_not_of(L" \t");
    size_t end = text.find_last_not_of(L" \t");
    return start == std::wstring::npos ? L"" : text.substr(start, end - start + 1);
}

void SetSearchTextSilently(Pane* pane, PCWSTR text) {
    HideSuggestions();
    pane->suppressSearchChange = true;
    SetWindowTextW(pane->search, text);
    pane->suppressSearchChange = false;
}

void UpdateSearchCue(Pane* pane, PCIDLIST_ABSOLUTE pidl) {
    std::wstring cue;
    if (pane->inSearchResults) {
        cue = L"Search again";
    } else {
        cue = std::wstring(pane->filter ? L"Filter in " : L"Search in ") +
              PidlName(pidl, SIGDN_NORMALDISPLAY);
    }
    SendMessageW(pane->search, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(cue.c_str()));
}

void ApplyFilter(Pane* pane) {
    if (!pane->filter) {
        return;  // Filtering isn't available; Enter still searches.
    }
    std::wstring text = Trimmed(GetWindowString(pane->search));
    bool active = !text.empty();
    if (!active && !pane->filterActive) {
        return;
    }
    pane->filter->SetText(text);
    pane->filterActive = active;
    Refresh(pane);
    pane->lastSelectedCount = -1;
    UpdateStatus(pane);
}

void OnPaneNavigationPending(Pane* pane) {
    if (pane->expectSearchResults) {
        return;
    }
    // Moving to another folder clears the filter, as in File Explorer.
    KillTimer(pane->hwnd, kFilterTimer);
    if (pane->filter && pane->filterActive) {
        pane->filter->SetText(L"");
        pane->filterActive = false;
    }
    if (GetWindowTextLengthW(pane->search) > 0) {
        SetSearchTextSilently(pane, L"");
    }
}

std::wstring UrlEncode(const std::wstring& text) {
    int length = WideCharToMultiByte(CP_UTF8, 0, text.c_str(),
                                     static_cast<int>(text.size()), nullptr, 0,
                                     nullptr, nullptr);
    std::string utf8(length, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        utf8.data(), length, nullptr, nullptr);
    std::wstring result;
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
            c == '~') {
            result += static_cast<WCHAR>(c);
        } else {
            WCHAR escaped[4];
            swprintf(escaped, ARRAYSIZE(escaped), L"%%%02X", c);
            result += escaped;
        }
    }
    return result;
}

void ShowSearchResults(Pane* pane,
                       PCIDLIST_ABSOLUTE where,
                       const std::wstring& query,
                       const std::wstring& title);

// The folder the pane shows, or the one it was searching.
Pidl SearchOrigin(Pane* pane) {
    return pane->inSearchResults && pane->searchOrigin
               ? ClonePidl(pane->searchOrigin.Get())
               : GetPaneFolder(pane);
}

// Searches the folder and its subfolders with Windows Search; the results
// show in the pane like a folder.
void SearchSubfolders(Pane* pane) {
    std::wstring query = Trimmed(GetWindowString(pane->search));
    if (query.empty()) {
        return;
    }
    Pidl origin = SearchOrigin(pane);
    if (!origin) {
        MessageBeep(MB_ICONWARNING);
        return;
    }
    ShowSearchResults(pane, origin.Get(), query,
                      query + L" - Search results in " +
                          PidlName(origin.Get(), SIGDN_NORMALDISPLAY));
}

// Esc in the search box: clear it, and leave search results.
void ClearSearch(Pane* pane) {
    KillTimer(pane->hwnd, kFilterTimer);
    if (GetWindowTextLengthW(pane->search) > 0) {
        SetSearchTextSilently(pane, L"");
        if (pane->filter && pane->filterActive) {
            pane->filter->SetText(L"");
            pane->filterActive = false;
            Refresh(pane);
        }
    }
    if (pane->inSearchResults && pane->searchOrigin) {
        Pidl origin = ClonePidl(pane->searchOrigin.Get());
        Navigate(pane, origin.Get());
    }
    FocusView(pane);
}

void FocusSearchBox(Pane* pane) {
    SetActivePane(pane->index);
    SetFocus(pane->search);
    SendMessageW(pane->search, EM_SETSEL, 0, -1);
}

////////////////////////////////////////////////////////////////////////////////
// Status bar: "5 items · 1 selected (1.2 MB) · 324 GB free"

std::wstring FormatBytes(ULONGLONG bytes) {
    WCHAR buffer[64];
    StrFormatByteSizeW(static_cast<LONGLONG>(bytes), buffer, ARRAYSIZE(buffer));
    return buffer;
}

void UpdateStatus(Pane* pane) {
    ComPtr<IFolderView2> folderView;
    if (!pane->browser ||
        FAILED(pane->browser->GetCurrentView(IID_PPV_ARGS(folderView.Put())))) {
        return;
    }

    int itemCount = 0;
    int selectedCount = 0;
    folderView->ItemCount(SVGIO_ALLVIEW, &itemCount);
    folderView->ItemCount(SVGIO_SELECTION, &selectedCount);

    ULONGLONG now = GetTickCount64();
    if (selectedCount != pane->lastSelectedCount ||
        now - pane->lastSizeCheckAt > 4000) {
        pane->lastSelectedCount = selectedCount;
        pane->lastSizeCheckAt = now;
        pane->selectedSizeText.clear();

        ComPtr<IShellItemArray> selection;
        DWORD count = 0;
        if (selectedCount > 0 && selectedCount <= 2000 &&
            SUCCEEDED(folderView->GetSelection(FALSE, selection.Put())) &&
            selection && SUCCEEDED(selection->GetCount(&count))) {
            // PKEY_Size
            const PROPERTYKEY sizeKey = {
                {0xB725F130, 0x47EF, 0x101A,
                 {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}},
                12};
            ULONGLONG total = 0;
            bool anyFiles = false;
            for (DWORD i = 0; i < count; i++) {
                ComPtr<IShellItem> item;
                ComPtr<IShellItem2> item2;
                SFGAOF attributes = 0;
                ULONGLONG size = 0;
                if (FAILED(selection->GetItemAt(i, item.Put())) ||
                    FAILED(item->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM,
                                               &attributes))) {
                    continue;
                }
                if ((attributes & SFGAO_FOLDER) &&
                    !(attributes & SFGAO_STREAM)) {
                    continue;  // Folder sizes would need a slow scan.
                }
                if (SUCCEEDED(item->QueryInterface(IID_PPV_ARGS(item2.Put()))) &&
                    SUCCEEDED(item2->GetUInt64(sizeKey, &size))) {
                    total += size;
                    anyFiles = true;
                }
            }
            if (anyFiles) {
                pane->selectedSizeText = FormatBytes(total);
            }
        }
    }

    // Free space changes slowly and can be slow to ask a network drive for.
    if (pane->freeSpaceCheckedAt == 0 || now - pane->freeSpaceCheckedAt > 10000) {
        pane->freeSpaceCheckedAt = now;
        pane->freeSpaceText.clear();
        Pidl folder = pane->inSearchResults && pane->searchOrigin
                          ? ClonePidl(pane->searchOrigin.Get())
                          : GetPaneFolder(pane);
        std::wstring path = PidlName(folder.Get(), SIGDN_FILESYSPATH);
        ULARGE_INTEGER freeBytes = {};
        if (!path.empty() &&
            GetDiskFreeSpaceExW(path.c_str(), &freeBytes, nullptr, nullptr)) {
            pane->freeSpaceText = FormatBytes(freeBytes.QuadPart) + L" free";
        }
    }

    const std::wstring separator = L"   \u00B7   ";
    std::wstring text = std::to_wstring(itemCount) +
                        (itemCount == 1 ? L" item" : L" items");
    if (pane->filterActive) {
        text += L" match the filter";
    }
    if (selectedCount > 0) {
        text += separator + std::to_wstring(selectedCount) + L" selected";
        if (!pane->selectedSizeText.empty()) {
            text += L" (" + pane->selectedSizeText + L")";
        }
    }
    if (!pane->freeSpaceText.empty()) {
        text += separator + pane->freeSpaceText;
    }

    if (text != pane->statusText) {
        pane->statusText = text;
        InvalidateRect(pane->hwnd, &pane->statusRect, FALSE);
    }
}

////////////////////////////////////////////////////////////////////////////////
// Favorites: pinned folders and pairs of folders in the top row's menus, a
// star button in each pane, and the top of the path bar's first menu. Saved in the [Favorites]
// section of DualPane.ini.

constexpr size_t kMaxFavorites = 100;

struct FavoritesBarState {
    int firstX = 0;  // Where the first favorite starts, after Recent
    int hot = -1;
    int pressed = -1;
    bool pressedOtherPane = false;
    POINT pressPoint = {};
    bool dragging = false;
    int dropIndex = -1;    // Where a dragged favorite (or folder) would go
    int visibleCount = 0;  // The rest are under the >> button
    RECT overflowRect = {};
    int tooltipCount = 0;
} g_bar;

Pidl ParseFavoritePath(const std::wstring& path) {
    Pidl pidl;
    if (!path.empty() &&
        FAILED(SHParseDisplayName(path.c_str(), nullptr, pidl.Put(), 0,
                                  nullptr))) {
        return Pidl();
    }
    return pidl;
}

std::wstring FavoriteFolderName(const Pidl& pidl, const std::wstring& path) {
    std::wstring name =
        pidl ? PidlName(pidl.Get(), SIGDN_NORMALDISPLAY) : std::wstring();
    return name.empty() ? PathFindFileNameW(path.c_str()) : name;
}

void ResolveFavorite(Favorite& favorite) {
    favorite.pidl = ParseFavoritePath(favorite.path);
    if (favorite.pair) {
        favorite.rightPidl = ParseFavoritePath(favorite.rightPath);
        favorite.name =
            !favorite.givenName.empty()
                ? favorite.givenName
                : FavoriteFolderName(favorite.pidl, favorite.path) + L" | " +
                      FavoriteFolderName(favorite.rightPidl,
                                         favorite.rightPath);
        return;
    }
    if (favorite.pidl) {
        std::wstring name = PidlName(favorite.pidl.Get(), SIGDN_NORMALDISPLAY);
        if (!name.empty()) {
            favorite.name = name;
        }
        favorite.icon = IconIndexForPidl(favorite.pidl.Get());
    }
    if (favorite.name.empty()) {
        favorite.name = PathFindFileNameW(favorite.path.c_str());
    }
}

void LoadFavorites() {
    g_favorites.clear();
    int count = GetPrivateProfileIntW(L"Favorites", L"Count", 0,
                                      g.iniPath.c_str());
    for (int i = 1; i <= count && g_favorites.size() < kMaxFavorites; i++) {
        WCHAR key[32];
        WCHAR buffer[4096] = {};
        Favorite favorite;
        swprintf(key, ARRAYSIZE(key), L"Folder%d", i);
        GetPrivateProfileStringW(L"Favorites", key, L"", buffer,
                                 ARRAYSIZE(buffer), g.iniPath.c_str());
        favorite.path = buffer;
        if (favorite.path.empty()) {
            continue;
        }
        swprintf(key, ARRAYSIZE(key), L"Name%d", i);
        buffer[0] = 0;
        GetPrivateProfileStringW(L"Favorites", key, L"", buffer,
                                 ARRAYSIZE(buffer), g.iniPath.c_str());
        favorite.name = buffer;
        swprintf(key, ARRAYSIZE(key), L"Right%d", i);
        buffer[0] = 0;
        GetPrivateProfileStringW(L"Favorites", key, L"", buffer,
                                 ARRAYSIZE(buffer), g.iniPath.c_str());
        favorite.rightPath = buffer;
        favorite.pair = !favorite.rightPath.empty();
        if (favorite.pair) {
            swprintf(key, ARRAYSIZE(key), L"PairName%d", i);
            buffer[0] = 0;
            GetPrivateProfileStringW(L"Favorites", key, L"", buffer,
                                     ARRAYSIZE(buffer), g.iniPath.c_str());
            favorite.givenName = buffer;
        }
        ResolveFavorite(favorite);
        g_favorites.push_back(std::move(favorite));
    }
}

void SaveFavorites() {
    if (g.iniPath.empty() || !EnsureUnicodeIni(g.iniPath)) {
        return;
    }
    WritePrivateProfileStringW(L"Favorites", nullptr, nullptr,
                               g.iniPath.c_str());
    WritePrivateProfileStringW(
        L"Favorites", L"Count",
        std::to_wstring(g_favorites.size()).c_str(), g.iniPath.c_str());
    for (size_t i = 0; i < g_favorites.size(); i++) {
        WCHAR key[32];
        swprintf(key, ARRAYSIZE(key), L"Folder%zu", i + 1);
        WritePrivateProfileStringW(L"Favorites", key,
                                   g_favorites[i].path.c_str(),
                                   g.iniPath.c_str());
        // The name is kept for when the folder can't be found.
        swprintf(key, ARRAYSIZE(key), L"Name%zu", i + 1);
        WritePrivateProfileStringW(L"Favorites", key,
                                   g_favorites[i].name.c_str(),
                                   g.iniPath.c_str());
        if (g_favorites[i].pair) {
            swprintf(key, ARRAYSIZE(key), L"Right%zu", i + 1);
            WritePrivateProfileStringW(L"Favorites", key,
                                       g_favorites[i].rightPath.c_str(),
                                       g.iniPath.c_str());
            swprintf(key, ARRAYSIZE(key), L"PairName%zu", i + 1);
            WritePrivateProfileStringW(L"Favorites", key,
                                       g_favorites[i].givenName.c_str(),
                                       g.iniPath.c_str());
        }
    }
}

bool IsSavedFolder(const Pidl& saved,
                   const std::wstring& savedPath,
                   PCIDLIST_ABSOLUTE pidl) {
    std::wstring path = PidlName(pidl, SIGDN_DESKTOPABSOLUTEPARSING);
    return (saved && ILIsEqual(saved.Get(), pidl)) ||
           (!path.empty() && _wcsicmp(savedPath.c_str(), path.c_str()) == 0);
}

int FindFavorite(PCIDLIST_ABSOLUTE pidl) {
    for (size_t i = 0; pidl && i < g_favorites.size(); i++) {
        if (!g_favorites[i].pair &&
            IsSavedFolder(g_favorites[i].pidl, g_favorites[i].path, pidl)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int FindPair(PCIDLIST_ABSOLUTE left, PCIDLIST_ABSOLUTE right) {
    for (size_t i = 0; left && right && i < g_favorites.size(); i++) {
        const Favorite& favorite = g_favorites[i];
        if (favorite.pair &&
            IsSavedFolder(favorite.pidl, favorite.path, left) &&
            IsSavedFolder(favorite.rightPidl, favorite.rightPath, right)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void LayoutFavoritesBar();

void OnFavoritesChanged() {
    SaveFavorites();
    LayoutFavoritesBar();
    InvalidateRect(g.favoritesBar, nullptr, FALSE);
    for (Pane* pane : g.panes) {
        if (pane) {
            UpdateFavoriteButton(pane);
        }
    }
    UpdatePairButton();
}

bool CanBeFavorite(PCIDLIST_ABSOLUTE pidl) {
    // Search results and similar views can't be saved as a folder.
    std::wstring path = PidlName(pidl, SIGDN_DESKTOPABSOLUTEPARSING);
    return !path.empty() && _wcsnicmp(path.c_str(), L"search-ms:", 10) != 0;
}

// Adds a folder at the given position (or the end), unless it's already
// there.
bool AddFavorite(PCIDLIST_ABSOLUTE pidl, int position = -1) {
    if (!pidl || !CanBeFavorite(pidl) || FindFavorite(pidl) >= 0 ||
        g_favorites.size() >= kMaxFavorites) {
        return false;
    }
    Favorite favorite;
    favorite.path = PidlName(pidl, SIGDN_DESKTOPABSOLUTEPARSING);
    ResolveFavorite(favorite);
    if (!favorite.pidl) {
        favorite.pidl = ClonePidl(pidl);
    }
    if (position < 0 || position > static_cast<int>(g_favorites.size())) {
        position = static_cast<int>(g_favorites.size());
    }
    g_favorites.insert(g_favorites.begin() + position, std::move(favorite));
    return true;
}

void ToggleFavorite(Pane* pane) {
    Pidl folder = GetPaneFolder(pane);
    if (!folder || !CanBeFavorite(folder.Get())) {
        MessageBeep(MB_ICONINFORMATION);
        return;
    }
    int index = FindFavorite(folder.Get());
    if (index >= 0) {
        g_favorites.erase(g_favorites.begin() + index);
    } else if (!AddFavorite(folder.Get())) {
        MessageBeep(MB_ICONINFORMATION);
        return;
    }
    OnFavoritesChanged();
}

// Points a pair at the folders that are open now.
bool SetPairFolders(Favorite& favorite) {
    Pidl folders[2];
    for (int i = 0; i < 2; i++) {
        folders[i] = GetPaneFolder(g.panes[i]);
        if (!folders[i] || !CanBeFavorite(folders[i].Get())) {
            return false;
        }
    }
    favorite.pair = true;
    favorite.path = PidlName(folders[0].Get(), SIGDN_DESKTOPABSOLUTEPARSING);
    favorite.rightPath =
        PidlName(folders[1].Get(), SIGDN_DESKTOPABSOLUTEPARSING);
    ResolveFavorite(favorite);
    return true;
}

// The pair of folders that's open now, or -1 if it isn't saved. `possible`
// tells whether it could be.
int FindOpenPair(bool* possible = nullptr) {
    Pidl left, right;
    if (g.panes[0] && g.panes[1]) {
        left = GetPaneFolder(g.panes[0]);
        right = GetPaneFolder(g.panes[1]);
    }
    if (possible) {
        *possible = left && right && CanBeFavorite(left.Get()) &&
                    CanBeFavorite(right.Get());
    }
    return FindPair(left.Get(), right.Get());
}

// Saves the open pair, or removes it if it's saved already.
void TogglePair() {
    int index = FindOpenPair();
    if (index >= 0) {
        g_favorites.erase(g_favorites.begin() + index);
    } else {
        Favorite favorite;
        if (g_favorites.size() >= kMaxFavorites || !SetPairFolders(favorite)) {
            MessageBeep(MB_ICONINFORMATION);
            return;
        }
        g_favorites.push_back(std::move(favorite));
    }
    OnFavoritesChanged();
}

// The icon takes the accent color while a saved pair is open.
void UpdatePairButton() {
    if (!g.pairButton) {
        return;
    }
    bool saved = FindOpenPair() >= 0;
    if (saved == (GetPropW(g.pairButton, L"accent") != nullptr)) {
        return;
    }
    if (saved) {
        SetPropW(g.pairButton, L"accent", reinterpret_cast<HANDLE>(1));
    } else {
        RemovePropW(g.pairButton, L"accent");
    }
    InvalidateRect(g.pairButton, nullptr, FALSE);
}

void UpdateFavoriteButton(Pane* pane) {
    if (!pane->star) {
        return;
    }
    Pidl folder = GetPaneFolder(pane);
    bool isFavorite = folder && FindFavorite(folder.Get()) >= 0;
    SetPropW(pane->star, L"glyph",
             reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(
                 isFavorite ? kGlyphStarFilled : kGlyphStar)));
    if (isFavorite) {
        SetPropW(pane->star, L"accent", reinterpret_cast<HANDLE>(1));
    } else {
        RemovePropW(pane->star, L"accent");
    }
    EnableWindow(pane->star, folder && CanBeFavorite(folder.Get()));

    TTTOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.hwnd = pane->hwnd;
    ti.uId = reinterpret_cast<UINT_PTR>(pane->star);
    ti.lpszText = const_cast<PWSTR>(isFavorite
                                        ? L"Remove from favorites (Ctrl+D)"
                                        : L"Add to favorites (Ctrl+D)");
    SendMessageW(g.tooltip, TTM_UPDATETIPTEXTW, 0,
                 reinterpret_cast<LPARAM>(&ti));
    InvalidateRect(pane->star, nullptr, FALSE);
}

// Opens a pair: each folder in its own pane. If only one can be found, that
// one still opens.
void OpenPair(Favorite& favorite) {
    if (!favorite.Found()) {
        ResolveFavorite(favorite);
        LayoutFavoritesBar();
        InvalidateRect(g.favoritesBar, nullptr, FALSE);
    }
    Navigate(g.panes[0], favorite.pidl.Get());
    Navigate(g.panes[1], favorite.rightPidl.Get());
    if (!favorite.Found()) {
        std::wstring message = L"Can't be found right now:";
        if (!favorite.pidl) {
            message += L"\n" + favorite.path;
        }
        if (!favorite.rightPidl) {
            message += L"\n" + favorite.rightPath;
        }
        message += L"\n\nIf it's on a drive that isn't connected, connect it "
                   L"and try again.";
        MessageBoxW(g.main, message.c_str(), kAppName, MB_ICONINFORMATION);
    }
    FocusView(ActivePane());
}

// Opens a favorite in a pane. A folder that couldn't be found before (an
// unplugged drive, say) is looked for again first.
void OpenFavorite(int index, Pane* pane) {
    if (index < 0 || index >= static_cast<int>(g_favorites.size())) {
        return;
    }
    Favorite& favorite = g_favorites[index];
    if (favorite.pair) {
        OpenPair(favorite);
        return;
    }
    if (!favorite.pidl) {
        ResolveFavorite(favorite);
        InvalidateRect(g.favoritesBar, nullptr, FALSE);
    }
    if (!favorite.pidl) {
        std::wstring message = L"\"" + favorite.name +
                               L"\" can't be found right now:\n" +
                               favorite.path +
                               L"\n\nIf it's on a drive that isn't connected, "
                               L"connect it and try again.";
        MessageBoxW(g.main, message.c_str(), kAppName, MB_ICONINFORMATION);
        return;
    }
    SetActivePane(pane->index);
    Navigate(pane, favorite.pidl.Get());
    FocusView(pane);
}

int FavoriteChipWidth(HDC dc, const Favorite& favorite) {
    SIZE size = {};
    GetTextExtentPoint32W(dc, favorite.name.c_str(),
                          static_cast<int>(favorite.name.size()), &size);
    int text = std::min(static_cast<int>(size.cx), S(favorite.pair ? 280 : 200));
    return S(8) + g.iconSize + S(6) + text + S(10);
}

int FavoriteChipsWidth(std::vector<int>* widths = nullptr) {
    HDC dc = GetDC(g.favoritesBar);
    HGDIOBJ oldFont = SelectObject(dc, g.textFont);
    int total = 0;
    for (const Favorite& favorite : g_favorites) {
        int width = FavoriteChipWidth(dc, favorite);
        total += width + S(4);
        if (widths) {
            widths->push_back(width);
        }
    }
    SelectObject(dc, oldFont);
    ReleaseDC(g.favoritesBar, dc);
    return total;
}

void CreateHeaderButtons() {
    if (g.recentButton || !g.favoritesBar) {
        return;
    }
    g.recentButton = CreateButton(
        g.favoritesBar, ID_RECENT, kGlyphHistory, L"Recent",
        L"Files changed or added in the past week (Ctrl+click: other pane)");
    g.favoritesButton = CreateButton(
        g.favoritesBar, ID_FAVORITES_MENU, kGlyphStarFilled, L"Favorites",
        L"Your favorite folders. Drag a folder here to add it");
    g.pairButton = CreateButton(
        g.favoritesBar, ID_PAIR, kGlyphPair, L"Pairs",
        L"Two folders saved together, to open both with one click");
    SetPropW(g.favoritesButton, L"accent", reinterpret_cast<HANDLE>(1));
    for (HWND button : {g.favoritesButton, g.pairButton}) {
        SetPropW(button, L"dropdown", reinterpret_cast<HANDLE>(1));
    }
    UpdatePairButton();  // The panes may have opened their folders already
}

void LayoutFavoritesBar() {
    if (!g.favoritesBar) {
        return;
    }
    CreateHeaderButtons();
    RECT rc;
    GetClientRect(g.favoritesBar, &rc);
    int chipHeight = S(28);
    int top = (rc.bottom - chipHeight) / 2;
    int overflowWidth = S(32);

    int x = S(8);
    for (HWND button : {g.recentButton, g.favoritesButton, g.pairButton}) {
        int width = LabelButtonWidth(button);
        SetWindowPos(button, nullptr, x, top, width, chipHeight,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        x += width + S(4);
    }
    // Then a thin line and the favorites, if they're wanted here too.
    x += S(10);
    std::vector<int> widths;
    int total = 0;
    if (g.favoritesOnBar) {
        total = FavoriteChipsWidth(&widths);
    }
    g_bar.firstX = x;

    int available = rc.right - S(8);
    int limit = total > available - x ? available - overflowWidth : available;
    g_bar.visibleCount = 0;
    for (size_t i = 0; i < g_favorites.size(); i++) {
        if (i >= widths.size() || x + widths[i] > limit) {
            for (size_t j = i; j < g_favorites.size(); j++) {
                g_favorites[j].rect = {};
            }
            break;
        }
        g_favorites[i].rect = {x, top, x + widths[i], top + chipHeight};
        x += widths[i] + S(4);
        g_bar.visibleCount++;
    }
    g_bar.overflowRect = {};
    if (g.favoritesOnBar &&
        g_bar.visibleCount < static_cast<int>(g_favorites.size())) {
        g_bar.overflowRect = {rc.right - S(4) - overflowWidth, top,
                              rc.right - S(4), top + chipHeight};
    }

    // One tooltip for each visible favorite, showing where it is.
    for (int i = 0; i < g_bar.tooltipCount; i++) {
        TTTOOLINFOW ti = {};
        ti.cbSize = sizeof(ti);
        ti.hwnd = g.favoritesBar;
        ti.uId = static_cast<UINT_PTR>(i + 1);
        SendMessageW(g.tooltip, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    }
    g_bar.tooltipCount = g_bar.visibleCount;
    for (int i = 0; i < g_bar.visibleCount; i++) {
        const Favorite& favorite = g_favorites[i];
        auto describe = [](const Pidl& pidl, const std::wstring& path) {
            return pidl ? PidlName(pidl.Get(), SIGDN_DESKTOPABSOLUTEEDITING)
                        : path + L" (not found)";
        };
        std::wstring tip = describe(favorite.pidl, favorite.path);
        if (favorite.pair) {
            tip += L"  |  " + describe(favorite.rightPidl, favorite.rightPath);
        }
        TTTOOLINFOW ti = {};
        ti.cbSize = sizeof(ti);
        ti.uFlags = TTF_SUBCLASS;
        ti.hwnd = g.favoritesBar;
        ti.uId = static_cast<UINT_PTR>(i + 1);
        ti.rect = favorite.rect;
        ti.lpszText = const_cast<PWSTR>(tip.c_str());
        SendMessageW(g.tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    }
}

void FillRoundRect(HDC dc, RECT rc, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    HGDIOBJ oldBrush = SelectObject(dc, brush);
    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, rc.left, rc.top, rc.right + 1, rc.bottom + 1, S(8), S(8));
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(brush);
}

// The x position of the gap before favorite `index` (or after the last).
int FavoriteGapX(int index) {
    if (g_bar.visibleCount == 0) {
        return g_bar.firstX - S(2);
    }
    if (index < g_bar.visibleCount) {
        return g_favorites[index].rect.left - S(2);
    }
    return g_favorites[g_bar.visibleCount - 1].rect.right + S(2);
}

int FavoriteDropIndexAt(int x) {
    if (!g.favoritesOnBar) {
        return static_cast<int>(g_favorites.size());
    }
    for (int i = 0; i < g_bar.visibleCount; i++) {
        const RECT& rc = g_favorites[i].rect;
        if (x < (rc.left + rc.right) / 2) {
            return i;
        }
    }
    return g_bar.visibleCount;
}

int FavoriteAt(POINT pt) {
    for (int i = 0; i < g_bar.visibleCount; i++) {
        if (PtInRect(&g_favorites[i].rect, pt)) {
            return i;
        }
    }
    if (PtInRect(&g_bar.overflowRect, pt)) {
        return -2;
    }
    return -1;
}

void PaintFavoritesBar(HDC dc) {
    RECT rc;
    GetClientRect(g.favoritesBar, &rc);
    FillRect(dc, &rc, g.barBrush);
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(dc, g.textFont);

    // A thin line between the buttons and the favorites.
    if (g.favoritesOnBar && g_bar.firstX > 0) {
        RECT line = {g_bar.firstX - S(8), rc.top + S(9),
                     g_bar.firstX - S(8) + std::max(1, S(1)), rc.bottom - S(9)};
        HBRUSH brush = CreateSolidBrush(g.colors.border);
        FillRect(dc, &line, brush);
        DeleteObject(brush);
    }

    if (g.favoritesOnBar && g_favorites.empty()) {
        RECT hint = rc;
        hint.left = g_bar.firstX + S(6);
        SetTextColor(dc, g.colors.subtle);
        PCWSTR text =
            L"No favorites yet. Click the star in a pane (Ctrl+D), drag a "
            L"folder here, or save the two open folders as a pair.";
        DrawTextW(dc, text, -1, &hint,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
    }

    for (int i = 0; i < g_bar.visibleCount; i++) {
        const Favorite& favorite = g_favorites[i];
        RECT chip = favorite.rect;
        if (i == g_bar.hot || (i == g_bar.pressed && g_bar.dragging)) {
            FillRoundRect(dc, chip,
                          i == g_bar.pressed ? g.colors.pressed
                                             : g.colors.hover);
        }
        int x = chip.left + S(8);
        int height = chip.bottom - chip.top;
        if (favorite.pair) {
            RECT icon = {x, chip.top, x + g.iconSize, chip.bottom};
            DrawGlyph(dc, kGlyphPair, g.smallIconFont, icon,
                      favorite.Found() ? g.colors.accent : g.colors.subtle);
        } else if (g.smallImages && favorite.icon >= 0) {
            ImageList_Draw(g.smallImages, favorite.icon, dc, x,
                           chip.top + (height - g.iconSize) / 2,
                           favorite.pidl ? ILD_TRANSPARENT : ILD_BLEND50);
        }
        RECT text = {x + g.iconSize + S(6), chip.top, chip.right - S(10),
                     chip.bottom};
        SetTextColor(dc, favorite.Found() ? g.colors.text : g.colors.subtle);
        DrawTextW(dc, favorite.name.c_str(),
                  static_cast<int>(favorite.name.size()), &text,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
    }

    if (!IsRectEmpty(&g_bar.overflowRect)) {
        if (g_bar.hot == -2) {
            FillRoundRect(dc, g_bar.overflowRect, g.colors.hover);
        }
        SetTextColor(dc, g.colors.text);
        DrawTextW(dc, L"\u00BB", 1, &g_bar.overflowRect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    if (g_bar.dropIndex >= 0) {
        // Where the favorite (or the dragged folder) will go.
        int x = FavoriteGapX(g_bar.dropIndex);
        RECT marker = {x - std::max(1, S(1)), S(6), x + std::max(1, S(1)),
                       rc.bottom - S(6)};
        HBRUSH accent = CreateSolidBrush(g.colors.accent);
        FillRect(dc, &marker, accent);
        DeleteObject(accent);
    }
    SelectObject(dc, oldFont);
}

void ShowFavoritesOverflow() {
    std::vector<MenuFolder> folders;
    std::vector<int> indexes;
    for (size_t i = g_bar.visibleCount; i < g_favorites.size(); i++) {
        MenuFolder entry;
        entry.pidl = ClonePidl(g_favorites[i].pidl.Get());
        entry.name = g_favorites[i].name;
        entry.icon = g_favorites[i].icon;
        folders.push_back(std::move(entry));
        indexes.push_back(static_cast<int>(i));
    }
    int choice = ShowFolderListMenu(
        folders, nullptr, ClientToScreenRect(g.favoritesBar, g_bar.overflowRect));
    if (choice >= 0) {
        OpenFavorite(indexes[choice], ActivePane());
    }
}

// Returns whether the favorites changed. `fromMenu`: for an item of the
// Favorites or Pairs menu, which has only its own kind.
bool ShowFavoriteContextMenu(int index,
                             POINT screenPoint,
                             bool fromMenu = false) {
    enum : UINT {
        kOpen = 1,
        kOpenLeft,
        kOpenRight,
        kMoveLeft,
        kMoveRight,
        kRemove,
        kAddCurrent,
        kHideBar,
        kRename,
        kUseOpen,
    };
    // The favorite to swap places with.
    auto neighbor = [&](int step) {
        int other = index + step;
        while (fromMenu && other >= 0 &&
               other < static_cast<int>(g_favorites.size()) &&
               g_favorites[other].pair != g_favorites[index].pair) {
            other += step;
        }
        return other >= 0 && other < static_cast<int>(g_favorites.size())
                   ? other
                   : -1;
    };
    HMENU menu = CreatePopupMenu();
    if (index >= 0) {
        bool pair = g_favorites[index].pair;
        if (pair) {
            bool possible = false;
            bool saved = FindOpenPair(&possible) >= 0;
            AppendMenuW(menu, MF_STRING, kOpen, L"Open both folders");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, kRename, L"Rename...");
            AppendMenuW(menu,
                        MF_STRING | (possible && !saved ? 0 : MF_GRAYED),
                        kUseOpen, L"Change to the folders open now");
        } else {
            AppendMenuW(menu, MF_STRING, kOpenLeft, L"Open in left pane");
            AppendMenuW(menu, MF_STRING, kOpenRight, L"Open in right pane");
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (neighbor(-1) < 0 ? MF_GRAYED : 0),
                    kMoveLeft, fromMenu ? L"Move up" : L"Move left");
        AppendMenuW(menu, MF_STRING | (neighbor(1) < 0 ? MF_GRAYED : 0),
                    kMoveRight, fromMenu ? L"Move down" : L"Move right");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kRemove,
                    pair ? L"Remove this pair" : L"Remove from favorites");
    } else {
        Pidl folder = GetPaneFolder(ActivePane());
        bool canAdd = folder && CanBeFavorite(folder.Get()) &&
                      FindFavorite(folder.Get()) < 0;
        std::wstring add = L"Add \"" +
                           PidlName(folder.Get(), SIGDN_NORMALDISPLAY) +
                           L"\"\tCtrl+D";
        AppendMenuW(menu, MF_STRING | (canAdd ? 0 : MF_GRAYED), kAddCurrent,
                    add.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu,
                    MF_STRING | (g.favoritesOnBar ? MF_CHECKED : 0), kHideBar,
                    L"Show favorites on the bar");
    }
    UINT command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                    screenPoint.x, screenPoint.y, g.main,
                                    nullptr);
    DestroyMenu(menu);

    switch (command) {
        case kOpen:
            OpenFavorite(index, ActivePane());
            break;
        case kRename: {
            std::wstring name = g_favorites[index].name;
            if (AskName(L"Rename this pair",
                        L"Leave it empty to use the names of the folders.",
                        name)) {
                Favorite& favorite = g_favorites[index];
                if (name != favorite.name || !favorite.givenName.empty()) {
                    favorite.givenName = name;
                }
                ResolveFavorite(favorite);
                OnFavoritesChanged();
            }
            break;
        }
        case kUseOpen:
            if (SetPairFolders(g_favorites[index])) {
                OnFavoritesChanged();
            }
            break;
        case kOpenLeft:
        case kOpenRight:
            OpenFavorite(index, g.panes[command == kOpenLeft ? 0 : 1]);
            break;
        case kMoveLeft:
        case kMoveRight: {
            int other = neighbor(command == kMoveLeft ? -1 : 1);
            std::swap(g_favorites[index], g_favorites[other]);
            OnFavoritesChanged();
            break;
        }
        case kRemove:
            g_favorites.erase(g_favorites.begin() + index);
            OnFavoritesChanged();
            break;
        case kAddCurrent:
            ToggleFavorite(ActivePane());
            break;
        case kHideBar:
            RunCommand(IDM_FAVORITES_BAR);
            break;
    }
    return command == kRename || command == kUseOpen ||
           command == kMoveLeft || command == kMoveRight ||
           command == kRemove;
}

// Accepts folders dragged from a pane (or File Explorer) to add them as
// favorites. Nothing is copied or moved.
class FavoritesDropTarget final : public IDropTarget {
   public:
    FavoritesDropTarget() {
        CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(helper_.Put()));
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG refs = --refs_;
        if (refs == 0) {
            delete this;
        }
        return refs;
    }

    IFACEMETHODIMP DragEnter(IDataObject* data,
                             DWORD,
                             POINTL pt,
                             DWORD* effect) override {
        folders_.clear();
        ComPtr<IShellItemArray> items;
        DWORD count = 0;
        if (SUCCEEDED(SHCreateShellItemArrayFromDataObject(
                data, IID_PPV_ARGS(items.Put()))) &&
            SUCCEEDED(items->GetCount(&count))) {
            for (DWORD i = 0; i < count; i++) {
                ComPtr<IShellItem> item;
                SFGAOF attributes = 0;
                if (FAILED(items->GetItemAt(i, item.Put())) ||
                    FAILED(item->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM,
                                               &attributes)) ||
                    !(attributes & SFGAO_FOLDER) ||
                    (attributes & SFGAO_STREAM)) {
                    continue;
                }
                Pidl pidl;
                if (SUCCEEDED(SHGetIDListFromObject(item.Get(), pidl.Put()))) {
                    folders_.push_back(std::move(pidl));
                }
            }
        }
        if (helper_) {
            POINT point = {pt.x, pt.y};
            helper_->DragEnter(g.favoritesBar, data, &point, Effect(*effect));
        }
        return DragOver(0, pt, effect);
    }

    IFACEMETHODIMP DragOver(DWORD, POINTL pt, DWORD* effect) override {
        *effect = Effect(*effect);
        POINT point = {pt.x, pt.y};
        if (helper_) {
            helper_->DragOver(&point, *effect);
        }
        ScreenToClient(g.favoritesBar, &point);
        int drop = *effect ? FavoriteDropIndexAt(point.x) : -1;
        if (drop != g_bar.dropIndex) {
            g_bar.dropIndex = drop;
            InvalidateRect(g.favoritesBar, nullptr, FALSE);
        }
        return S_OK;
    }

    IFACEMETHODIMP DragLeave() override {
        if (helper_) {
            helper_->DragLeave();
        }
        EndDrag();
        return S_OK;
    }

    IFACEMETHODIMP Drop(IDataObject* data,
                        DWORD,
                        POINTL pt,
                        DWORD* effect) override {
        *effect = Effect(*effect);
        if (helper_) {
            POINT point = {pt.x, pt.y};
            helper_->Drop(data, &point, *effect);
        }
        int position = g_bar.dropIndex;
        bool added = false;
        for (Pidl& folder : folders_) {
            if (AddFavorite(folder.Get(), position)) {
                added = true;
                if (position >= 0) {
                    position++;
                }
            }
        }
        EndDrag();
        if (added) {
            OnFavoritesChanged();
        }
        return S_OK;
    }

   private:
    // A link, never a move: dropping here mustn't change the folder.
    DWORD Effect(DWORD allowed) const {
        if (folders_.empty()) {
            return DROPEFFECT_NONE;
        }
        if (allowed & DROPEFFECT_LINK) {
            return DROPEFFECT_LINK;
        }
        return allowed & DROPEFFECT_COPY;
    }

    void EndDrag() {
        folders_.clear();
        g_bar.dropIndex = -1;
        InvalidateRect(g.favoritesBar, nullptr, FALSE);
    }

    ULONG refs_ = 1;
    ComPtr<IDropTargetHelper> helper_;
    std::vector<Pidl> folders_;
};

LRESULT CALLBACK FavoritesWndProc(HWND hWnd,
                                  UINT uMsg,
                                  WPARAM wParam,
                                  LPARAM lParam) {
    switch (uMsg) {
        case WM_CREATE: {
            auto* target = new FavoritesDropTarget();
            RegisterDragDrop(hWnd, target);
            target->Release();
            return 0;
        }

        case WM_DESTROY:
            RevokeDragDrop(hWnd);
            return 0;

        case WM_DRAWITEM:
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;

        case WM_COMMAND:
            if (LOWORD(wParam) == ID_RECENT && HIWORD(wParam) == BN_CLICKED) {
                ShowRecentFiles(IsKeyDown(VK_CONTROL) ? OtherPane()
                                                      : ActivePane());
                return 0;
            }
            if (LOWORD(wParam) == ID_PAIR && HIWORD(wParam) == BN_CLICKED) {
                ShowSavedFoldersMenu(g.pairButton, true);
                return 0;
            }
            if (LOWORD(wParam) == ID_FAVORITES_MENU &&
                HIWORD(wParam) == BN_CLICKED) {
                ShowSavedFoldersMenu(g.favoritesButton, false);
                return 0;
            }
            break;

        case WM_SIZE:
            LayoutFavoritesBar();
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            PaintFavoritesBar(dc);
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (GetCapture() == hWnd && g_bar.pressed >= 0) {
                // Dragging a favorite to a new place on the bar.
                if (!g_bar.dragging &&
                    (abs(pt.x - g_bar.pressPoint.x) >
                         GetSystemMetrics(SM_CXDRAG) ||
                     abs(pt.y - g_bar.pressPoint.y) >
                         GetSystemMetrics(SM_CYDRAG))) {
                    g_bar.dragging = true;
                }
                if (g_bar.dragging) {
                    int drop = FavoriteDropIndexAt(pt.x);
                    if (drop != g_bar.dropIndex) {
                        g_bar.dropIndex = drop;
                        InvalidateRect(hWnd, nullptr, FALSE);
                    }
                }
                return 0;
            }
            int hot = FavoriteAt(pt);
            if (hot != g_bar.hot) {
                g_bar.hot = hot;
                InvalidateRect(hWnd, nullptr, FALSE);
                TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hWnd, 0};
                TrackMouseEvent(&tme);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            g_bar.hot = -1;
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;

        case WM_LBUTTONDOWN:
        case WM_MBUTTONDOWN: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            int index = FavoriteAt(pt);
            if (index == -2) {
                ShowFavoritesOverflow();
                return 0;
            }
            if (index >= 0) {
                g_bar.pressed = index;
                g_bar.pressPoint = pt;
                g_bar.dragging = false;
                g_bar.pressedOtherPane =
                    uMsg == WM_MBUTTONDOWN || (wParam & MK_CONTROL);
                SetCapture(hWnd);
            }
            return 0;
        }

        case WM_LBUTTONUP:
        case WM_MBUTTONUP: {
            if (GetCapture() != hWnd) {
                return 0;
            }
            int pressed = g_bar.pressed;
            bool dragging = g_bar.dragging;
            int drop = g_bar.dropIndex;
            bool otherPane = g_bar.pressedOtherPane;
            ReleaseCapture();  // Resets the state (WM_CAPTURECHANGED)
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (pressed < 0) {
                return 0;
            }
            if (dragging) {
                if (drop >= 0 && drop != pressed && drop != pressed + 1) {
                    Favorite moving = std::move(g_favorites[pressed]);
                    g_favorites.erase(g_favorites.begin() + pressed);
                    if (drop > pressed) {
                        drop--;
                    }
                    g_favorites.insert(g_favorites.begin() + drop,
                                       std::move(moving));
                    OnFavoritesChanged();
                }
            } else if (FavoriteAt(pt) == pressed) {
                OpenFavorite(pressed, otherPane ? OtherPane() : ActivePane());
            }
            return 0;
        }

        case WM_CAPTURECHANGED:
            g_bar.pressed = -1;
            g_bar.dragging = false;
            g_bar.dropIndex = -1;
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;

        case WM_RBUTTONUP: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            int index = FavoriteAt(pt);
            ClientToScreen(hWnd, &pt);
            ShowFavoriteContextMenu(index >= 0 ? index : -1, pt);
            return 0;
        }
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// Windows' dark theme leaves the text of column headings black, so DualPane
// draws them.
LRESULT CALLBACK ListHeadingProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                                 LPARAM lParam, UINT_PTR id, DWORD_PTR) {
    if (uMsg == WM_NOTIFY) {
        auto* header = reinterpret_cast<NMHDR*>(lParam);
        if (header->code == NM_CUSTOMDRAW &&
            header->hwndFrom == ListView_GetHeader(hWnd)) {
            auto* draw = reinterpret_cast<NMCUSTOMDRAW*>(lParam);
            if (draw->dwDrawStage == CDDS_PREPAINT) {
                return CDRF_NOTIFYITEMDRAW;
            }
            if (draw->dwDrawStage == CDDS_ITEMPREPAINT) {
                WCHAR text[128] = {};
                HDITEMW item = {};
                item.mask = HDI_TEXT | HDI_FORMAT;
                item.pszText = text;
                item.cchTextMax = ARRAYSIZE(text);
                Header_GetItem(header->hwndFrom,
                               static_cast<int>(draw->dwItemSpec), &item);
                RECT rc = draw->rc;
                FillRect(draw->hdc, &rc, g.barBrush);
                RECT line = {rc.right - 1, rc.top, rc.right, rc.bottom};
                HBRUSH border = CreateSolidBrush(g.colors.border);
                FillRect(draw->hdc, &line, border);
                DeleteObject(border);
                InflateRect(&rc, -S(6), 0);
                SetBkMode(draw->hdc, TRANSPARENT);
                SetTextColor(draw->hdc, g.colors.text);
                DrawTextW(draw->hdc, text, -1, &rc,
                          ((item.fmt & HDF_JUSTIFYMASK) == HDF_RIGHT
                               ? DT_RIGHT
                               : DT_LEFT) |
                              DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                              DT_NOPREFIX);
                return CDRF_SKIPDEFAULT;
            }
        }
    } else if (uMsg == WM_NCDESTROY) {
        RemoveWindowSubclass(hWnd, ListHeadingProc, id);
    }
    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

// Gives a list in a dialog DualPane's colors.
void StyleList(HWND list) {
    if (g.dark) {
        SetWindowTheme(list, L"DarkMode_Explorer", nullptr);
        SetWindowTheme(ListView_GetHeader(list), L"DarkMode_ItemsView",
                       nullptr);
        SetWindowSubclass(list, ListHeadingProc, 1, 0);
    } else {
        SetWindowTheme(list, L"Explorer", nullptr);
    }
    ListView_SetBkColor(list, g.colors.editBackground);
    ListView_SetTextBkColor(list, g.colors.editBackground);
    ListView_SetTextColor(list, g.colors.text);
}

////////////////////////////////////////////////////////////////////////////////
// Sync: copies what's new or different from one pane's folder to the other's.
// It only ever adds: nothing in the destination is replaced or deleted. A file
// whose name is taken by a different file is copied with a number added, like
// "Report (2).pdf".

struct SyncItem {
    enum Kind { NewFile, NewFolder, KeepBoth } kind = NewFile;
    std::wstring relativePath;  // From the source folder, e.g. "2026\a.jpg"
    std::wstring newName;       // For KeepBoth (and a folder whose name is taken)
    ULONGLONG size = 0;
    ULONGLONG modified = 0;     // FILETIME
    int fileCount = 0;          // For NewFolder
};

struct SyncJob {
    std::wstring source;
    std::wstring destination;
    bool subfolders = true;
    bool contents = false;  // Compare what's in the files, not their dates

    std::atomic<bool> cancel{false};
    std::atomic<int> checked{0};
    std::atomic<uint64_t> bytesRead{0};

    // Filled by the scan thread; read once it's done.
    std::vector<SyncItem> items;
    int sameCount = 0;
    int unreadable = 0;
    int byDateOnly = 0;  // Contents wanted, but couldn't be read
};

struct DirEntry {
    std::wstring name;
    bool isFolder = false;
    ULONGLONG size = 0;
    ULONGLONG modified = 0;
    DWORD attributes = 0;
};

ULONGLONG FileTimeValue(const FILETIME& time) {
    return (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) |
           time.dwLowDateTime;
}

std::wstring LowerCase(std::wstring text) {
    CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    return text;
}

bool SkipInSync(const WIN32_FIND_DATAW& data) {
    PCWSTR name = data.cFileName;
    if (wcscmp(name, L".") == 0 || wcscmp(name, L"..") == 0) {
        return true;
    }
    if (data.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) {
        return true;
    }
    // Windows' own folder settings and thumbnail caches.
    return _wcsicmp(name, L"desktop.ini") == 0 ||
           _wcsicmp(name, L"Thumbs.db") == 0;
}

// Lists a folder. Returns false if it can't be read.
bool ListFolder(const std::wstring& folder,
                std::vector<DirEntry>& entries) {
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic,
                                   &data, FindExSearchNameMatch, nullptr,
                                   FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    do {
        if (SkipInSync(data)) {
            continue;
        }
        DirEntry entry;
        entry.name = data.cFileName;
        entry.isFolder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        // Links to other folders (junctions) are skipped, to avoid loops.
        if (entry.isFolder &&
            (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            continue;
        }
        entry.size = (static_cast<ULONGLONG>(data.nFileSizeHigh) << 32) |
                     data.nFileSizeLow;
        entry.modified = FileTimeValue(data.ftLastWriteTime);
        entry.attributes = data.dwFileAttributes;
        entries.push_back(std::move(entry));
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return true;
}

bool SameFile(const DirEntry& a, const DirEntry& b) {
    // Some drives (FAT, many USB sticks) store times to 2 seconds.
    ULONGLONG difference = a.modified > b.modified ? a.modified - b.modified
                                                   : b.modified - a.modified;
    return !a.isFolder && !b.isFolder && a.size == b.size &&
           difference <= 20000000ULL;
}

// Whether a file is already there. By size and date, or, if asked, by reading
// both files: then a changed date alone doesn't matter, and a difference the
// date doesn't show is found.
bool AlreadyThere(SyncJob& job,
                  const DirEntry& source,
                  const std::wstring& sourceFolder,
                  const DirEntry& there,
                  const std::wstring& thereFolder) {
    if (!job.contents || source.isFolder || there.isFolder ||
        source.size != there.size) {
        return SameFile(source, there);
    }
    // Reading a file that's only in the cloud would download it.
    if (!((source.attributes | there.attributes) &
          filecheck::kOnlineOnlyAttributes)) {
        filecheck::Comparison comparison = filecheck::CompareFiles(
            sourceFolder + L"\\" + source.name, thereFolder + L"\\" + there.name,
            job.cancel, [&job](uint64_t bytes) { job.bytesRead += bytes; });
        switch (comparison.result) {
            case filecheck::Compared::Same:
            case filecheck::Compared::SameFile:
                return true;
            case filecheck::Compared::Different:
            case filecheck::Compared::DifferentSize:
                return false;
            default:
                break;
        }
    }
    job.byDateOnly++;
    return SameFile(source, there);
}

void SplitName(const std::wstring& name,
               bool isFolder,
               std::wstring& base,
               std::wstring& extension) {
    base = name;
    extension.clear();
    if (!isFolder) {
        PCWSTR dot = PathFindExtensionW(name.c_str());
        if (*dot && dot != name.c_str()) {
            extension = dot;
            base = name.substr(0, dot - name.c_str());
        }
    }
}

// Counts the files and bytes in a folder that will be copied whole.
void CountFolder(SyncJob& job,
                 const std::wstring& folder,
                 int& files,
                 ULONGLONG& bytes) {
    std::vector<DirEntry> entries;
    if (job.cancel || !ListFolder(folder, entries)) {
        return;
    }
    for (const DirEntry& entry : entries) {
        if (entry.isFolder) {
            CountFolder(job, folder + L"\\" + entry.name, files, bytes);
        } else {
            files++;
            bytes += entry.size;
            job.checked++;
        }
    }
}

void ScanForSync(SyncJob& job, const std::wstring& relative) {
    if (job.cancel) {
        return;
    }
    std::wstring sourceFolder =
        relative.empty() ? job.source : job.source + L"\\" + relative;
    std::wstring destinationFolder =
        relative.empty() ? job.destination : job.destination + L"\\" + relative;

    std::vector<DirEntry> sourceEntries;
    std::vector<DirEntry> destinationEntries;
    if (!ListFolder(sourceFolder, sourceEntries) ||
        !ListFolder(destinationFolder, destinationEntries)) {
        job.unreadable++;
        return;
    }
    std::map<std::wstring, const DirEntry*> there;
    for (const DirEntry& entry : destinationEntries) {
        there[LowerCase(entry.name)] = &entry;
    }
    std::set<std::wstring> planned;  // Numbered names given out in this folder

    std::sort(sourceEntries.begin(), sourceEntries.end(),
              [](const DirEntry& a, const DirEntry& b) {
                  if (a.isFolder != b.isFolder) {
                      return a.isFolder;
                  }
                  return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
              });

    for (const DirEntry& entry : sourceEntries) {
        if (job.cancel) {
            return;
        }
        std::wstring path =
            relative.empty() ? entry.name : relative + L"\\" + entry.name;
        if (entry.isFolder && !job.subfolders) {
            continue;
        }
        // If the destination is inside the source, don't copy it into itself.
        if (entry.isFolder &&
            _wcsicmp((job.source + L"\\" + path).c_str(),
                     job.destination.c_str()) == 0) {
            continue;
        }
        if (!entry.isFolder) {
            job.checked++;
        }

        auto match = there.find(LowerCase(entry.name));
        if (entry.isFolder && match != there.end() && match->second->isFolder) {
            ScanForSync(job, path);
            continue;
        }

        SyncItem item;
        item.relativePath = path;
        item.size = entry.size;
        item.modified = entry.modified;
        if (entry.isFolder) {
            item.kind = SyncItem::NewFolder;
            ULONGLONG bytes = 0;
            CountFolder(job, sourceFolder + L"\\" + entry.name, item.fileCount,
                        bytes);
            item.size = bytes;
        }

        if (match == there.end()) {
            if (!entry.isFolder) {
                item.kind = SyncItem::NewFile;
            }
            job.items.push_back(std::move(item));
            continue;
        }
        if (AlreadyThere(job, entry, sourceFolder, *match->second,
                         destinationFolder)) {
            job.sameCount++;
            continue;
        }

        // The name is taken by something different. If an earlier sync
        // already copied this file as "Name (n).ext", it's done; otherwise
        // give it the next free number.
        std::wstring base;
        std::wstring extension;
        SplitName(entry.name, entry.isFolder, base, extension);
        bool alreadyThere = false;
        std::wstring newName;
        for (int n = 2; n < 10000; n++) {
            std::wstring candidate =
                base + L" (" + std::to_wstring(n) + L")" + extension;
            std::wstring lower = LowerCase(candidate);
            auto variant = there.find(lower);
            if (variant != there.end()) {
                if (AlreadyThere(job, entry, sourceFolder, *variant->second,
                                 destinationFolder)) {
                    alreadyThere = true;
                    break;
                }
                continue;
            }
            if (planned.count(lower)) {
                continue;
            }
            planned.insert(lower);
            newName = candidate;
            break;
        }
        if (alreadyThere) {
            job.sameCount++;
            continue;
        }
        if (newName.empty()) {
            continue;
        }
        item.kind = entry.isFolder ? SyncItem::NewFolder : SyncItem::KeepBoth;
        item.newName = newName;
        job.items.push_back(std::move(item));
    }
}

constexpr UINT kSyncScanDone = WM_APP + 1;
constexpr UINT_PTR kSyncProgressTimer = 1;

enum : int {
    ID_SYNC_GO = 1,
    ID_SYNC_CANCEL,
    ID_SYNC_SUBFOLDERS,
    ID_SYNC_REVERSE,
    ID_SYNC_CONTENTS,
};

struct SyncDialog {
    HWND window = nullptr;
    HWND list = nullptr;
    HWND go = nullptr;
    HWND cancelButton = nullptr;
    HWND subfoldersButton = nullptr;
    HWND reverseButton = nullptr;
    HWND contentsButton = nullptr;
    HFONT boldFont = nullptr;

    Pane* sourcePane = nullptr;
    Pane* destinationPane = nullptr;
    std::wstring source;
    std::wstring destination;
    bool subfolders = true;
    bool contents = false;

    std::shared_ptr<SyncJob> job;
    UINT generation = 0;  // Which scan is current
    bool scanning = false;
    std::wstring status;
    RECT fromRect = {};
    RECT toRect = {};
    RECT statusRect = {};
    WCHAR text[1024] = {};

    bool done = false;
    bool sync = false;
};

std::wstring PaneLabel(Pane* pane) {
    return pane->index == 0 ? L"Left pane" : L"Right pane";
}

std::wstring FormatFileTime(ULONGLONG value) {
    FILETIME utc = {static_cast<DWORD>(value),
                    static_cast<DWORD>(value >> 32)};
    SYSTEMTIME universal;
    SYSTEMTIME local;
    if (!value || !FileTimeToSystemTime(&utc, &universal) ||
        !SystemTimeToTzSpecificLocalTime(nullptr, &universal, &local)) {
        return L"";
    }
    WCHAR date[64] = {};
    WCHAR time[64] = {};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr,
                    date, ARRAYSIZE(date), nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr,
                    time, ARRAYSIZE(time));
    return std::wstring(date) + L" " + time;
}

std::wstring CountText(int count, PCWSTR one, PCWSTR many) {
    WCHAR number[32];
    NUMBERFMTW format = {};
    WCHAR decimal[] = L".";
    WCHAR thousand[8] = L",";
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_STHOUSAND, thousand,
                    ARRAYSIZE(thousand));
    format.Grouping = 3;
    format.lpDecimalSep = decimal;
    format.lpThousandSep = thousand;
    std::wstring raw = std::to_wstring(count);
    if (!GetNumberFormatEx(LOCALE_NAME_USER_DEFAULT, 0, raw.c_str(), &format,
                           number, ARRAYSIZE(number))) {
        wcscpy_s(number, raw.c_str());
    }
    return std::wstring(number) + L" " + (count == 1 ? one : many);
}

void StartSyncScan(SyncDialog* dialog) {
    if (dialog->job) {
        dialog->job->cancel = true;
    }
    auto job = std::make_shared<SyncJob>();
    job->source = dialog->source;
    job->destination = dialog->destination;
    job->subfolders = dialog->subfolders;
    job->contents = dialog->contents;
    dialog->job = job;
    UINT generation = ++dialog->generation;
    dialog->scanning = true;
    dialog->status = L"Comparing the folders...";
    ListView_SetItemCountEx(dialog->list, 0, 0);
    EnableWindow(dialog->go, FALSE);
    InvalidateRect(dialog->window, nullptr, FALSE);
    SetTimer(dialog->window, kSyncProgressTimer, 200, nullptr);

    HWND window = dialog->window;
    std::thread([job, window, generation]() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ScanForSync(*job, L"");
        if (SUCCEEDED(hr)) {
            CoUninitialize();
        }
        if (!job->cancel) {
            PostMessageW(window, kSyncScanDone, generation, 0);
        }
    }).detach();
}

void OnSyncScanDone(SyncDialog* dialog) {
    KillTimer(dialog->window, kSyncProgressTimer);
    dialog->scanning = false;
    SyncJob& job = *dialog->job;

    int newFiles = 0;
    int newFolders = 0;
    int keepBoth = 0;
    ULONGLONG bytes = 0;
    std::wstring example;
    for (const SyncItem& item : job.items) {
        bytes += item.size;
        if (item.kind == SyncItem::NewFolder) {
            newFolders++;
        } else if (item.kind == SyncItem::KeepBoth) {
            keepBoth++;
            if (example.empty()) {
                example = item.newName;
            }
        } else {
            newFiles++;
        }
    }

    std::wstring status;
    if (job.items.empty()) {
        status = L"Everything is already there. Nothing needs to be copied.";
        if (job.sameCount > 0) {
            status += L" (" + CountText(job.sameCount, L"file", L"files") +
                      L" checked.)";
        }
    } else {
        std::vector<std::wstring> parts;
        if (newFiles) {
            parts.push_back(CountText(newFiles, L"new file", L"new files"));
        }
        if (newFolders) {
            parts.push_back(CountText(newFolders, L"new folder", L"new folders"));
        }
        if (keepBoth) {
            parts.push_back(CountText(keepBoth, L"changed file", L"changed files"));
        }
        for (size_t i = 0; i < parts.size(); i++) {
            status += (i == 0 ? L"" : (i + 1 == parts.size() ? L" and " : L", ")) +
                      parts[i];
        }
        status += L" will be copied (" + FormatBytes(bytes) + L").";
        if (keepBoth) {
            status += keepBoth == 1
                          ? L" A file with the same name but different contents "
                            L"is already there, so the copy gets a number: \"" +
                                example + L"\"."
                          : L" Files with the same name but different contents "
                            L"are already there, so the copies get a number, "
                            L"like \"" +
                                example + L"\".";
        }
        if (job.sameCount) {
            status += L" " +
                      CountText(job.sameCount, L"file is", L"files are") +
                      L" already the same and will be skipped.";
        }
    }
    if (job.unreadable) {
        status += L" " +
                  CountText(job.unreadable, L"folder", L"folders") +
                  L" couldn't be read and were skipped.";
    }
    if (job.byDateOnly) {
        status += L" " +
                  CountText(job.byDateOnly, L"file was", L"files were") +
                  L" compared by date only (in use, or only in the cloud).";
    }
    status += L" Nothing in the destination is replaced or deleted.";
    dialog->status = status;

    ListView_SetItemCountEx(dialog->list, static_cast<int>(job.items.size()),
                            0);
    EnableWindow(dialog->go, !job.items.empty());
    if (!job.items.empty()) {
        SetFocus(dialog->go);
    }
    InvalidateRect(dialog->window, nullptr, FALSE);
}

void UpdateSyncHeader(SyncDialog* dialog) {
    SetPropW(dialog->subfoldersButton, L"glyph",
             reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(
                 dialog->subfolders ? kGlyphCheckboxChecked : kGlyphCheckbox)));
    SetPropW(dialog->contentsButton, L"glyph",
             reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(
                 dialog->contents ? kGlyphCheckboxChecked : kGlyphCheckbox)));
    InvalidateRect(dialog->subfoldersButton, nullptr, FALSE);
    InvalidateRect(dialog->contentsButton, nullptr, FALSE);
    InvalidateRect(dialog->window, nullptr, FALSE);
}

void PaintSyncDialog(SyncDialog* dialog, HDC dc) {
    RECT rc;
    GetClientRect(dialog->window, &rc);
    FillRect(dc, &rc, g.barBrush);
    SetBkMode(dc, TRANSPARENT);

    struct Line {
        RECT rect;
        PCWSTR label;
        Pane* pane;
        const std::wstring* path;
    } lines[] = {{dialog->fromRect, L"Copy from", dialog->sourcePane,
                  &dialog->source},
                 {dialog->toRect, L"To", dialog->destinationPane,
                  &dialog->destination}};
    for (const Line& line : lines) {
        RECT label = line.rect;
        label.right = label.left + S(90);
        SelectObject(dc, dialog->boldFont);
        SetTextColor(dc, g.colors.text);
        DrawTextW(dc, line.label, -1, &label,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT value = line.rect;
        value.left = label.right;
        SelectObject(dc, g.textFont);
        std::wstring text = PaneLabel(line.pane) + L":  " + *line.path;
        DrawTextW(dc, text.c_str(), -1, &value,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS |
                      DT_NOPREFIX);
    }

    std::wstring status = dialog->status;
    if (dialog->scanning && dialog->job) {
        status = L"Comparing the folders... " +
                 CountText(dialog->job->checked, L"file", L"files") +
                 L" checked";
        if (dialog->contents) {
            status += L", " + FormatBytes(dialog->job->bytesRead) + L" read";
        }
    }
    SelectObject(dc, g.textFont);
    SetTextColor(dc, g.colors.text);
    RECT statusRect = dialog->statusRect;
    DrawTextW(dc, status.c_str(), -1, &statusRect,
              DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS);
}

LRESULT CALLBACK SyncWndProc(HWND hWnd,
                             UINT uMsg,
                             WPARAM wParam,
                             LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog =
        reinterpret_cast<SyncDialog*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }

    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            HGDIOBJ oldFont = SelectObject(dc, g.textFont);
            PaintSyncDialog(dialog, dc);
            SelectObject(dc, oldFont);
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_TIMER:
            if (wParam == kSyncProgressTimer) {
                InvalidateRect(hWnd, &dialog->statusRect, FALSE);
                return 0;
            }
            break;

        case kSyncScanDone:
            // Only the latest scan counts; an older one may finish late.
            if (wParam == dialog->generation && dialog->scanning) {
                OnSyncScanDone(dialog);
            }
            return 0;

        case WM_DRAWITEM:
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;

        case WM_NOTIFY: {
            auto* header = reinterpret_cast<NMHDR*>(lParam);
            if (header->hwndFrom == dialog->list &&
                header->code == LVN_GETDISPINFOW && dialog->job &&
                !dialog->scanning) {
                auto* info = reinterpret_cast<NMLVDISPINFOW*>(lParam);
                if (!(info->item.mask & LVIF_TEXT) || info->item.iItem < 0 ||
                    info->item.iItem >=
                        static_cast<int>(dialog->job->items.size())) {
                    return 0;
                }
                const SyncItem& item = dialog->job->items[info->item.iItem];
                std::wstring text;
                switch (info->item.iSubItem) {
                    case 0:
                        if (item.kind == SyncItem::NewFolder) {
                            text = L"New folder (" +
                                   CountText(item.fileCount, L"file", L"files") +
                                   L")";
                            if (!item.newName.empty()) {
                                text += L", as \"" + item.newName + L"\"";
                            }
                        } else if (item.kind == SyncItem::KeepBoth) {
                            text = L"Changed: copy as \"" + item.newName + L"\"";
                        } else {
                            text = L"New";
                        }
                        break;
                    case 1:
                        text = item.relativePath;
                        break;
                    case 2:
                        text = FormatBytes(item.size);
                        break;
                    case 3:
                        text = item.kind == SyncItem::NewFolder
                                   ? L""
                                   : FormatFileTime(item.modified);
                        break;
                }
                lstrcpynW(dialog->text, text.c_str(), ARRAYSIZE(dialog->text));
                info->item.pszText = dialog->text;
                return 0;
            }
            break;
        }

        case WM_COMMAND:
            if (HIWORD(wParam) != BN_CLICKED) {
                break;
            }
            switch (LOWORD(wParam)) {
                case ID_SYNC_GO:
                    if (!dialog->scanning && dialog->job &&
                        !dialog->job->items.empty()) {
                        dialog->sync = true;
                        dialog->done = true;
                    }
                    return 0;
                case ID_SYNC_CANCEL:
                    dialog->done = true;
                    return 0;
                case ID_SYNC_SUBFOLDERS:
                    dialog->subfolders = !dialog->subfolders;
                    UpdateSyncHeader(dialog);
                    StartSyncScan(dialog);
                    return 0;
                case ID_SYNC_CONTENTS:
                    dialog->contents = !dialog->contents;
                    UpdateSyncHeader(dialog);
                    StartSyncScan(dialog);
                    return 0;
                case ID_SYNC_REVERSE:
                    std::swap(dialog->source, dialog->destination);
                    std::swap(dialog->sourcePane, dialog->destinationPane);
                    UpdateSyncHeader(dialog);
                    StartSyncScan(dialog);
                    return 0;
            }
            break;

        case WM_CLOSE:
            dialog->done = true;
            return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

void RunSync(const SyncDialog& dialog) {
    ComPtr<IFileOperation> operation;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(operation.Put())))) {
        return;
    }
    operation->SetOwnerWindow(g.main);
    operation->SetOperationFlags(FOF_ALLOWUNDO | FOF_NOCONFIRMMKDIR |
                                 kFofxAddUndoRecord);

    std::map<std::wstring, ComPtr<IShellItem>> folders;
    bool any = false;
    for (const SyncItem& item : dialog.job->items) {
        std::wstring sourcePath = dialog.source + L"\\" + item.relativePath;
        std::wstring parent = item.relativePath;
        size_t slash = parent.find_last_of(L'\\');
        parent = slash == std::wstring::npos ? L"" : parent.substr(0, slash);
        std::wstring destinationFolder =
            parent.empty() ? dialog.destination
                           : dialog.destination + L"\\" + parent;
        if (destinationFolder.size() == 2 && destinationFolder[1] == L':') {
            destinationFolder += L'\\';  // The root of a drive
        }

        ComPtr<IShellItem>& folder = folders[LowerCase(destinationFolder)];
        if (!folder &&
            FAILED(SHCreateItemFromParsingName(destinationFolder.c_str(),
                                               nullptr,
                                               IID_PPV_ARGS(folder.Put())))) {
            continue;
        }
        ComPtr<IShellItem> source;
        if (FAILED(SHCreateItemFromParsingName(sourcePath.c_str(), nullptr,
                                               IID_PPV_ARGS(source.Put())))) {
            continue;
        }
        if (SUCCEEDED(operation->CopyItem(
                source.Get(), folder.Get(),
                item.newName.empty() ? nullptr : item.newName.c_str(),
                nullptr))) {
            any = true;
        }
    }
    if (any) {
        operation->PerformOperations();
    }
}

void ShowSyncDialog() {
    SyncDialog dialog;
    dialog.sourcePane = ActivePane();
    dialog.destinationPane = OtherPane();
    Pidl sourceFolder = GetPaneFolder(dialog.sourcePane);
    Pidl destinationFolder = GetPaneFolder(dialog.destinationPane);
    dialog.source = PidlName(sourceFolder.Get(), SIGDN_FILESYSPATH);
    dialog.destination = PidlName(destinationFolder.Get(), SIGDN_FILESYSPATH);
    if (dialog.source.empty() || dialog.destination.empty()) {
        MessageBoxW(g.main,
                    L"Sync works with folders on a drive or network share. "
                    L"Open one in each pane and try again.",
                    kAppName, MB_ICONINFORMATION);
        return;
    }
    for (std::wstring* path : {&dialog.source, &dialog.destination}) {
        while (path->size() > 3 && path->back() == L'\\') {
            path->pop_back();
        }
        if (path->size() == 3 && path->back() == L'\\') {
            path->pop_back();  // "C:\" -> "C:" so "C:" + "\file" works
        }
    }
    if (_wcsicmp(dialog.source.c_str(), dialog.destination.c_str()) == 0) {
        MessageBoxW(g.main,
                    L"Both panes show the same folder. Open the folder to copy "
                    L"to in the other pane.",
                    kAppName, MB_ICONINFORMATION);
        return;
    }
    dialog.subfolders = ReadIniInt(L"SyncSubfolders", 1) != 0;
    dialog.contents = ReadIniInt(L"SyncCompareContents", 0) != 0;

    LOGFONTW bold = {};
    GetObjectW(g.textFont, sizeof(bold), &bold);
    bold.lfWeight = FW_SEMIBOLD;
    dialog.boldFont = CreateFontIndirectW(&bold);

    int margin = S(20);
    int width = S(820);
    int inner = width - 2 * margin;
    int lineHeight = g.textHeight + S(6);
    int y = margin;
    dialog.fromRect = {margin, y, margin + inner, y + lineHeight};
    y += lineHeight;
    dialog.toRect = {margin, y, margin + inner, y + lineHeight};
    y += lineHeight + S(10);
    int optionsTop = y;
    y += S(32) + S(10);
    dialog.statusRect = {margin, y, margin + inner, y + 3 * g.textHeight + S(4)};
    y = dialog.statusRect.bottom + S(10);
    int listTop = y;
    int listHeight = S(300);
    y += listHeight + S(16);
    int buttonsTop = y;
    y += S(36) + margin;

    RECT frame = {0, 0, width, y};
    AdjustWindowRectExForDpi(&frame, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE,
                             WS_EX_DLGMODALFRAME, g.dpi);
    int frameWidth = frame.right - frame.left;
    int frameHeight = frame.bottom - frame.top;
    RECT owner;
    GetWindowRect(g.main, &owner);
    int x = owner.left + (owner.right - owner.left - frameWidth) / 2;
    int top = owner.top + (owner.bottom - owner.top - frameHeight) / 3;

    dialog.window = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kSyncClass,
        L"Sync to the other pane",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, x, top,
        frameWidth, frameHeight, g.main, nullptr, g.instance, &dialog);
    if (!dialog.window) {
        DeleteObject(dialog.boldFont);
        return;
    }
    BOOL dark = g.dark;
    DwmSetWindowAttribute(dialog.window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                          sizeof(dark));

    auto makeButton = [&](int id, WCHAR glyph, PCWSTR label, int left,
                          int buttonTop) {
        HWND button = CreateButton(dialog.window, id, glyph, label, nullptr);
        SetWindowLongPtrW(button, GWL_STYLE,
                          GetWindowLongPtrW(button, GWL_STYLE) | WS_TABSTOP);
        int buttonWidth = LabelButtonWidth(button);
        SetWindowPos(button, nullptr, left, buttonTop, buttonWidth, S(34),
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return button;
    };
    dialog.subfoldersButton =
        makeButton(ID_SYNC_SUBFOLDERS, kGlyphCheckbox, L"Include subfolders",
                   margin - S(6), optionsTop);
    RECT subfoldersRect;
    GetWindowRect(dialog.subfoldersButton, &subfoldersRect);
    int optionsX =
        margin - S(6) + (subfoldersRect.right - subfoldersRect.left) + S(8);
    dialog.contentsButton =
        makeButton(ID_SYNC_CONTENTS, kGlyphCheckbox,
                   L"Compare contents (slower)", optionsX, optionsTop);
    RECT contentsRect;
    GetWindowRect(dialog.contentsButton, &contentsRect);
    dialog.reverseButton = makeButton(
        ID_SYNC_REVERSE, kGlyphSwap, L"Reverse direction",
        optionsX + (contentsRect.right - contentsRect.left) + S(8), optionsTop);

    dialog.list = CreateWindowExW(
        0, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA |
            LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
        margin, listTop, inner, listHeight, dialog.window, nullptr, g.instance,
        nullptr);
    ListView_SetExtendedListViewStyle(
        dialog.list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SendMessageW(dialog.list, WM_SETFONT, reinterpret_cast<WPARAM>(g.textFont),
                 FALSE);
    StyleList(dialog.list);
    struct Column {
        PCWSTR name;
        int width;
        int format;
    } columns[] = {{L"What happens", S(260), LVCFMT_LEFT},
                   {L"Name", inner - S(260) - S(90) - S(150) - S(24),
                    LVCFMT_LEFT},
                   {L"Size", S(90), LVCFMT_RIGHT},
                   {L"Date modified", S(150), LVCFMT_LEFT}};
    for (int i = 0; i < 4; i++) {
        LVCOLUMNW column = {};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        column.pszText = const_cast<PWSTR>(columns[i].name);
        column.cx = columns[i].width;
        column.fmt = columns[i].format;
        ListView_InsertColumn(dialog.list, i, &column);
    }

    dialog.cancelButton = CreateButton(dialog.window, ID_SYNC_CANCEL, 0xE711,
                                       L"Cancel", nullptr);
    dialog.go = CreateButton(dialog.window, ID_SYNC_GO, kGlyphSync, L"Sync",
                             nullptr);
    SetPropW(dialog.go, L"primary", reinterpret_cast<HANDLE>(1));
    int cancelWidth = LabelButtonWidth(dialog.cancelButton);
    int goWidth = std::max(LabelButtonWidth(dialog.go), S(110));
    SetWindowPos(dialog.cancelButton, nullptr, width - margin - cancelWidth,
                 buttonsTop, cancelWidth, S(36), SWP_NOZORDER);
    SetWindowPos(dialog.go, nullptr, width - margin - cancelWidth - S(8) - goWidth,
                 buttonsTop, goWidth, S(36), SWP_NOZORDER);
    // Tab order: Sync first.
    SetWindowPos(dialog.go, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE);
    for (HWND button : {dialog.go, dialog.cancelButton}) {
        SetWindowLongPtrW(button, GWL_STYLE,
                          GetWindowLongPtrW(button, GWL_STYLE) | WS_TABSTOP);
    }

    UpdateSyncHeader(&dialog);
    EnableWindow(g.main, FALSE);
    ShowWindow(dialog.window, SW_SHOW);
    SetFocus(dialog.cancelButton);
    StartSyncScan(&dialog);

    MSG msg;
    bool quit = false;
    while (!dialog.done) {
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {
            quit = true;
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            dialog.done = true;
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            IsChild(dialog.window, msg.hwnd)) {
            SendMessageW(msg.hwnd == dialog.list ? dialog.go : msg.hwnd,
                         BM_CLICK, 0, 0);
            continue;
        }
        if (IsDialogMessageW(dialog.window, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (dialog.job) {
        dialog.job->cancel = dialog.job->cancel || !dialog.sync;
    }
    KillTimer(dialog.window, kSyncProgressTimer);
    EnableWindow(g.main, TRUE);
    DestroyWindow(dialog.window);
    DeleteObject(dialog.boldFont);
    SetActiveWindow(g.main);
    WriteIniInt(L"SyncSubfolders", dialog.subfolders ? 1 : 0);
    WriteIniInt(L"SyncCompareContents", dialog.contents ? 1 : 0);
    if (quit) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        return;
    }
    if (dialog.sync) {
        RunSync(dialog);
    }
}

////////////////////////////////////////////////////////////////////////////////
// Preview column: a picture of the selected file (or Windows' own preview of
// it, the same File Explorer shows) and its details.

LRESULT CALLBACK PreviewHostWndProc(HWND hWnd,
                                    UINT uMsg,
                                    WPARAM wParam,
                                    LPARAM lParam) {
    if (uMsg == WM_ERASEBKGND) {
        RECT rc;
        GetClientRect(hWnd, &rc);
        FillRect(reinterpret_cast<HDC>(wParam), &rc, g.windowBrush);
        return 1;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

struct PreviewResult {
    UINT generation = 0;
    HBITMAP bitmap = nullptr;
    std::vector<std::pair<std::wstring, std::wstring>> details;
    bool hasText = false;
    std::wstring text;
};

bool LooksLikeTextFile(PCWSTR extension) {
    static const PCWSTR kText[] = {
        L".txt", L".log", L".md", L".markdown", L".ini", L".cfg", L".conf",
        L".csv", L".tsv", L".json", L".jsonc", L".xml", L".yml", L".yaml",
        L".toml", L".html", L".htm", L".css", L".scss", L".js", L".mjs",
        L".ts", L".tsx", L".jsx", L".c", L".cc", L".cpp", L".cxx", L".h",
        L".hpp", L".cs", L".java", L".kt", L".py", L".rb", L".go", L".rs",
        L".php", L".lua", L".pl", L".sh", L".bash", L".ps1", L".psm1",
        L".bat", L".cmd", L".reg", L".sql", L".vb", L".vbs", L".swift",
        L".gitignore", L".editorconfig", L".rc", L".manifest", L".srt",
        L".nfo", L".tex", L".svg", L".properties", L".gradle", L".cmake"};
    for (PCWSTR text : kText) {
        if (_wcsicmp(extension, text) == 0) {
            return true;
        }
    }
    PERCEIVED perceived = PERCEIVED_TYPE_UNSPECIFIED;
    PERCEIVEDFLAG flags = 0;
    return SUCCEEDED(AssocGetPerceivedType(extension, &perceived, &flags,
                                           nullptr)) &&
           perceived == PERCEIVED_TYPE_TEXT;
}

// Reads the start of a text file. Returns false for binary files.
bool ReadTextPreview(const std::wstring& path, std::wstring& text) {
    constexpr DWORD kMax = 256 * 1024;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE |
                                  FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    std::string bytes(kMax, '\0');
    DWORD read = 0;
    BOOL ok = ReadFile(file, bytes.data(), kMax, &read, nullptr);
    LARGE_INTEGER size = {};
    GetFileSizeEx(file, &size);
    CloseHandle(file);
    if (!ok) {
        return false;
    }
    bytes.resize(read);
    bool truncated = size.QuadPart > static_cast<LONGLONG>(read);

    std::wstring decoded;
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE) {
        decoded.assign(reinterpret_cast<const wchar_t*>(bytes.data() + 2),
                       (bytes.size() - 2) / 2);
    } else {
        size_t start = 0;
        if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
            static_cast<unsigned char>(bytes[1]) == 0xBB &&
            static_cast<unsigned char>(bytes[2]) == 0xBF) {
            start = 3;
        }
        if (bytes.find('\0', start) != std::string::npos) {
            return false;  // Binary
        }
        auto decode = [&](UINT codePage, DWORD flags, size_t length) {
            int count = MultiByteToWideChar(codePage, flags,
                                            bytes.data() + start,
                                            static_cast<int>(length), nullptr, 0);
            if (count <= 0) {
                return false;
            }
            decoded.assign(count, L'\0');
            MultiByteToWideChar(codePage, flags, bytes.data() + start,
                                static_cast<int>(length), decoded.data(), count);
            return true;
        };
        size_t length = bytes.size() - start;
        bool utf8 = length == 0;
        // The read may have cut a character in half at the end.
        for (size_t trim = 0; !utf8 && trim < 4 && trim <= length; trim++) {
            utf8 = decode(CP_UTF8, MB_ERR_INVALID_CHARS, length - trim);
        }
        if (!utf8 && !decode(CP_ACP, 0, length)) {
            return false;
        }
    }

    // The text box wants Windows line endings.
    text.clear();
    text.reserve(decoded.size() + decoded.size() / 20);
    for (size_t i = 0; i < decoded.size(); i++) {
        if (decoded[i] == L'\n' && (i == 0 || decoded[i - 1] != L'\r')) {
            text += L'\r';
        }
        text += decoded[i];
    }
    if (truncated) {
        text += L"\r\n\r\n... (only the start of the file is shown)";
    }
    return true;
}

// Thumbnails of photos often come with an empty alpha channel; make them
// opaque so they can be drawn with transparency support.
void FixBitmapAlpha(HBITMAP bitmap) {
    DIBSECTION dib = {};
    if (GetObjectW(bitmap, sizeof(dib), &dib) != sizeof(dib) ||
        dib.dsBm.bmBitsPixel != 32 || !dib.dsBm.bmBits) {
        return;
    }
    auto* pixels = static_cast<BYTE*>(dib.dsBm.bmBits);
    size_t count = static_cast<size_t>(dib.dsBm.bmWidth) *
                   std::abs(dib.dsBm.bmHeight);
    for (size_t i = 0; i < count; i++) {
        if (pixels[i * 4 + 3] != 0) {
            return;
        }
    }
    for (size_t i = 0; i < count; i++) {
        pixels[i * 4 + 3] = 255;
    }
}

// `basics` are the type, size and dates, which every file has.
void ReadPreviewDetails(IShellItem2* item,
                        std::vector<std::pair<std::wstring, std::wstring>>& out,
                        bool basics = true) {
    ComPtr<IPropertyStore> store;
    if (FAILED(item->GetPropertyStore(GPS_BESTEFFORT,
                                      IID_PPV_ARGS(store.Put())))) {
        return;
    }
    static const PCWSTR kProperties[] = {
        L"System.ItemTypeText",     L"System.Size",
        L"System.DateModified",     L"System.DateCreated",
        L"System.Photo.DateTaken",  L"System.Image.Dimensions",
        L"*VideoDimensions",        L"System.Media.Duration",
        L"System.Video.FrameRate",  L"System.Photo.CameraModel",
        L"System.Music.Artist",     L"System.Music.AlbumTitle",
        L"System.Audio.EncodingBitrate", L"System.Title",
        L"System.Author",           L"System.Document.PageCount",
    };
    constexpr size_t kBasics = 4;
    for (size_t i = basics ? 0 : kBasics; i < ARRAYSIZE(kProperties); i++) {
        PCWSTR name = kProperties[i];
        if (wcscmp(name, L"*VideoDimensions") == 0) {
            PROPERTYKEY widthKey;
            PROPERTYKEY heightKey;
            ULONG width = 0;
            ULONG height = 0;
            PROPVARIANT value;
            if (SUCCEEDED(PSGetPropertyKeyFromName(L"System.Video.FrameWidth",
                                                   &widthKey)) &&
                SUCCEEDED(PSGetPropertyKeyFromName(L"System.Video.FrameHeight",
                                                   &heightKey))) {
                PropVariantInit(&value);
                if (SUCCEEDED(store->GetValue(widthKey, &value))) {
                    PropVariantToUInt32(value, &width);
                }
                PropVariantClear(&value);
                if (SUCCEEDED(store->GetValue(heightKey, &value))) {
                    PropVariantToUInt32(value, &height);
                }
                PropVariantClear(&value);
            }
            if (width && height) {
                out.emplace_back(L"Dimensions", std::to_wstring(width) +
                                                    L" \u00D7 " +
                                                    std::to_wstring(height));
            }
            continue;
        }

        PROPERTYKEY key;
        if (FAILED(PSGetPropertyKeyFromName(name, &key))) {
            continue;
        }
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(store->GetValue(key, &value)) && value.vt != VT_EMPTY) {
            PWSTR text = nullptr;
            if (SUCCEEDED(PSFormatForDisplayAlloc(key, value, PDFF_DEFAULT,
                                                  &text)) &&
                text && *text) {
                std::wstring label;
                ComPtr<IPropertyDescription> description;
                PWSTR displayName = nullptr;
                if (SUCCEEDED(PSGetPropertyDescription(
                        key, IID_PPV_ARGS(description.Put()))) &&
                    SUCCEEDED(description->GetDisplayName(&displayName)) &&
                    displayName) {
                    label = displayName;
                    CoTaskMemFree(displayName);
                }
                if (wcscmp(name, L"System.ItemTypeText") == 0) {
                    label = L"Type";
                }
                if (!label.empty()) {
                    out.emplace_back(label, text);
                }
            }
            CoTaskMemFree(text);
        }
        PropVariantClear(&value);
    }
}

void ClearPreview(Pane* pane) {
    pane->previewGeneration++;  // Ignore anything still loading
    if (pane->previewHandler) {
        pane->previewHandler->Unload();
        pane->previewHandler.Reset();
    }
    if (pane->previewHost) {
        ShowWindow(pane->previewHost, SW_HIDE);
    }
    if (pane->previewText) {
        ShowWindow(pane->previewText, SW_HIDE);
        SetWindowTextW(pane->previewText, L"");
    }
    if (pane->previewBitmap) {
        DeleteObject(pane->previewBitmap);
        pane->previewBitmap = nullptr;
    }
    pane->previewItem = Pidl();
    pane->previewSelectedCount = -1;
    pane->previewLoading = false;
    pane->previewName.clear();
    pane->previewMessage.clear();
    pane->previewDetails.clear();
    InvalidateRect(pane->hwnd, &pane->previewRect, FALSE);
}

void LayoutPreviewContents(Pane* pane) {
    RECT column = pane->previewRect;
    if (IsRectEmpty(&column)) {
        pane->previewArea = {};
        return;
    }
    int pad = S(12);
    int rowHeight = g.textHeight + S(6);
    int details = static_cast<int>(pane->previewDetails.size()) * rowHeight;
    int name = pane->previewName.empty() ? 0 : 2 * g.textHeight + S(10);
    int bottom = column.bottom - pad - details - name;
    int minimum = column.top + pad + S(80);
    pane->previewArea = {column.left + pad, column.top + pad,
                         column.right - pad, std::max(bottom, minimum)};
    pane->previewArea.bottom = std::min(static_cast<LONG>(pane->previewArea.bottom),
                                        static_cast<LONG>(column.bottom - pad));

    RECT area = pane->previewArea;
    if (pane->previewHost) {
        SetWindowPos(pane->previewHost, nullptr, area.left, area.top,
                     area.right - area.left, area.bottom - area.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (pane->previewHandler) {
            RECT client = {0, 0, area.right - area.left, area.bottom - area.top};
            pane->previewHandler->SetRect(&client);
        }
    }
    if (pane->previewText) {
        SetWindowPos(pane->previewText, nullptr, area.left, area.top,
                     area.right - area.left, area.bottom - area.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    InvalidateRect(pane->hwnd, &pane->previewRect, FALSE);
}

// Tries the preview handler Windows has for this kind of file (PDFs, Office
// files and so on). Handlers usually run in a separate Windows process, so
// one that misbehaves can't take DualPane down.
bool TryPreviewHandler(Pane* pane,
                       IShellItem* item,
                       PCWSTR extension,
                       const std::wstring& path) {
    WCHAR clsidText[64] = {};
    DWORD length = ARRAYSIZE(clsidText);
    CLSID clsid;
    if (!*extension ||
        FAILED(AssocQueryStringW(ASSOCF_INIT_DEFAULTTOSTAR,
                                 ASSOCSTR_SHELLEXTENSION, extension,
                                 L"{8895b1c6-b41f-4c1c-a562-0d564250836f}",
                                 clsidText, &length)) ||
        FAILED(CLSIDFromString(clsidText, &clsid))) {
        return false;
    }

    ComPtr<IPreviewHandler> handler;
    if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER,
                                IID_PPV_ARGS(handler.Put()))) &&
        FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(handler.Put())))) {
        return false;
    }

    HRESULT hr = E_NOINTERFACE;
    ComPtr<IInitializeWithItem> withItem;
    ComPtr<IInitializeWithFile> withFile;
    ComPtr<IInitializeWithStream> withStream;
    if (SUCCEEDED(handler->QueryInterface(IID_PPV_ARGS(withItem.Put())))) {
        hr = withItem->Initialize(item, STGM_READ);
    } else if (!path.empty() && SUCCEEDED(handler->QueryInterface(
                                    IID_PPV_ARGS(withFile.Put())))) {
        hr = withFile->Initialize(path.c_str(), STGM_READ);
    } else if (!path.empty() && SUCCEEDED(handler->QueryInterface(
                                    IID_PPV_ARGS(withStream.Put())))) {
        ComPtr<IStream> stream;
        hr = SHCreateStreamOnFileEx(path.c_str(),
                                    STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE,
                                    nullptr, stream.Put());
        if (SUCCEEDED(hr)) {
            hr = withStream->Initialize(stream.Get(), STGM_READ);
        }
    }
    if (FAILED(hr)) {
        return false;
    }

    ComPtr<IPreviewHandlerVisuals> visuals;
    if (SUCCEEDED(handler->QueryInterface(IID_PPV_ARGS(visuals.Put())))) {
        visuals->SetBackgroundColor(g.colors.window);
        visuals->SetTextColor(g.colors.text);
    }

    if (!pane->previewHost) {
        pane->previewHost = CreateWindowExW(
            0, kPreviewHostClass, L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0,
            pane->hwnd, nullptr, g.instance, nullptr);
    }
    RECT area = pane->previewArea;
    SetWindowPos(pane->previewHost, nullptr, area.left, area.top,
                 area.right - area.left, area.bottom - area.top,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    RECT client = {0, 0, area.right - area.left, area.bottom - area.top};

    // Some handlers take the keyboard focus; keep it where it was.
    HWND focus = GetFocus();
    hr = handler->SetWindow(pane->previewHost, &client);
    if (SUCCEEDED(hr)) {
        hr = handler->DoPreview();
    }
    if (focus && GetFocus() != focus && IsWindow(focus)) {
        SetFocus(focus);
    }
    if (FAILED(hr)) {
        handler->Unload();
        ShowWindow(pane->previewHost, SW_HIDE);
        return false;
    }
    pane->previewHandler = std::move(handler);
    return true;
}

void LoadPreview(Pane* pane, PCIDLIST_ABSOLUTE pidl) {
    pane->previewItem = ClonePidl(pidl);
    UINT generation = pane->previewGeneration;

    ComPtr<IShellItem> item;
    if (FAILED(SHCreateItemFromIDList(pidl, IID_PPV_ARGS(item.Put())))) {
        return;
    }
    pane->previewName = PidlName(pidl, SIGDN_NORMALDISPLAY);
    std::wstring path = PidlName(pidl, SIGDN_FILESYSPATH);
    SFGAOF attributes = 0;
    item->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM, &attributes);
    bool isFolder = (attributes & SFGAO_FOLDER) && !(attributes & SFGAO_STREAM);

    std::wstring parsingName = PidlName(pidl, SIGDN_PARENTRELATIVEPARSING);
    PCWSTR extension = PathFindExtensionW(parsingName.c_str());
    PERCEIVED perceived = PERCEIVED_TYPE_UNSPECIFIED;
    PERCEIVEDFLAG perceivedFlags = 0;
    if (*extension) {
        AssocGetPerceivedType(extension, &perceived, &perceivedFlags, nullptr);
    }
    LayoutPreviewContents(pane);

    bool wantImage = true;
    bool wantText = false;
    if (!isFolder && perceived != PERCEIVED_TYPE_IMAGE) {
        if (TryPreviewHandler(pane, item.Get(), extension, path)) {
            wantImage = false;
        } else if (!path.empty() && LooksLikeTextFile(extension)) {
            wantText = true;
            wantImage = false;
        }
    }
    pane->previewLoading = wantImage || wantText;

    int size = std::clamp(
        static_cast<int>(std::max(pane->previewArea.right - pane->previewArea.left,
                                  pane->previewArea.bottom - pane->previewArea.top)),
        S(96), 1600);
    PIDLIST_ABSOLUTE copy = ILCloneFull(pidl);
    HWND window = pane->hwnd;
    std::thread([copy, window, generation, size, wantImage, wantText, path]() {
        HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        auto* result = new PreviewResult();
        result->generation = generation;
        ComPtr<IShellItem2> item;
        if (SUCCEEDED(SHCreateItemFromIDList(copy, IID_PPV_ARGS(item.Put())))) {
            bool image = wantImage;
            if (wantText) {
                result->hasText = ReadTextPreview(path, result->text);
                image = !result->hasText;
            }
            if (image) {
                ComPtr<IShellItemImageFactory> factory;
                if (SUCCEEDED(item->QueryInterface(IID_PPV_ARGS(factory.Put()))) &&
                    SUCCEEDED(factory->GetImage(
                        {size, size}, SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK,
                        &result->bitmap))) {
                    FixBitmapAlpha(result->bitmap);
                }
            }
            ReadPreviewDetails(item.Get(), result->details);
        }
        CoTaskMemFree(copy);
        if (!PostMessageW(window, kPreviewReady, 0,
                          reinterpret_cast<LPARAM>(result))) {
            if (result->bitmap) {
                DeleteObject(result->bitmap);
            }
            delete result;
        }
        if (SUCCEEDED(init)) {
            CoUninitialize();
        }
    }).detach();
}

void OnPreviewReady(Pane* pane, LPARAM lParam) {
    std::unique_ptr<PreviewResult> result(
        reinterpret_cast<PreviewResult*>(lParam));
    if (result->generation != pane->previewGeneration || !pane->showPreview) {
        if (result->bitmap) {
            DeleteObject(result->bitmap);
        }
        return;
    }
    pane->previewLoading = false;
    pane->previewBitmap = result->bitmap;
    pane->previewDetails = std::move(result->details);
    if (result->hasText) {
        if (!pane->previewText) {
            pane->previewText = CreateWindowExW(
                0, L"EDIT", L"",
                WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE |
                    ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL |
                    ES_NOHIDESEL,
                0, 0, 0, 0, pane->hwnd, nullptr, g.instance, nullptr);
            SendMessageW(pane->previewText, EM_SETLIMITTEXT, 0, 0);
            SetWindowTheme(pane->previewText,
                           g.dark ? L"DarkMode_Explorer" : nullptr, nullptr);
        }
        SendMessageW(pane->previewText, WM_SETFONT,
                     reinterpret_cast<WPARAM>(g.monoFont), FALSE);
        SetWindowTextW(pane->previewText, result->text.c_str());
        ShowWindow(pane->previewText, SW_SHOWNA);
    }
    LayoutPreviewContents(pane);
}

// Has the preview load again once this file has changed. Rotating a photo
// can take a moment.
void WatchPreviewFile(Pane* pane, const std::wstring& path) {
    pane->previewWatch.clear();
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard,
                             &pane->previewBefore)) {
        pane->previewWatch = path;
        pane->previewWatchUntil = GetTickCount64() + 10000;
    }
}

void UpdatePreview(Pane* pane) {
    if (!pane->showPreview || g.previewPaused || !pane->browser) {
        return;
    }
    if (!pane->previewWatch.empty()) {
        WIN32_FILE_ATTRIBUTE_DATA now = {};
        const WIN32_FILE_ATTRIBUTE_DATA& before = pane->previewBefore;
        if (GetTickCount64() > pane->previewWatchUntil) {
            pane->previewWatch.clear();
        } else if (GetFileAttributesExW(pane->previewWatch.c_str(),
                                        GetFileExInfoStandard, &now) &&
                   (CompareFileTime(&now.ftLastWriteTime,
                                    &before.ftLastWriteTime) != 0 ||
                    now.nFileSizeLow != before.nFileSizeLow ||
                    now.nFileSizeHigh != before.nFileSizeHigh)) {
            pane->previewBefore = now;
            ClearPreview(pane);  // Loads it again below
        }
    }
    ComPtr<IFolderView2> folderView;
    if (FAILED(pane->browser->GetCurrentView(IID_PPV_ARGS(folderView.Put())))) {
        return;
    }
    int count = 0;
    int total = 0;
    folderView->ItemCount(SVGIO_SELECTION, &count);
    folderView->ItemCount(SVGIO_ALLVIEW, &total);
    Pidl selected;
    if (count == 1) {
        ComPtr<IShellItemArray> selection;
        ComPtr<IShellItem> item;
        if (SUCCEEDED(folderView->GetSelection(FALSE, selection.Put())) &&
            selection && SUCCEEDED(selection->GetItemAt(0, item.Put()))) {
            SHGetIDListFromObject(item.Get(), selected.Put());
        }
    }

    bool same = count == pane->previewSelectedCount &&
                (selected ? (pane->previewItem &&
                             ILIsEqual(selected.Get(), pane->previewItem.Get()))
                          : !pane->previewItem);
    if (!same) {
        ClearPreview(pane);
        pane->previewSelectedCount = count;
        if (count == 1 && selected) {
            LoadPreview(pane, selected.Get());
        }
    }

    if (count != 1) {
        std::wstring message;
        if (count == 0) {
            message = total == 0 ? L"This folder is empty."
                                 : L"Select a file to see a preview.";
        } else {
            message = CountText(count, L"item", L"items") + L" selected";
            if (!pane->selectedSizeText.empty()) {
                message += L"\n" + pane->selectedSizeText;
            }
        }
        if (message != pane->previewMessage) {
            pane->previewMessage = message;
            InvalidateRect(pane->hwnd, &pane->previewRect, FALSE);
        }
    }
}

void PaintPreview(Pane* pane, HDC dc) {
    RECT column = pane->previewRect;
    if (IsRectEmpty(&column)) {
        return;
    }
    FillRect(dc, &pane->previewSplitter, g.barBrush);
    RECT line = {pane->previewSplitter.left + S(3), column.top,
                 pane->previewSplitter.left + S(3) + std::max(1, S(1)),
                 column.bottom};
    HBRUSH border = CreateSolidBrush(pane->draggingSplitter ? g.colors.accent
                                                            : g.colors.border);
    FillRect(dc, &line, border);
    DeleteObject(border);
    FillRect(dc, &column, g.windowBrush);
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(dc, g.textFont);

    int pad = S(12);
    if (!pane->previewMessage.empty() && !pane->previewItem) {
        RECT text = column;
        InflateRect(&text, -pad, -pad);
        SetTextColor(dc, g.colors.subtle);
        RECT measure = text;
        DrawTextW(dc, pane->previewMessage.c_str(), -1, &measure,
                  DT_CENTER | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
        int height = measure.bottom - measure.top;
        text.top = column.top + (column.bottom - column.top - height) / 2;
        DrawTextW(dc, pane->previewMessage.c_str(), -1, &text,
                  DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, oldFont);
        return;
    }

    RECT area = pane->previewArea;
    if (pane->previewBitmap) {
        BITMAP info = {};
        GetObjectW(pane->previewBitmap, sizeof(info), &info);
        int width = info.bmWidth;
        int height = std::abs(info.bmHeight);
        int areaWidth = area.right - area.left;
        int areaHeight = area.bottom - area.top;
        if (width > 0 && height > 0 && areaWidth > 0 && areaHeight > 0) {
            double scale = std::min({1.0, areaWidth / static_cast<double>(width),
                                     areaHeight / static_cast<double>(height)});
            int drawWidth = std::max(1, static_cast<int>(width * scale));
            int drawHeight = std::max(1, static_cast<int>(height * scale));
            int x = area.left + (areaWidth - drawWidth) / 2;
            int y = area.top + (areaHeight - drawHeight) / 2;
            HDC memory = CreateCompatibleDC(dc);
            HGDIOBJ old = SelectObject(memory, pane->previewBitmap);
            SetStretchBltMode(dc, HALFTONE);
            BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            AlphaBlend(dc, x, y, drawWidth, drawHeight, memory, 0, 0, width,
                       height, blend);
            SelectObject(memory, old);
            DeleteDC(memory);
        }
    } else if (pane->previewLoading) {
        SetTextColor(dc, g.colors.subtle);
        DrawTextW(dc, L"Loading preview...", -1, &area,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    int y = area.bottom + S(10);
    if (!pane->previewName.empty()) {
        RECT name = {column.left + pad, y, column.right - pad,
                     y + 2 * g.textHeight + S(2)};
        SelectObject(dc, g.boldFont);
        SetTextColor(dc, g.colors.text);
        DrawTextW(dc, pane->previewName.c_str(), -1, &name,
                  DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX |
                      DT_EDITCONTROL);
        y = name.bottom + S(8);
    }

    SelectObject(dc, g.textFont);
    int rowHeight = g.textHeight + S(6);
    int labelWidth =
        std::min(S(120), static_cast<int>(column.right - column.left) * 2 / 5);
    for (const auto& [label, value] : pane->previewDetails) {
        if (y + rowHeight > column.bottom) {
            break;
        }
        RECT labelRect = {column.left + pad, y, column.left + pad + labelWidth,
                          y + rowHeight};
        RECT valueRect = {labelRect.right + S(8), y, column.right - pad,
                          y + rowHeight};
        SetTextColor(dc, g.colors.subtle);
        DrawTextW(dc, label.c_str(), -1, &labelRect,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
        SetTextColor(dc, g.colors.text);
        DrawTextW(dc, value.c_str(), -1, &valueRect,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
        y += rowHeight;
    }
    SelectObject(dc, oldFont);
}

void UpdatePreviewButton(Pane* pane) {
    if (pane->showPreview) {
        SetPropW(pane->preview, L"checked", reinterpret_cast<HANDLE>(1));
    } else {
        RemovePropW(pane->preview, L"checked");
    }
    InvalidateRect(pane->preview, nullptr, FALSE);
}

void TogglePreview(Pane* pane) {
    pane->showPreview = !pane->showPreview;
    UpdatePreviewButton(pane);
    if (!pane->showPreview) {
        ClearPreview(pane);
    }
    LayoutPane(pane);
    if (pane->showPreview) {
        UpdatePreview(pane);
    }
    SaveSettings();
}

////////////////////////////////////////////////////////////////////////////////
// Comparing two files with the same name, side by side

constexpr WCHAR kCompareClass[] = L"DualPaneCompare";
constexpr UINT kCompareLoaded = WM_APP + 1;   // lParam: CompareSide*
constexpr UINT kCompareChecked = WM_APP + 2;  // wParam: generation, lParam:
                                              // filecheck::Compared
constexpr int kCompareRows = 7;

enum : int {
    ID_COMPARE_KEEP_BOTH = 1,
    ID_COMPARE_REPLACE,
    ID_COMPARE_SKIP,
    ID_COMPARE_ALL,
    ID_COMPARE_BACK,
};

using DetailList = std::vector<std::pair<std::wstring, std::wstring>>;

struct CompareSide {
    UINT generation = 0;
    int index = 0;
    HBITMAP bitmap = nullptr;
    std::wstring text;
    DetailList details;
    bool loaded = false;

    ~CompareSide() {
        if (bitmap) {
            DeleteObject(bitmap);
        }
    }
};

bool ReadSmallPicture(IWICImagingFactory* factory,
                      const std::wstring& path,
                      int maxSide,
                      std::vector<BYTE>& pixels,
                      SIZE& size,
                      UINT& width,
                      UINT& height);
bool IsComparablePhoto(const std::wstring& path);

// A photo itself, also where Windows only shows icons. None if it isn't one
// that can be read.
HBITMAP ReadPhotoBitmap(const std::wstring& path, int maxSide) {
    ComPtr<IWICImagingFactory> factory;
    std::vector<BYTE> pixels;
    SIZE size = {};
    UINT width = 0;
    UINT height = 0;
    if (!IsComparablePhoto(path) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.Put()))) ||
        !ReadSmallPicture(factory.Get(), path, maxSide, pixels, size, width,
                          height)) {
        return nullptr;
    }
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size.cx;
    info.bmiHeader.biHeight = -size.cy;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bitmap =
        CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap) {
        for (size_t i = 3; i < pixels.size(); i += 4) {
            pixels[i] = 255;  // Nothing is see-through
        }
        memcpy(bits, pixels.data(), pixels.size());
    }
    return bitmap;
}

// Reading files for the window happens in the background. This tells when
// it's done, because a file that's being read can't be moved.
struct CompareWork {
    std::atomic<bool> cancel{false};
    std::atomic<int> running{0};
};

struct CompareRow {
    std::wstring label;
    std::wstring value[2];
    int badge = -1;  // Which side has one
    std::wstring badgeText;
};

struct CompareDialog {
    const std::vector<Clash>* clashes = nullptr;
    std::vector<ConflictChoice>* choices = nullptr;
    std::wstring destinationName;
    bool move = false;

    HWND window = nullptr;
    HWND keepBoth = nullptr;
    HWND all = nullptr;
    HWND back = nullptr;
    HFONT nameFont = nullptr;
    size_t current = 0;
    bool forAll = false;
    UINT generation = 0;
    std::shared_ptr<CompareWork> work;
    std::unique_ptr<CompareSide> sides[2];
    WIN32_FILE_ATTRIBUTE_DATA info[2] = {};
    std::wstring type[2];
    bool folder[2] = {};
    std::wstring verdict;
    std::vector<CompareRow> rows;
    int previewSize = 0;
    bool accepted = false;
    bool done = false;
};

ULONGLONG CompareSize(const CompareDialog& dialog, int side) {
    return (static_cast<ULONGLONG>(dialog.info[side].nFileSizeHigh) << 32) |
           dialog.info[side].nFileSizeLow;
}

ULONGLONG CompareTime(const CompareDialog& dialog, int side) {
    const FILETIME& time = dialog.info[side].ftLastWriteTime;
    return (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) |
           time.dwLowDateTime;
}

// 0 for the left one, 1 for the right one, -1 for neither.
int CompareNewer(const CompareDialog& dialog) {
    // USB sticks keep times to 2 seconds.
    constexpr ULONGLONG kClose = 2 * 10000000ULL;
    ULONGLONG left = CompareTime(dialog, 0);
    ULONGLONG right = CompareTime(dialog, 1);
    return left > right + kClose ? 0 : right > left + kClose ? 1 : -1;
}

int CompareLarger(const CompareDialog& dialog) {
    ULONGLONG left = CompareSize(dialog, 0);
    ULONGLONG right = CompareSize(dialog, 1);
    return left > right ? 0 : right > left ? 1 : -1;
}

void BuildCompareRows(CompareDialog& dialog) {
    dialog.rows.clear();
    bool folders = dialog.folder[0] || dialog.folder[1];
    dialog.rows.push_back({L"Type", {dialog.type[0], dialog.type[1]}, -1, L""});
    if (!folders) {
        CompareRow size = {L"Size",
                           {FormatBytes(CompareSize(dialog, 0)),
                            FormatBytes(CompareSize(dialog, 1))},
                           CompareLarger(dialog),
                           L"Larger"};
        if (size.badge >= 0 && size.value[0] == size.value[1]) {
            // Too close to tell from the rounded sizes
            ULONGLONG gap = CompareSize(dialog, size.badge) -
                            CompareSize(dialog, 1 - size.badge);
            size.value[size.badge] += L" (+" + FormatBytes(gap) + L")";
        }
        dialog.rows.push_back(std::move(size));
    }
    dialog.rows.push_back({L"Modified",
                           {FormatFileTime(CompareTime(dialog, 0)),
                            FormatFileTime(CompareTime(dialog, 1))},
                           CompareNewer(dialog),
                           L"Newer"});
    // The other details, like dimensions, next to each other
    for (int side = 0; side < 2; side++) {
        if (!dialog.sides[side]) {
            continue;
        }
        for (const auto& [label, value] : dialog.sides[side]->details) {
            auto row = std::find_if(
                dialog.rows.begin(), dialog.rows.end(),
                [&](const CompareRow& r) { return r.label == label; });
            if (row != dialog.rows.end()) {
                if (row->value[side].empty()) {
                    row->value[side] = value;
                }
                continue;
            }
            CompareRow added;
            added.label = label;
            added.value[side] = value;
            dialog.rows.push_back(std::move(added));
        }
    }
    if (dialog.rows.size() > kCompareRows) {
        dialog.rows.resize(kCompareRows);
    }
}

// Has to be downloaded before it can be read, like some files in OneDrive.
bool IsOnlineOnly(DWORD attributes) {
    constexpr DWORD kRecallOnOpen = 0x00040000;
    constexpr DWORD kRecallOnDataAccess = 0x00400000;
    return attributes &
           (FILE_ATTRIBUTE_OFFLINE | kRecallOnOpen | kRecallOnDataAccess);
}

std::wstring CompareDifference(const CompareDialog& dialog) {
    int newer = CompareNewer(dialog);
    int larger = CompareLarger(dialog);
    if (newer < 0 && larger < 0) {
        return L"";
    }
    int side = newer >= 0 ? newer : larger;
    std::wstring text = side == 0 ? L" The one on the left is "
                                  : L" The one on the right is ";
    if (newer >= 0) {
        text += L"newer";
        if (larger >= 0) {
            text += larger == newer ? L" and larger" : L" but smaller";
        }
    } else {
        text += L"larger";
    }
    return text + L".";
}

void StopCompareWork(CompareDialog& dialog) {
    if (!dialog.work) {
        return;
    }
    dialog.work->cancel = true;
    // Making a picture of a large video can take a moment. Don't wait forever.
    HCURSOR old = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    for (int i = 0; dialog.work->running > 0 && i < 300; i++) {
        Sleep(10);
    }
    SetCursor(old);
    dialog.work.reset();
}

// Shows a pair of files and starts reading them.
void ShowClash(CompareDialog& dialog, size_t index) {
    if (dialog.work) {
        dialog.work->cancel = true;
    }
    dialog.current = index;
    dialog.generation++;
    const Clash& clash = (*dialog.clashes)[index];
    const std::wstring paths[2] = {clash.source, clash.destination};
    bool readable = true;
    for (int side = 0; side < 2; side++) {
        dialog.sides[side].reset();
        dialog.info[side] = {};
        GetFileAttributesExW(paths[side].c_str(), GetFileExInfoStandard,
                             &dialog.info[side]);
        DWORD attributes = dialog.info[side].dwFileAttributes;
        dialog.folder[side] = attributes & FILE_ATTRIBUTE_DIRECTORY;
        readable = readable && !IsOnlineOnly(attributes);
        SHFILEINFOW file = {};
        SHGetFileInfoW(paths[side].c_str(), attributes, &file, sizeof(file),
                       SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES);
        dialog.type[side] = file.szTypeName;
    }
    BuildCompareRows(dialog);

    bool check = false;
    if (dialog.folder[0] && dialog.folder[1]) {
        dialog.verdict =
            L"Replace puts everything in one folder. Files in it with the same "
            L"name are replaced.";
    } else if (dialog.folder[0] != dialog.folder[1]) {
        dialog.verdict = L"One is a folder and the other is a file.";
    } else if (CompareSize(dialog, 0) != CompareSize(dialog, 1)) {
        dialog.verdict = L"The files are different." + CompareDifference(dialog);
    } else if (!readable) {
        dialog.verdict = L"They have the same size." + CompareDifference(dialog);
    } else {
        dialog.verdict = L"Checking if they're the same...";
        check = true;
    }

    // Several at once can still be running, if someone clicks fast.
    auto work = std::make_shared<CompareWork>();
    if (dialog.work) {
        StopCompareWork(dialog);
    }
    dialog.work = work;
    HWND window = dialog.window;
    UINT generation = dialog.generation;
    int size = dialog.previewSize;
    for (int side = 0; side < 2; side++) {
        bool text = !dialog.folder[side] && readable &&
                    LooksLikeTextFile(PathFindExtensionW(paths[side].c_str()));
        bool photo = !dialog.folder[side] && readable;
        work->running++;
        std::thread([=, path = paths[side]] {
            HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            auto result = std::make_unique<CompareSide>();
            result->generation = generation;
            result->index = side;
            result->loaded = true;
            {
                ComPtr<IShellItem2> item;
                ComPtr<IShellItemImageFactory> factory;
                if (text && ReadTextPreview(path, result->text)) {
                    result->text.resize(
                        std::min<size_t>(result->text.size(), 6000));
                } else {
                    result->text.clear();
                }
                if (photo && !work->cancel) {
                    result->bitmap = ReadPhotoBitmap(path, size);
                }
                if (SUCCEEDED(SHCreateItemFromParsingName(
                        path.c_str(), nullptr, IID_PPV_ARGS(item.Put())))) {
                    if (result->text.empty() && !result->bitmap &&
                        !work->cancel &&
                        SUCCEEDED(item->QueryInterface(
                            IID_PPV_ARGS(factory.Put()))) &&
                        SUCCEEDED(factory->GetImage(
                            {size, size},
                            SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK,
                            &result->bitmap))) {
                        FixBitmapAlpha(result->bitmap);
                    }
                    if (!work->cancel) {
                        ReadPreviewDetails(item.Get(), result->details, false);
                    }
                }
            }
            if (SUCCEEDED(init)) {
                CoUninitialize();
            }
            if (!work->cancel &&
                PostMessageW(window, kCompareLoaded, 0,
                             reinterpret_cast<LPARAM>(result.get()))) {
                result.release();
            }
            work->running--;
        }).detach();
    }
    if (check) {
        work->running++;
        std::thread([=, a = paths[0], b = paths[1]] {
            filecheck::Comparison c =
                filecheck::CompareFiles(a, b, work->cancel, nullptr);
            if (!work->cancel) {
                PostMessageW(window, kCompareChecked, generation,
                             static_cast<LPARAM>(c.result));
            }
            work->running--;
        }).detach();
    }

    size_t left = dialog.clashes->size() - index - 1;
    if (left > 0) {
        std::wstring label =
            left == 1 ? L"Do the same for the other one"
                      : L"Do the same for the other " + std::to_wstring(left);
        SetWindowTextW(dialog.all, label.c_str());
    }
    ShowWindow(dialog.all, left > 0 ? SW_SHOWNA : SW_HIDE);
    InvalidateRect(dialog.window, nullptr, TRUE);
    SetFocus(dialog.keepBoth);
}

void ChooseInCompare(CompareDialog& dialog, ConflictChoice choice) {
    std::vector<ConflictChoice>& choices = *dialog.choices;
    choices[dialog.current] = choice;
    if (!dialog.forAll && dialog.current + 1 < choices.size()) {
        ShowClash(dialog, dialog.current + 1);
        return;
    }
    std::fill(choices.begin() + static_cast<ptrdiff_t>(dialog.current),
              choices.end(), choice);
    dialog.accepted = true;
    dialog.done = true;
}

int CompareButtonsTop(const RECT& client) {
    return client.bottom - S(18) - S(34);
}

void PaintCompareCard(CompareDialog& dialog, HDC dc, RECT card, int side) {
    COLORREF inside = g.dark ? g.colors.window : g.colors.editBackground;
    HBRUSH background = CreateSolidBrush(inside);
    HPEN pen = CreatePen(PS_INSIDEFRAME, 1, g.colors.border);
    HGDIOBJ oldBrush = SelectObject(dc, background);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    RoundRect(dc, card.left, card.top, card.right, card.bottom, S(12), S(12));
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(pen);
    DeleteObject(background);

    int pad = S(14);
    const Clash& clash = (*dialog.clashes)[dialog.current];
    std::wstring heading;
    if (side == 0) {
        std::wstring parent = ParentPath(clash.source);
        heading = std::wstring(dialog.move ? L"Moving from " : L"Copying from ") +
                  PathFindFileNameW(parent.c_str());
    } else {
        heading = L"Already in " + dialog.destinationName;
    }
    RECT title = {card.left + pad, card.top + S(10), card.right - pad,
                  card.top + S(10) + g.textHeight + S(4)};
    HGDIOBJ oldFont = SelectObject(dc, g.boldFont);
    SetTextColor(dc, g.colors.text);
    DrawTextW(dc, heading.c_str(), -1, &title,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                  DT_NOPREFIX);
    SelectObject(dc, g.textFont);

    int rowHeight = g.textHeight + S(6);
    int rowsTop = card.bottom - S(10) -
                  std::max(4, static_cast<int>(dialog.rows.size())) * rowHeight;
    RECT area = {card.left + pad, title.bottom + S(8), card.right - pad,
                 rowsTop - S(10)};
    const CompareSide* loaded = dialog.sides[side].get();
    if (!loaded) {
        SetTextColor(dc, g.colors.subtle);
        DrawTextW(dc, L"Loading...", -1, &area,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (!loaded->text.empty()) {
        SelectObject(dc, g.monoFont);
        SetTextColor(dc, g.colors.text);
        int saved = SaveDC(dc);
        IntersectClipRect(dc, area.left, area.top, area.right, area.bottom);
        DrawTextW(dc, loaded->text.c_str(), -1, &area,
                  DT_LEFT | DT_NOPREFIX | DT_EXPANDTABS);
        RestoreDC(dc, saved);
        SelectObject(dc, g.textFont);
    } else if (loaded->bitmap) {
        BITMAP info = {};
        GetObjectW(loaded->bitmap, sizeof(info), &info);
        int width = info.bmWidth;
        int height = std::abs(info.bmHeight);
        int areaWidth = area.right - area.left;
        int areaHeight = area.bottom - area.top;
        if (width > 0 && height > 0 && areaWidth > 0 && areaHeight > 0) {
            double scale = std::min({1.0, areaWidth / static_cast<double>(width),
                                     areaHeight / static_cast<double>(height)});
            int drawWidth = std::max(1, static_cast<int>(width * scale));
            int drawHeight = std::max(1, static_cast<int>(height * scale));
            HDC memory = CreateCompatibleDC(dc);
            HGDIOBJ old = SelectObject(memory, loaded->bitmap);
            SetStretchBltMode(dc, HALFTONE);
            BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            AlphaBlend(dc, area.left + (areaWidth - drawWidth) / 2,
                       area.top + (areaHeight - drawHeight) / 2, drawWidth,
                       drawHeight, memory, 0, 0, width, height, blend);
            SelectObject(memory, old);
            DeleteDC(memory);
        }
    }

    int y = rowsTop;
    int labelWidth = std::min<int>(S(110), (card.right - card.left) / 3);
    for (const CompareRow& row : dialog.rows) {
        RECT label = {card.left + pad, y, card.left + pad + labelWidth,
                      y + rowHeight};
        RECT value = {label.right + S(8), y, card.right - pad, y + rowHeight};
        constexpr UINT kLine = DT_LEFT | DT_VCENTER | DT_SINGLELINE |
                               DT_END_ELLIPSIS | DT_NOPREFIX;
        SetTextColor(dc, g.colors.subtle);
        DrawTextW(dc, row.label.c_str(), -1, &label, kLine);
        SetTextColor(dc, g.colors.text);
        bool badge = row.badge == side;
        int badgeWidth = 0;
        if (badge) {
            badgeWidth = MeasureLine(g.textFont, row.badgeText).cx + S(14);
            value.right -= badgeWidth + S(8);
        }
        std::wstring text = row.value[side].empty() ? L"\x2013" : row.value[side];
        DrawTextW(dc, text.c_str(), -1, &value, kLine);
        if (badge) {
            int left = std::min<int>(
                value.left + MeasureLine(g.textFont, text).cx + S(8),
                value.right + S(8));
            RECT chip = {left, y + S(1), left + badgeWidth, y + rowHeight - S(1)};
            HBRUSH fill = CreateSolidBrush(
                MixColors(inside, g.colors.accent, 0.25));
            HGDIOBJ previousBrush = SelectObject(dc, fill);
            HGDIOBJ previousPen = SelectObject(dc, GetStockObject(NULL_PEN));
            RoundRect(dc, chip.left, chip.top, chip.right + 1, chip.bottom + 1,
                      S(8), S(8));
            SelectObject(dc, previousPen);
            SelectObject(dc, previousBrush);
            DeleteObject(fill);
            DrawTextW(dc, row.badgeText.c_str(), -1, &chip,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        y += rowHeight;
    }
    SelectObject(dc, oldFont);
}

// Where the cards go. The text above them takes two lines.
void CompareCards(const RECT& client, RECT cards[2]) {
    int margin = S(20);
    int gap = S(14);
    int top = S(16) + g.textHeight * 4 / 3 + S(8) + g.textHeight + S(16);
    int bottom = CompareButtonsTop(client) - S(16);
    int width = (client.right - 2 * margin - gap) / 2;
    cards[0] = {margin, top, margin + width, bottom};
    cards[1] = {client.right - margin - width, top, client.right - margin,
                bottom};
}

void PaintCompare(CompareDialog& dialog, HDC target, const RECT& rc) {
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, std::max(1L, rc.right),
                                            std::max(1L, rc.bottom));
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    FillRect(dc, &rc, g.barBrush);
    SetBkMode(dc, TRANSPARENT);
    int margin = S(20);
    size_t count = dialog.clashes->size();
    int nameHeight = g.textHeight * 4 / 3 + S(4);
    RECT name = {margin, S(16), rc.right - margin, S(16) + nameHeight};
    HGDIOBJ oldFont = SelectObject(dc, g.textFont);
    if (count > 1) {
        std::wstring place = std::to_wstring(dialog.current + 1) + L" of " +
                             std::to_wstring(count);
        SetTextColor(dc, g.colors.subtle);
        DrawTextW(dc, place.c_str(), -1, &name,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        name.right -= MeasureLine(g.textFont, place).cx + S(16);
    }
    SelectObject(dc, dialog.nameFont);
    SetTextColor(dc, g.colors.text);
    const Clash& clash = (*dialog.clashes)[dialog.current];
    DrawTextW(dc, PathFindFileNameW(clash.source.c_str()), -1, &name,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                  DT_NOPREFIX);
    SelectObject(dc, g.textFont);
    RECT verdict = {margin, name.bottom + S(4), rc.right - margin,
                    name.bottom + S(4) + g.textHeight + S(4)};
    SetTextColor(dc, g.colors.subtle);
    DrawTextW(dc, dialog.verdict.c_str(), -1, &verdict,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                  DT_NOPREFIX);
    RECT cards[2];
    CompareCards(rc, cards);
    for (int side = 0; side < 2; side++) {
        PaintCompareCard(dialog, dc, cards[side], side);
    }
    SelectObject(dc, oldFont);
    BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

LRESULT CALLBACK CompareWndProc(HWND hWnd,
                                UINT uMsg,
                                WPARAM wParam,
                                LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog = reinterpret_cast<CompareDialog*>(
        GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            PaintCompare(*dialog, dc, rc);
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_DRAWITEM:
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;

        case WM_SETFOCUS:
            // Back from another program
            SetFocus(dialog->keepBoth);
            return 0;

        case kCompareLoaded: {
            std::unique_ptr<CompareSide> side(
                reinterpret_cast<CompareSide*>(lParam));
            if (side->generation == dialog->generation) {
                int index = side->index;
                dialog->sides[index] = std::move(side);
                BuildCompareRows(*dialog);
                InvalidateRect(hWnd, nullptr, FALSE);
            }
            return 0;
        }

        case kCompareChecked:
            if (wParam == dialog->generation) {
                switch (static_cast<filecheck::Compared>(lParam)) {
                    case filecheck::Compared::Same:
                        dialog->verdict = L"These two files are exactly the same.";
                        break;
                    case filecheck::Compared::SameFile:
                        dialog->verdict =
                            L"These are two names for one and the same file.";
                        break;
                    case filecheck::Compared::Failed:
                        dialog->verdict =
                            L"Couldn't read them to check if they're the same.";
                        break;
                    default:
                        dialog->verdict = L"The files are different." +
                                          CompareDifference(*dialog);
                }
                InvalidateRect(hWnd, nullptr, FALSE);
            }
            return 0;

        case WM_COMMAND:
            if (HIWORD(wParam) != BN_CLICKED) {
                break;
            }
            switch (LOWORD(wParam)) {
                case ID_COMPARE_KEEP_BOTH:
                    ChooseInCompare(*dialog, ConflictChoice::KeepBoth);
                    return 0;
                case ID_COMPARE_REPLACE:
                    ChooseInCompare(*dialog, ConflictChoice::Replace);
                    return 0;
                case ID_COMPARE_SKIP:
                    ChooseInCompare(*dialog, ConflictChoice::Skip);
                    return 0;
                case ID_COMPARE_ALL:
                    dialog->forAll = !dialog->forAll;
                    SetPropW(dialog->all, L"glyph",
                             reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(
                                 dialog->forAll ? 0xE73A : 0xE739)));
                    InvalidateRect(dialog->all, nullptr, FALSE);
                    return 0;
                case ID_COMPARE_BACK:
                    if (dialog->current > 0) {
                        ShowClash(*dialog, dialog->current - 1);
                    } else {
                        dialog->done = true;
                    }
                    return 0;
            }
            break;

        case WM_CLOSE:
            dialog->done = true;
            return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// Shows them side by side, one pair at a time, and asks what to do with each.
// False to go back to the question before it.
bool CompareClashes(const std::vector<Clash>& clashes,
                    const std::wstring& destinationName,
                    bool move,
                    std::vector<ConflictChoice>& choices) {
    if (clashes.empty()) {
        return false;
    }
    choices.assign(clashes.size(), ConflictChoice::Skip);
    CompareDialog dialog;
    dialog.clashes = &clashes;
    dialog.choices = &choices;
    dialog.destinationName = destinationName;
    dialog.move = move;

    LOGFONTW font = {};
    GetObjectW(g.textFont, sizeof(font), &font);
    font.lfHeight = font.lfHeight * 4 / 3;
    font.lfWeight = FW_SEMIBOLD;
    dialog.nameFont = CreateFontIndirectW(&font);

    // Large enough to see the pictures, but inside the screen
    RECT owner;
    GetWindowRect(g.main, &owner);
    MONITORINFO monitor = {sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(g.main, MONITOR_DEFAULTTONEAREST),
                    &monitor);
    const RECT& work = monitor.rcWork;
    int width = std::clamp<int>((owner.right - owner.left) * 7 / 10, S(760),
                                S(1300));
    int height = std::clamp<int>((owner.bottom - owner.top) * 8 / 10, S(560),
                                 S(900));
    width = std::min<int>(width, work.right - work.left);
    height = std::min<int>(height, work.bottom - work.top);
    int x = std::clamp<int>(
        owner.left + (owner.right - owner.left - width) / 2, work.left,
        work.right - width);
    int y = std::clamp<int>(
        owner.top + (owner.bottom - owner.top - height) / 2, work.top,
        work.bottom - height);
    dialog.window = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kCompareClass, L"Compare",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, x, y, width,
        height, g.main, nullptr, g.instance, &dialog);
    if (!dialog.window) {
        DeleteObject(dialog.nameFont);
        return false;
    }
    BOOL dark = g.dark;
    DwmSetWindowAttribute(dialog.window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                          sizeof(dark));

    RECT client;
    GetClientRect(dialog.window, &client);
    int top = CompareButtonsTop(client);
    auto add = [&](int id, WCHAR glyph, PCWSTR label, PCWSTR tooltip) {
        HWND button = CreateButton(dialog.window, id, glyph, label, tooltip);
        SetWindowLongPtrW(button, GWL_STYLE,
                          GetWindowLongPtrW(button, GWL_STYLE) | WS_TABSTOP);
        return button;
    };
    dialog.keepBoth = add(ID_COMPARE_KEEP_BOTH, kGlyphCopy, L"Keep both",
                          L"Add a number to the new one's name");
    SetPropW(dialog.keepBoth, L"primary", reinterpret_cast<HANDLE>(1));
    HWND replace = add(ID_COMPARE_REPLACE, 0xE73E, L"Replace",
                       L"The left one takes the place of the right one");
    HWND skip = add(ID_COMPARE_SKIP, 0xE7A7, L"Skip",
                    L"Leave both where they are");
    dialog.all = add(ID_COMPARE_ALL, 0xE739, L"Do the same for the other 9999",
                     nullptr);
    dialog.back = add(ID_COMPARE_BACK, kGlyphBack, L"Back", nullptr);
    int right = client.right - S(20);
    for (HWND button : {skip, replace, dialog.keepBoth}) {
        int buttonWidth = std::max(LabelButtonWidth(button), S(96));
        right -= buttonWidth;
        SetWindowPos(button, nullptr, right, top, buttonWidth, S(34),
                     SWP_NOZORDER | SWP_NOACTIVATE);
        right -= S(8);
    }
    int left = S(20);
    for (HWND button : {dialog.back, dialog.all}) {
        int buttonWidth = LabelButtonWidth(button);
        SetWindowPos(button, nullptr, left, top, buttonWidth, S(34),
                     SWP_NOZORDER | SWP_NOACTIVATE);
        left += buttonWidth + S(8);
    }
    RECT cards[2];
    CompareCards(client, cards);
    dialog.previewSize = std::clamp<int>(
        std::max(cards[0].right - cards[0].left, cards[0].bottom - cards[0].top),
        S(96), 1600);

    EnableWindow(g.main, FALSE);
    ShowWindow(dialog.window, SW_SHOW);
    ShowClash(dialog, 0);

    MSG msg = {};
    bool quit = false;
    while (!dialog.done) {
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {
            quit = true;
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            IsChild(dialog.window, msg.hwnd)) {
            // Holding it down mustn't answer for one file after another.
            if (!(HIWORD(msg.lParam) & KF_REPEAT)) {
                SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
            }
            continue;
        }
        if (IsDialogMessageW(dialog.window, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    StopCompareWork(dialog);
    MSG late;
    while (PeekMessageW(&late, dialog.window, kCompareLoaded, kCompareLoaded,
                        PM_REMOVE)) {
        delete reinterpret_cast<CompareSide*>(late.lParam);
    }
    EnableWindow(g.main, TRUE);
    DestroyWindow(dialog.window);
    DeleteObject(dialog.nameFont);
    SetActiveWindow(g.main);
    if (quit) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        return false;
    }
    return dialog.accepted;
}

////////////////////////////////////////////////////////////////////////////////
// Simple dark-aware message box: a heading, some text and a row of buttons.
// It can also show progress while background work runs (see `start`).

constexpr UINT kDialogFinish = WM_APP + 10;    // wParam: the result
constexpr UINT kDialogProgress = WM_APP + 11;  // wParam: percent done
constexpr UINT kDialogCount = WM_APP + 14;     // wParam: files so far
constexpr int kDialogFinished = 1000;

struct DialogButton {
    WCHAR glyph;
    std::wstring label;
};

struct MessageDialog {
    std::wstring heading;
    std::wstring body;
    std::wstring progressBody;  // Shown with " 42%" after it once progress comes
    std::vector<DialogButton> buttons;
    int defaultButton = 0;
    int width = 480;
    std::function<void(HWND)> start;  // Called once the dialog is showing
    std::wstring* text = nullptr;     // Asks for this, if set

    HWND window = nullptr;
    HWND textBox = nullptr;
    RECT textRect = {};
    std::vector<HWND> buttonWindows;
    HFONT headingFont = nullptr;
    RECT headingRect = {};
    RECT bodyRect = {};
    int result = -1;
    bool done = false;
};

void PaintTextBox(HDC dc, RECT box);
HWND CreateTextBox(HWND parent, int id, PCWSTR cue, DWORD extraStyle);
void PlaceTextBox(HWND edit, RECT box);

LRESULT CALLBACK MessageWndProc(HWND hWnd,
                                UINT uMsg,
                                WPARAM wParam,
                                LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog = reinterpret_cast<MessageDialog*>(
        GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            FillRect(dc, &rc, g.barBrush);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, g.colors.text);
            HGDIOBJ oldFont = SelectObject(dc, dialog->headingFont);
            RECT heading = dialog->headingRect;
            DrawTextW(dc, dialog->heading.c_str(), -1, &heading,
                      DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
            SelectObject(dc, g.textFont);
            RECT body = dialog->bodyRect;
            DrawTextW(dc, dialog->body.c_str(), -1, &body,
                      DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
            SelectObject(dc, oldFont);
            if (dialog->textBox) {
                PaintTextBox(dc, dialog->textRect);
            }
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, g.colors.text);
            SetBkColor(dc, g.colors.editBackground);
            return reinterpret_cast<LRESULT>(g.editBrush);
        }

        case WM_DRAWITEM:
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;

        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED && LOWORD(wParam) >= 1 &&
                LOWORD(wParam) <= dialog->buttons.size()) {
                dialog->result = LOWORD(wParam) - 1;
                dialog->done = true;
                return 0;
            }
            break;

        case kDialogFinish:
            dialog->result = static_cast<int>(wParam);
            dialog->done = true;
            return 0;

        case kDialogCount:
            dialog->body = dialog->progressBody + L" " + std::to_wstring(wParam);
            InvalidateRect(hWnd, &dialog->bodyRect, FALSE);
            return 0;

        case kDialogProgress:
            dialog->body = dialog->progressBody + L" " +
                           std::to_wstring(static_cast<int>(wParam)) + L"%";
            InvalidateRect(hWnd, &dialog->bodyRect, FALSE);
            return 0;

        case WM_CLOSE:
            dialog->result = -1;
            dialog->done = true;
            return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// Returns the index of the button clicked, -1 for Esc or the close box, or
// what background work sent with kDialogFinish.
int ShowMessageDialog(MessageDialog& dialog) {
    LOGFONTW headingFont = {};
    GetObjectW(g.textFont, sizeof(headingFont), &headingFont);
    headingFont.lfHeight = headingFont.lfHeight * 4 / 3;
    headingFont.lfWeight = FW_SEMIBOLD;
    dialog.headingFont = CreateFontIndirectW(&headingFont);

    int margin = S(24);
    int width = S(dialog.width);
    int textWidth = width - 2 * margin;
    int y = margin;
    int headingHeight =
        MeasureTextHeight(dialog.headingFont, dialog.heading, textWidth);
    dialog.headingRect = {margin, y, margin + textWidth, y + headingHeight};
    y += headingHeight + S(10);
    std::wstring longest = dialog.progressBody.empty()
                               ? dialog.body
                               : dialog.progressBody + L" 100%";
    if (dialog.body.size() > longest.size()) {
        longest = dialog.body;
    }
    int bodyHeight = MeasureTextHeight(g.textFont, longest, textWidth);
    dialog.bodyRect = {margin, y, margin + textWidth, y + bodyHeight};
    if (dialog.text) {
        y += bodyHeight + S(12);
        dialog.textRect = {margin, y, margin + textWidth, y + S(34)};
        y += S(34) + S(22);
    } else {
        y += bodyHeight + S(22);
    }
    int buttonsTop = y;
    y += S(34) + margin;

    RECT frame = {0, 0, width, y};
    AdjustWindowRectExForDpi(&frame, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE,
                             WS_EX_DLGMODALFRAME, g.dpi);
    int frameWidth = frame.right - frame.left;
    int frameHeight = frame.bottom - frame.top;
    RECT owner;
    GetWindowRect(g.main, &owner);
    int x = owner.left + (owner.right - owner.left - frameWidth) / 2;
    int top = owner.top + (owner.bottom - owner.top - frameHeight) / 3;

    dialog.window = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kMessageClass, kAppName,
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, x, top,
        frameWidth, frameHeight, g.main, nullptr, g.instance, &dialog);
    if (!dialog.window) {
        DeleteObject(dialog.headingFont);
        return -1;
    }
    BOOL dark = g.dark;
    DwmSetWindowAttribute(dialog.window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                          sizeof(dark));

    if (dialog.text) {
        constexpr int kTextBox = 100;
        dialog.textBox = CreateTextBox(dialog.window, kTextBox, nullptr, 0);
        PlaceTextBox(dialog.textBox, dialog.textRect);
        SendMessageW(dialog.textBox, EM_SETLIMITTEXT, 100, 0);
        SetWindowTextW(dialog.textBox, dialog.text->c_str());
        SendMessageW(dialog.textBox, EM_SETSEL, 0, -1);
    }

    // Buttons, right-aligned, in order.
    std::vector<int> widths;
    int total = 0;
    for (size_t i = 0; i < dialog.buttons.size(); i++) {
        HWND button =
            CreateButton(dialog.window, static_cast<int>(i + 1),
                         dialog.buttons[i].glyph,
                         dialog.buttons[i].label.c_str(), nullptr);
        SetWindowLongPtrW(button, GWL_STYLE,
                          GetWindowLongPtrW(button, GWL_STYLE) | WS_TABSTOP);
        if (static_cast<int>(i) == dialog.defaultButton &&
            dialog.buttons.size() > 1) {
            SetPropW(button, L"primary", reinterpret_cast<HANDLE>(1));
        }
        dialog.buttonWindows.push_back(button);
        widths.push_back(std::max(LabelButtonWidth(button), S(90)));
        total += widths.back() + S(8);
    }
    int bx = width - margin - (total - S(8));
    for (size_t i = 0; i < dialog.buttonWindows.size(); i++) {
        SetWindowPos(dialog.buttonWindows[i], nullptr, bx, buttonsTop,
                     widths[i], S(34), SWP_NOZORDER | SWP_NOACTIVATE);
        bx += widths[i] + S(8);
    }

    EnableWindow(g.main, FALSE);
    ShowWindow(dialog.window, SW_SHOW);
    if (dialog.textBox) {
        SetFocus(dialog.textBox);
    } else if (dialog.defaultButton >= 0 &&
        dialog.defaultButton < static_cast<int>(dialog.buttonWindows.size())) {
        SetFocus(dialog.buttonWindows[dialog.defaultButton]);
    }
    if (dialog.start) {
        dialog.start(dialog.window);
    }

    MSG msg = {};
    bool quit = false;
    while (!dialog.done) {
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {
            quit = true;
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            dialog.result = -1;
            dialog.done = true;
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            IsChild(dialog.window, msg.hwnd)) {
            SendMessageW(msg.hwnd == dialog.textBox
                             ? dialog.buttonWindows[dialog.defaultButton]
                             : msg.hwnd,
                         BM_CLICK, 0, 0);
            continue;
        }
        if (IsDialogMessageW(dialog.window, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (dialog.textBox) {
        WCHAR text[128];
        GetWindowTextW(dialog.textBox, text, ARRAYSIZE(text));
        *dialog.text = text;
    }
    EnableWindow(g.main, TRUE);
    DestroyWindow(dialog.window);
    DeleteObject(dialog.headingFont);
    SetActiveWindow(g.main);
    if (quit) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        return -1;
    }
    return dialog.result;
}

int ShowMessage(const std::wstring& heading,
                const std::wstring& body,
                std::vector<DialogButton> buttons,
                int defaultButton = 0) {
    MessageDialog dialog;
    dialog.heading = heading;
    dialog.body = body;
    dialog.buttons = std::move(buttons);
    dialog.defaultButton = defaultButton;
    return ShowMessageDialog(dialog);
}

////////////////////////////////////////////////////////////////////////////////
// Updates: DualPane asks GitHub for the latest release, and can download it,
// check it and replace itself.

constexpr WCHAR kLatestReleaseApi[] =
    L"https://api.github.com/repos/briankass/DualPane/releases/latest";
constexpr WCHAR kReleasesPage[] =
    L"https://github.com/briankass/DualPane/releases";
constexpr WCHAR kRepositoryPage[] = L"https://github.com/briankass/DualPane";
constexpr WCHAR kGlyphDownload = 0xE896;
constexpr WCHAR kGlyphGlobe = 0xE774;
constexpr WCHAR kGlyphCheck = 0xE73E;
constexpr WCHAR kGlyphClose = 0xE711;

// Asks for a name, starting with the one given. False if cancelled.
bool AskName(const std::wstring& heading,
             const std::wstring& body,
             std::wstring& name) {
    std::wstring text = name;
    MessageDialog dialog;
    dialog.heading = heading;
    dialog.body = body;
    dialog.text = &text;
    dialog.buttons = {{kGlyphCheck, L"Rename"}, {kGlyphClose, L"Cancel"}};
    if (ShowMessageDialog(dialog) != 0) {
        return false;
    }
    StrTrimW(text.data(), L" \t");
    name = text.c_str();
    return true;
}

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif

std::wstring Widen(const std::string& text) {
    if (text.empty()) {
        return L"";
    }
    int count = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                    static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(count, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        result.data(), count);
    return result;
}

std::string Narrow(const std::wstring& text) {
    if (text.empty()) {
        return "";
    }
    int count = WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                    static_cast<int>(text.size()), nullptr, 0,
                                    nullptr, nullptr);
    std::string result(count, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        result.data(), count, nullptr, nullptr);
    return result;
}

std::wstring ExePath() {
    std::wstring path(32768, L'\0');
    DWORD length = GetModuleFileNameW(nullptr, path.data(),
                                      static_cast<DWORD>(path.size()));
    path.resize(length);
    return path;
}

// "3.1.0", from a program's version information.
std::wstring FileVersionOf(const std::wstring& path) {
    DWORD handle = 0;
    DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (!size) {
        return L"";
    }
    std::vector<BYTE> data(size);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT length = 0;
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data()) ||
        !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info),
                        &length) ||
        !info || length < sizeof(*info)) {
        return L"";
    }
    return std::to_wstring(HIWORD(info->dwFileVersionMS)) + L"." +
           std::to_wstring(LOWORD(info->dwFileVersionMS)) + L"." +
           std::to_wstring(HIWORD(info->dwFileVersionLS));
}

const std::wstring& AppVersion() {
    static const std::wstring version = [] {
        std::wstring v = FileVersionOf(ExePath());
        return v.empty() ? std::wstring(L"0.0.0") : v;
    }();
    return version;
}

// "3.1" for "3.1.0", for showing to people.
std::wstring ShortVersion(std::wstring version) {
    while (version.size() > 2 &&
           version.compare(version.size() - 2, 2, L".0") == 0 &&
           std::count(version.begin(), version.end(), L'.') > 1) {
        version.resize(version.size() - 2);
    }
    return version;
}

struct WinHttpHandle {
    HINTERNET h = nullptr;
    WinHttpHandle() = default;
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    ~WinHttpHandle() {
        if (h) {
            WinHttpCloseHandle(h);
        }
    }
};

std::wstring NetworkErrorText(DWORD error) {
    switch (error) {
        case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        case ERROR_WINHTTP_CANNOT_CONNECT:
        case ERROR_WINHTTP_CONNECTION_ERROR:
            return L"DualPane couldn't reach GitHub. Check your internet "
                   L"connection and try again.";
        case ERROR_WINHTTP_TIMEOUT:
            return L"GitHub took too long to answer. Try again in a moment.";
        case ERROR_WINHTTP_SECURE_FAILURE:
            return L"The secure connection to GitHub couldn't be verified, so "
                   L"DualPane stopped. A work or school network may be "
                   L"blocking it.";
    }
    return L"Windows reported network error " + std::to_wstring(error) + L".";
}

// Downloads an https address. Progress (0-100) is posted to progressWindow.
bool HttpGet(const std::wstring& url,
             PCWSTR headers,
             size_t maxBytes,
             int64_t expectedSize,
             const std::atomic<bool>* cancel,
             HWND progressWindow,
             std::string& body,
             std::wstring& error) {
    body.clear();
    URL_COMPONENTS parts = {};
    parts.dwStructSize = sizeof(parts);
    std::vector<WCHAR> host(256);
    std::vector<WCHAR> path(4096);
    std::vector<WCHAR> extra(2048);
    parts.lpszHostName = host.data();
    parts.dwHostNameLength = static_cast<DWORD>(host.size());
    parts.lpszUrlPath = path.data();
    parts.dwUrlPathLength = static_cast<DWORD>(path.size());
    parts.lpszExtraInfo = extra.data();
    parts.dwExtraInfoLength = static_cast<DWORD>(extra.size());
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) ||
        parts.nScheme != INTERNET_SCHEME_HTTPS) {
        error = L"The download address isn't a secure (https) address.";
        return false;
    }
    std::wstring hostName(host.data(), parts.dwHostNameLength);
    std::wstring object = std::wstring(path.data(), parts.dwUrlPathLength) +
                          std::wstring(extra.data(), parts.dwExtraInfoLength);

    std::wstring agent = L"DualPane/" + AppVersion();
    WinHttpHandle session;
    session.h = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) {
        session.h = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS,
                                0);
    }
    if (!session.h) {
        error = NetworkErrorText(GetLastError());
        return false;
    }
    WinHttpSetTimeouts(session.h, 15000, 15000, 15000, 30000);

    WinHttpHandle connection;
    connection.h = WinHttpConnect(session.h, hostName.c_str(), parts.nPort, 0);
    WinHttpHandle request;
    if (connection.h) {
        request.h = WinHttpOpenRequest(connection.h, L"GET", object.c_str(),
                                       nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES,
                                       WINHTTP_FLAG_SECURE);
    }
    if (!request.h ||
        !WinHttpSendRequest(request.h, headers, static_cast<DWORD>(-1),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        error = NetworkErrorText(GetLastError());
        return false;
    }

    DWORD status = 0;
    DWORD size = sizeof(status);
    WinHttpQueryHeaders(request.h,
                        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                        WINHTTP_NO_HEADER_INDEX);
    if (status != 200) {
        if (status == 403 || status == 429) {
            error = L"GitHub is limiting requests right now. Try again later.";
        } else if (status == 404) {
            error = L"GitHub didn't find DualPane's releases. The DualPane "
                    L"repository on GitHub may be private, or the releases "
                    L"may have moved.";
        } else {
            error = L"GitHub answered with an error (" +
                    std::to_wstring(status) + L").";
        }
        return false;
    }

    int lastPercent = -1;
    while (true) {
        if (cancel && *cancel) {
            error = L"Cancelled.";
            return false;
        }
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available)) {
            error = NetworkErrorText(GetLastError());
            return false;
        }
        if (available == 0) {
            break;
        }
        if (body.size() + available > maxBytes) {
            error = L"The download is much larger than expected, so DualPane "
                    L"stopped.";
            return false;
        }
        size_t offset = body.size();
        body.resize(offset + available);
        DWORD read = 0;
        if (!WinHttpReadData(request.h, body.data() + offset, available,
                             &read)) {
            error = NetworkErrorText(GetLastError());
            return false;
        }
        body.resize(offset + read);
        if (progressWindow && expectedSize > 0) {
            int percent = static_cast<int>(std::min<int64_t>(
                100, static_cast<int64_t>(body.size()) * 100 / expectedSize));
            if (percent != lastPercent) {
                lastPercent = percent;
                PostMessageW(progressWindow, kDialogProgress, percent, 0);
            }
        }
    }
    return true;
}

std::string Sha256Hex(const std::string& data) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    UCHAR digest[32] = {};
    bool ok =
        BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM,
                                    nullptr, 0) == 0 &&
        BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) == 0 &&
        BCryptHashData(hash,
                       reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
                       static_cast<ULONG>(data.size()), 0) == 0 &&
        BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0;
    if (hash) {
        BCryptDestroyHash(hash);
    }
    if (algorithm) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
    }
    if (!ok) {
        return "";
    }
    static const char kHex[] = "0123456789abcdef";
    std::string hex;
    for (UCHAR byte : digest) {
        hex += kHex[byte >> 4];
        hex += kHex[byte & 15];
    }
    return hex;
}

struct UpdateCheck {
    std::atomic<bool> cancel{false};
    bool ok = false;
    update::ReleaseInfo release;
    std::wstring error;
};

void RunUpdateCheck(UpdateCheck& check) {
    std::string body;
    if (!HttpGet(kLatestReleaseApi,
                 L"Accept: application/vnd.github+json\r\n"
                 L"X-GitHub-Api-Version: 2022-11-28",
                 4 * 1024 * 1024, 0, &check.cancel, nullptr, body,
                 check.error)) {
        return;
    }
    if (!update::ParseLatestRelease(body, check.release)) {
        check.error = L"GitHub's answer didn't look like a DualPane release.";
        return;
    }
    check.ok = true;
}

bool IsNewer(const update::ReleaseInfo& release) {
    return update::VersionLess(Narrow(AppVersion()), release.version);
}

update::ReleaseInfo g_availableRelease;

void ShowUpdateButton(const update::ReleaseInfo& release) {
    g_availableRelease = release;
    std::wstring label = L"Update to " + ShortVersion(Widen(release.version));
    SetWindowTextW(g.updateButton, label.c_str());
    ShowWindow(g.updateButton, SW_SHOW);
    LayoutMain();
}

std::shared_ptr<UpdateCheck> g_startupCheck;

void StartStartupUpdateCheck() {
    g_startupCheck = std::make_shared<UpdateCheck>();
    auto check = g_startupCheck;
    HWND window = g.main;
    std::thread([check, window]() {
        Sleep(3000);  // Let DualPane finish starting first
        RunUpdateCheck(*check);
        PostMessageW(window, kStartupUpdateChecked, 0, 0);
    }).detach();
}

void OnStartupUpdateCheck() {
    // Quiet: no messages if it failed; just the button if there's news.
    if (g_startupCheck && g_startupCheck->ok &&
        IsNewer(g_startupCheck->release)) {
        ShowUpdateButton(g_startupCheck->release);
    }
    g_startupCheck.reset();
}

void OpenUrl(PCWSTR url) {
    ShellExecuteW(g.main, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
}

// Removes what an earlier update left behind. The old copy may still be
// closing for a moment, so this retries in the background.
void CleanUpAfterUpdate() {
    std::wstring exe = ExePath();
    std::wstring old = exe + L".old";
    std::wstring partial = exe + L".new";
    if (GetFileAttributesW(old.c_str()) == INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesW(partial.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return;
    }
    std::thread([old, partial]() {
        for (int i = 0; i < 20; i++) {
            DeleteFileW(partial.c_str());
            if (DeleteFileW(old.c_str()) ||
                GetLastError() == ERROR_FILE_NOT_FOUND) {
                return;
            }
            Sleep(500);
        }
    }).detach();
}

bool MoveWithRetry(const std::wstring& from, const std::wstring& to) {
    // Antivirus programs often look at a new .exe for a moment.
    for (int i = 0; i < 15; i++) {
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            return true;
        }
        Sleep(200);
    }
    return false;
}

void RestartUpdatedApp() {
    std::wstring exe = ExePath();
    std::wstring folder = exe.substr(0, exe.find_last_of(L'\\'));
    std::wstring commandLine = L"\"" + exe + L"\"";
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {};
    if (CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
                       0, nullptr, folder.c_str(), &startup, &process)) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
}

struct UpdateDownload {
    std::atomic<bool> cancel{false};
    std::wstring error;
};

// Downloads the new DualPane.exe next to this one as DualPane.exe.new, after
// checking that it's the file GitHub lists for the release.
void RunUpdateDownload(UpdateDownload& download,
                       const update::ReleaseInfo& release,
                       const std::wstring& newPath,
                       HWND progressWindow) {
    std::string data;
    if (!HttpGet(Widen(release.exeUrl), L"Accept: application/octet-stream",
                 64 * 1024 * 1024, release.exeSize, &download.cancel,
                 progressWindow, data, download.error)) {
        return;
    }
    if (release.exeSize > 0 &&
        static_cast<int64_t>(data.size()) != release.exeSize) {
        download.error = L"The download was incomplete. Try again.";
        return;
    }
    if (!release.exeSha256.empty() && Sha256Hex(data) != release.exeSha256) {
        download.error = L"The downloaded file doesn't match the checksum "
                         L"GitHub lists for it, so DualPane didn't use it.";
        return;
    }
    if (data.size() < 2 || data[0] != 'M' || data[1] != 'Z') {
        download.error = L"The downloaded file isn't a Windows program.";
        return;
    }
    if (download.cancel) {
        return;
    }

    HANDLE file = CreateFileW(newPath.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        download.error =
            L"DualPane couldn't save the new version next to itself.";
        return;
    }
    DWORD written = 0;
    bool ok = WriteFile(file, data.data(), static_cast<DWORD>(data.size()),
                        &written, nullptr) &&
              written == data.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(newPath.c_str());
        download.error = L"DualPane couldn't save the new version next to "
                         L"itself. Is the drive full?";
        return;
    }

    std::string version = Narrow(FileVersionOf(newPath));
    if (version.empty() || update::VersionLess(version, release.version) ||
        update::VersionLess(release.version, version)) {
        DeleteFileW(newPath.c_str());
        download.error = L"The downloaded program says it's a different "
                         L"version than GitHub listed, so DualPane didn't "
                         L"use it.";
    }
}

bool CanWriteFile(const std::wstring& path) {
    HANDLE file =
        CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
                    nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    CloseHandle(file);
    return true;
}

void InstallUpdate(const update::ReleaseInfo& release) {
    std::wstring exe = ExePath();
    std::wstring newPath = exe + L".new";
    std::wstring oldPath = exe + L".old";
    std::wstring folder = exe.substr(0, exe.find_last_of(L'\\'));
    std::wstring shortVersion = ShortVersion(Widen(release.version));

    if (!CanWriteFile(newPath)) {
        if (ShowMessage(L"DualPane can't update itself here",
                        L"Windows doesn't let DualPane change files in " +
                            folder +
                            L". Download the new version from GitHub instead, "
                            L"or move DualPane to a folder of your own, such "
                            L"as Documents or a USB drive.",
                        {{kGlyphGlobe, L"Open the download page"},
                         {kGlyphClose, L"Close"}}) == 0) {
            OpenUrl(Widen(release.pageUrl).c_str());
        }
        return;
    }

    auto download = std::make_shared<UpdateDownload>();
    MessageDialog progress;
    progress.heading = L"Downloading DualPane " + shortVersion;
    progress.progressBody = L"Downloading from GitHub and checking it...";
    progress.body = progress.progressBody;
    progress.buttons = {{kGlyphClose, L"Cancel"}};
    progress.start = [download, release, newPath](HWND window) {
        std::thread([download, release, newPath, window]() {
            RunUpdateDownload(*download, release, newPath, window);
            if (download->cancel) {
                DeleteFileW(newPath.c_str());
            }
            PostMessageW(window, kDialogFinish, kDialogFinished, 0);
        }).detach();
    };
    int result = ShowMessageDialog(progress);
    if (result != kDialogFinished) {
        download->cancel = true;  // The download thread tidies up
        return;
    }
    if (!download->error.empty()) {
        if (ShowMessage(L"The update didn't work", download->error,
                        {{kGlyphGlobe, L"Open the download page"},
                         {kGlyphClose, L"Close"}},
                        1) == 0) {
            OpenUrl(Widen(release.pageUrl).c_str());
        }
        return;
    }

    // Swap the programs. Windows lets a running program be renamed.
    DeleteFileW(oldPath.c_str());
    bool swapped = MoveWithRetry(exe, oldPath);
    if (swapped && !MoveWithRetry(newPath, exe)) {
        MoveWithRetry(oldPath, exe);
        swapped = false;
    }
    if (!swapped) {
        DeleteFileW(newPath.c_str());
        ShowMessage(L"The update didn't work",
                    L"DualPane couldn't replace itself, so nothing was "
                    L"changed. Try again, or download the new version from "
                    L"GitHub.",
                    {{kGlyphClose, L"Close"}});
        return;
    }

    // Restart: close normally (which saves everything), then start the new
    // version once this one has finished.
    g.restartAfterExit = true;
    PostMessageW(g.main, WM_CLOSE, 0, 0);
}

void OfferUpdate() {
    if (g_availableRelease.version.empty()) {
        return;
    }
    update::ReleaseInfo release = g_availableRelease;
    std::wstring shortVersion = ShortVersion(Widen(release.version));
    if (release.exeUrl.empty()) {
        if (ShowMessage(L"DualPane " + shortVersion + L" is available",
                        L"You have version " + ShortVersion(AppVersion()) +
                            L". This version has to be downloaded from GitHub.",
                        {{kGlyphGlobe, L"Open the download page"},
                         {kGlyphClose, L"Not now"}}) == 0) {
            OpenUrl(Widen(release.pageUrl).c_str());
        }
        return;
    }
    int choice = ShowMessage(
        L"DualPane " + shortVersion + L" is available",
        L"You have version " + ShortVersion(AppVersion()) +
            L". DualPane will download the new version from GitHub, check it, "
            L"and restart. Your folders, favorites and settings are kept.",
        {{kGlyphDownload, L"Update now"},
         {kGlyphGlobe, L"What's new"},
         {kGlyphClose, L"Not now"}});
    if (choice == 0) {
        InstallUpdate(release);
    } else if (choice == 1) {
        OpenUrl(Widen(release.pageUrl).c_str());
    }
}

void CheckForUpdatesNow() {
    auto check = std::make_shared<UpdateCheck>();
    MessageDialog progress;
    progress.heading = L"Checking for updates";
    progress.body = L"Asking GitHub for the newest version of DualPane...";
    progress.buttons = {{kGlyphClose, L"Cancel"}};
    progress.start = [check](HWND window) {
        std::thread([check, window]() {
            RunUpdateCheck(*check);
            PostMessageW(window, kDialogFinish, kDialogFinished, 0);
        }).detach();
    };
    if (ShowMessageDialog(progress) != kDialogFinished) {
        check->cancel = true;
        return;
    }
    if (!check->ok) {
        if (ShowMessage(L"Couldn't check for updates", check->error,
                        {{kGlyphGlobe, L"Open the download page"},
                         {kGlyphClose, L"Close"}},
                        1) == 0) {
            OpenUrl(kReleasesPage);
        }
        return;
    }
    if (!IsNewer(check->release)) {
        ShowMessage(L"DualPane is up to date",
                    L"You have version " + ShortVersion(AppVersion()) +
                        L", the newest one.",
                    {{kGlyphCheck, L"OK"}});
        return;
    }
    ShowUpdateButton(check->release);
    OfferUpdate();
}

void ShowAbout() {
    if (ShowMessage(L"DualPane " + ShortVersion(AppVersion()),
                    L"A small, portable dual-pane file manager for Windows.\n\n"
                    L"Version " +
                        AppVersion() +
                        L". The source code and downloads are on GitHub: "
                        L"github.com/briankass/DualPane",
                    {{kGlyphGlobe, L"Open on GitHub"}, {kGlyphClose, L"Close"}},
                    1) == 0) {
        OpenUrl(kRepositoryPage);
    }
}

void AppendMenuItem(HMENU menu, UINT id, PCWSTR text, bool checked, bool radio);
void ShowDropReport();

void ShowMoreMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IDM_JUMP, L"Find a folder or file\tCtrl+P");
    AppendMenuW(menu, MF_STRING, IDM_RECENT, L"Recent files");
    AppendMenuItem(menu, IDM_SHOW_INBOX, L"Show the Quick Share button",
                   g.showInbox, false);
    AppendTerminalMenu(menu, ActivePane());
    AppendMenuW(menu, MF_STRING, IDM_DUPLICATES, L"Find duplicate files...");
    AppendMenuW(menu, MF_STRING, IDM_SIMILAR, L"Find similar photos...");
    AppendMenuW(menu, MF_STRING, IDM_SIZES, L"Folder sizes");
    AppendMenuW(menu, MF_STRING, IDM_SORT_PHOTOS, L"Sort photos by date...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_CHECK_UPDATES, L"Check for updates");
    AppendMenuItem(menu, IDM_AUTO_UPDATES,
                   L"Check for updates when DualPane starts",
                   g.autoCheckUpdates, false);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuItem(menu, IDM_CLASSIC_MENU, L"Use the classic right-click menu",
                   g.classicMenu, false);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_DROP_REPORT, L"Drag and drop report");
    AppendMenuW(menu, MF_STRING, IDM_GITHUB, L"DualPane on GitHub");
    AppendMenuW(menu, MF_STRING, IDM_ABOUT, L"About DualPane");

    RECT rc;
    GetWindowRect(g.moreButton, &rc);
    TPMPARAMS params = {sizeof(params), rc};
    UINT command = TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_TOPALIGN | TPM_VERTICAL,
        rc.right, rc.bottom, g.main, &params);
    DestroyMenu(menu);
    if (HandleTerminalCommand(command, TerminalFolder(ActivePane()))) {
        return;
    }

    switch (command) {
        case IDM_CHECK_UPDATES:
            CheckForUpdatesNow();
            break;
        case IDM_AUTO_UPDATES:
            g.autoCheckUpdates = !g.autoCheckUpdates;
            SaveSettings();
            break;
        case IDM_CLASSIC_MENU:
            g.classicMenu = !g.classicMenu;
            SaveSettings();
            break;
        case IDM_JUMP:
            FocusSearchBox(ActivePane());
            break;
        case IDM_DROP_REPORT:
            ShowDropReport();
            break;
        case IDM_RECENT:
            ShowRecentFiles(ActivePane());
            break;
        case IDM_DUPLICATES:
            ShowFindDuplicates();
            break;
        case IDM_SIMILAR:
            ShowFindSimilar();
            break;
        case IDM_SIZES:
            ShowOpenFolderSizes();
            break;
        case IDM_SORT_PHOTOS:
            SortOpenFolderPhotos();
            break;
        case IDM_SHOW_INBOX:
            SetInboxButtonShown(!g.showInbox);
            break;
        case IDM_GITHUB:
            OpenUrl(kRepositoryPage);
            break;
        case IDM_ABOUT:
            ShowAbout();
            break;
    }
}

////////////////////////////////////////////////////////////////////////////////
// Right-click menu
//
// Windows 11's compact right-click menu belongs to File Explorer, and Windows
// doesn't offer it to other apps: folder views in any other program show the
// classic menu. So DualPane draws its own menu in the same style. It still
// asks Windows for the classic menu (without showing it), runs the commands
// from it, and copies apps' own entries (NanaZip, Quick Share, ...) from it,
// so they behave just as they do in File Explorer.

#ifndef CMF_ITEMMENU
#define CMF_ITEMMENU 0x00000080
#endif

constexpr UINT kClassicFirst = 1;       // Command ids of the classic menu
constexpr UINT kClassicLast = 0x6FFF;
constexpr UINT kShowClassicMenu = WM_APP + 13;

enum : UINT {
    IDC_TOP_ROW = 0x7000,
    IDC_OPEN,
    IDC_OPEN_OTHER_PANE,
    IDC_COPY_PATH,
    IDC_FAVORITE,
    IDC_BASKET,
    IDC_CHOOSE_APP,
    IDC_SHOW_CLASSIC,
    IDC_ALWAYS_CLASSIC,
    IDC_QUICK_SHARE_BUTTON,
    IDC_NANAZIP_ON_MENU,
    IDC_FIND_DUPLICATES,
    IDC_FOLDER_SIZES,
    IDC_SORT_PHOTOS,
    IDC_FIND_SIMILAR,
    IDC_ROTATE_ROW,
    IDC_BUTTON_LABELS,
    IDC_OPEN_WITH_FIRST = 0x7100,  // + index into the apps list
    IDC_OPEN_WITH_LAST = 0x71FF,
};

constexpr WCHAR kGlyphBasket = 0xE7BF;
constexpr WCHAR kGlyphCut = 0xE8C6;
constexpr WCHAR kGlyphRename = 0xE8AC;
constexpr WCHAR kGlyphShare = 0xE72D;
constexpr WCHAR kGlyphDelete = 0xE74D;
constexpr WCHAR kGlyphOpen = 0xE8E5;
constexpr WCHAR kGlyphOpenPane = 0xE8A0;
constexpr WCHAR kGlyphOpenWith = 0xE7AC;
constexpr WCHAR kGlyphPath = 0xE71B;
constexpr WCHAR kGlyphWrench = 0xE90F;
constexpr WCHAR kGlyphApps = 0xE71D;
constexpr WCHAR kGlyphSettings = 0xE713;
constexpr WCHAR kGlyphMore = 0xE712;
constexpr WCHAR kGlyphAdmin = 0xE7EF;
constexpr WCHAR kGlyphChart = 0xE9D9;
constexpr WCHAR kGlyphAdd = 0xE710;
constexpr WCHAR kGlyphTrim = 0xE78A;
constexpr WCHAR kGlyphPicture = 0xEB9F;
constexpr WCHAR kGlyphCalendar = 0xE787;
constexpr WCHAR kGlyphNewFolder = 0xE8F4;
constexpr WCHAR kGlyphPaste = 0xE77F;
constexpr WCHAR kGlyphUndo = 0xE7A7;
constexpr WCHAR kGlyphGroup = 0xF168;
constexpr WCHAR kGlyphExtensions = 0xEA86;  // A puzzle piece
constexpr WCHAR kGlyphFileTools = 0xE821;   // Looks like a toolbox
constexpr WCHAR kGlyphTurn = 0xE7AD;        // Clockwise
constexpr WCHAR kGlyphBackground = 0xE771;
constexpr WCHAR kGlyphPinTo = 0xE718;
constexpr WCHAR kGlyphUnpinFrom = 0xE77A;
constexpr WCHAR kGlyphInstall = 0xE896;
constexpr WCHAR kGlyphDisc = 0xE958;

enum class TopAction {
    Cut, Copy, Move, Rename, Share, QuickShare, Delete,
    // On the menu for an empty spot in the folder
    NewFolder, Paste, Undo, Refresh,
    RotateLeft, RotateRight
};

// One item of the menu. Drawn by DualPane (see MeasureCompactItem and
// DrawCompactItem), like the path bar's menus.
struct CompactMenuItem {
    std::wstring text;
    std::wstring shortcut;
    WCHAR glyph = 0;
    HBITMAP bitmap = nullptr;  // An app's icon; belongs to the classic menu
    HICON icon = nullptr;      // Ours; destroyed with the menu
    bool separator = false;
    bool submenu = false;
    bool disabled = false;
    bool checked = false;
    bool subtle = false;    // Gray, but can be chosen
    bool topRow = false;
    bool rotateRow = false;
    bool mirrored = false;  // Draws the glyph the other way round
};

struct TopButton {
    TopAction action;
    std::wstring label;
    WCHAR glyph = 0;
    HBITMAP bitmap = nullptr;
    UINT classicId = 0;  // The classic menu's command, if there is one
    bool disabled = false;
    int width = 0;       // What it needs; see MeasureCompactItem
};

struct OpenWithApp {
    ComPtr<IAssocHandler> handler;
    std::wstring name;
};

struct CompactMenu {
    bool active = false;
    std::vector<std::unique_ptr<CompactMenuItem>> items;
    std::vector<TopButton> buttons;
    std::vector<OpenWithApp> apps;
    int hot = -1;                 // The button under the mouse in the top row
    bool topRowSelected = false;
    bool rightClick = false;      // The menu was closed with the right button
    HWND topRowWindow = nullptr;  // The menu window showing the top row
    RECT topRowRect = {};         // In that window's client coordinates
    HWND tip = nullptr;           // Names the button without its label
    int tipButton = -1;           // The one it's shown for
    int tipWaiting = -1;          // The one it will be shown for soon
    ULONGLONG tipSince = 0;
    // "Rotate left" and "Rotate right", next to each other on one row. Also
    // one menu item to Windows.
    std::vector<TopButton> rotate;
    int rotateHot = -1;
    bool rotateSelected = false;
    HWND rotateWindow = nullptr;
    RECT rotateRect = {};
    HHOOK hook = nullptr;
} g_compact;

// Shift+right-click, "Show classic menu" and the setting for always using
// the classic menu let the folder view show its own menu.
bool g_classicMenuOnce = false;
HWND g_classicMenuWindow = nullptr;
LPARAM g_classicMenuPoint = 0;

// One entry of the hidden classic menu.
struct ClassicEntry {
    UINT id = 0;
    HMENU submenu = nullptr;
    int position = 0;
    std::wstring text;
    std::wstring verb;  // Lowercase, without a "Windows." prefix
    HBITMAP bitmap = nullptr;
    bool separator = false;
    bool disabled = false;
    bool checked = false;
};

std::wstring LowerText(std::wstring text) {
    CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    return text;
}

std::wstring CommandVerb(IContextMenu* menu, UINT id) {
    if (id < kClassicFirst || id > kClassicLast) {
        return {};
    }
    WCHAR verb[256] = {};
    if (FAILED(menu->GetCommandString(id - kClassicFirst, GCS_VERBW, nullptr,
                                      reinterpret_cast<LPSTR>(verb),
                                      ARRAYSIZE(verb)))) {
        return {};
    }
    verb[ARRAYSIZE(verb) - 1] = 0;
    std::wstring result = LowerText(verb);
    if (result.rfind(L"windows.", 0) == 0) {
        result.erase(0, 8);
    }
    return result;
}

std::vector<ClassicEntry> ReadClassicMenu(IContextMenu* contextMenu,
                                          HMENU menu) {
    std::vector<ClassicEntry> entries;
    int count = GetMenuItemCount(menu);
    for (int i = 0; i < count; i++) {
        WCHAR buffer[512] = {};
        MENUITEMINFOW mii = {sizeof(mii)};
        mii.fMask = MIIM_ID | MIIM_SUBMENU | MIIM_FTYPE | MIIM_STATE |
                    MIIM_STRING | MIIM_BITMAP | MIIM_CHECKMARKS;
        mii.dwTypeData = buffer;
        mii.cch = ARRAYSIZE(buffer);
        if (!GetMenuItemInfoW(menu, i, TRUE, &mii)) {
            continue;
        }
        ClassicEntry entry;
        entry.position = i;
        entry.id = mii.wID;
        entry.submenu = mii.hSubMenu;
        entry.separator = (mii.fType & MFT_SEPARATOR) != 0;
        entry.disabled = (mii.fState & MFS_DISABLED) != 0;
        entry.checked = (mii.fState & MFS_CHECKED) != 0;
        if (reinterpret_cast<UINT_PTR>(mii.hbmpItem) > 11) {
            // Values up to 11 are HBMMENU_* placeholders, not pictures.
            entry.bitmap = mii.hbmpItem;
        } else if (mii.hbmpUnchecked) {
            entry.bitmap = mii.hbmpUnchecked;
        }
        // The text without "&" markers or a shortcut after a tab.
        std::wstring text = buffer;
        size_t tab = text.find(L'\t');
        if (tab != std::wstring::npos) {
            text.resize(tab);
        }
        for (size_t c = 0; c < text.size(); c++) {
            if (text[c] == L'&') {
                if (c + 1 < text.size() && text[c + 1] == L'&') {
                    entry.text += L'&';
                    c++;
                }
                continue;
            }
            entry.text += text[c];
        }
        if (!entry.separator && !entry.submenu) {
            entry.verb = CommandVerb(contextMenu, entry.id);
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

// Lets an app fill in a submenu it only fills when it opens.
void InitClassicSubmenu(IContextMenu* contextMenu, const ClassicEntry& entry) {
    LRESULT result = 0;
    ComPtr<IContextMenu3> menu3;
    ComPtr<IContextMenu2> menu2;
    if (SUCCEEDED(contextMenu->QueryInterface(IID_PPV_ARGS(menu3.Put())))) {
        menu3->HandleMenuMsg2(WM_INITMENUPOPUP,
                              reinterpret_cast<WPARAM>(entry.submenu),
                              MAKELPARAM(entry.position, FALSE), &result);
    } else if (SUCCEEDED(
                   contextMenu->QueryInterface(IID_PPV_ARGS(menu2.Put())))) {
        menu2->HandleMenuMsg(WM_INITMENUPOPUP,
                             reinterpret_cast<WPARAM>(entry.submenu),
                             MAKELPARAM(entry.position, FALSE));
    }
}

// Entries DualPane's menu already has, or that File Explorer's compact menu
// leaves out. They're all still in the classic menu.
bool IsCoveredClassicEntry(const ClassicEntry& entry) {
    static const std::set<std::wstring> verbs = {
        L"open",        L"opennew",      L"opennewwindow", L"opennewtab",
        L"opennewprocess", L"explore",   L"find",          L"openas",
        L"cut",         L"copy",         L"paste",         L"delete",
        L"rename",      L"properties",   L"link",          L"modernshare",
        L"share",       L"pintohome",    L"unpinfromhome", L"copyaspath",
    };
    static const std::set<std::wstring> texts = {
        L"open",          L"open with",           L"send to",
        L"give access to", L"restore previous versions",
        L"include in library", L"pin to quick access",
        L"unpin from quick access", L"add to favorites",
        L"remove from favorites", L"share",       L"copy as path",
        L"create shortcut", L"open in new window", L"open in new tab",
        L"cut",           L"copy",                L"delete",
        L"rename",        L"properties",
    };
    if (!entry.verb.empty() && verbs.count(entry.verb)) {
        return true;
    }
    std::wstring text = LowerText(entry.text);
    return texts.count(text) ||
           text.rfind(L"scan with microsoft defender", 0) == 0;
}

// Commands File Explorer shows on its main menu rather than under
// "App extensions".
bool IsMainMenuVerb(const std::wstring& verb) {
    static const std::set<std::wstring> verbs = {
        L"runas",          L"runasuser", L"setdesktopwallpaper",
        L"rotate90",       L"rotate270", L"mount",
        L"eject",          L"install",   L"pintostartscreen",
        L"taskbarpin",     L"taskbarunpin",
    };
    return verbs.count(verb) != 0;
}

bool IsQuickShareEntry(const ClassicEntry& entry) {
    return LowerText(entry.text).find(L"quick share") != std::wstring::npos;
}

bool IsNanaZipEntry(const ClassicEntry& entry) {
    return LowerText(entry.text).rfind(L"nanazip", 0) == 0;
}

HMENU CreateCompactPopup() {
    HMENU menu = CreatePopupMenu();
    MENUINFO info = {sizeof(info)};
    info.fMask = MIM_BACKGROUND;
    info.hbrBack = g.barBrush;
    SetMenuInfo(menu, &info);
    return menu;
}

CompactMenuItem* AddCompactItem(HMENU menu,
                                UINT id,
                                std::unique_ptr<CompactMenuItem> item,
                                HMENU submenu = nullptr) {
    CompactMenuItem* raw = item.get();
    raw->submenu = submenu != nullptr;
    MENUITEMINFOW mii = {sizeof(mii)};
    mii.fMask = MIIM_ID | MIIM_FTYPE | MIIM_DATA | MIIM_STATE |
                (submenu ? MIIM_SUBMENU : 0);
    // As a real separator, the arrow keys skip it.
    mii.fType = MFT_OWNERDRAW | (raw->separator ? MFT_SEPARATOR : 0);
    mii.wID = id;
    mii.hSubMenu = submenu;
    mii.fState = raw->disabled || raw->separator ? MFS_DISABLED : 0;
    mii.dwItemData = reinterpret_cast<ULONG_PTR>(raw);
    InsertMenuItemW(menu, GetMenuItemCount(menu), TRUE, &mii);
    g_compact.items.push_back(std::move(item));
    return raw;
}

CompactMenuItem* AddCompactCommand(HMENU menu,
                                   UINT id,
                                   const std::wstring& text,
                                   WCHAR glyph,
                                   const std::wstring& shortcut = L"") {
    auto item = std::make_unique<CompactMenuItem>();
    item->text = text;
    item->glyph = glyph;
    item->shortcut = shortcut;
    return AddCompactItem(menu, id, std::move(item));
}

bool LastItemIsSeparator(HMENU menu) {
    int count = GetMenuItemCount(menu);
    if (count <= 0) {
        return true;  // Nothing to separate yet
    }
    MENUITEMINFOW mii = {sizeof(mii)};
    mii.fMask = MIIM_DATA;
    GetMenuItemInfoW(menu, count - 1, TRUE, &mii);
    auto* item = reinterpret_cast<CompactMenuItem*>(mii.dwItemData);
    return item && item->separator;
}

void AddCompactSeparator(HMENU menu) {
    if (!LastItemIsSeparator(menu)) {
        auto item = std::make_unique<CompactMenuItem>();
        item->separator = true;
        AddCompactItem(menu, 0, std::move(item));
    }
}

void RemoveTrailingSeparator(HMENU menu) {
    int count = GetMenuItemCount(menu);
    if (count > 0 && LastItemIsSeparator(menu)) {
        DeleteMenu(menu, count - 1, MF_BYPOSITION);
    }
}

// Copies an entry of the classic menu, with its submenus, into ours. The
// command ids stay the same, so choosing it runs the app's own command.
void AddMirroredEntry(HMENU menu,
                      IContextMenu* contextMenu,
                      const ClassicEntry& entry,
                      int depth = 0) {
    if (entry.separator) {
        AddCompactSeparator(menu);
        return;
    }
    if (entry.text.empty()) {
        return;  // Drawn by the app itself; it's in the classic menu
    }
    auto item = std::make_unique<CompactMenuItem>();
    item->text = entry.text;
    item->bitmap = entry.bitmap;
    item->disabled = entry.disabled;
    item->checked = entry.checked;
    if (!entry.submenu) {
        if (entry.id >= kClassicFirst && entry.id <= kClassicLast) {
            AddCompactItem(menu, entry.id, std::move(item));
        }
        return;
    }
    if (depth >= 4) {
        return;
    }
    InitClassicSubmenu(contextMenu, entry);
    HMENU submenu = CreateCompactPopup();
    for (const ClassicEntry& child :
         ReadClassicMenu(contextMenu, entry.submenu)) {
        AddMirroredEntry(submenu, contextMenu, child, depth + 1);
    }
    RemoveTrailingSeparator(submenu);
    if (GetMenuItemCount(submenu) == 0) {
        DestroyMenu(submenu);
        return;
    }
    AddCompactItem(menu, 0, std::move(item), submenu);
}

// Draws an app's menu picture, which usually has see-through parts.
void DrawMenuBitmap(HDC dc, HBITMAP bitmap, RECT box) {
    DIBSECTION section = {};
    int bytes = GetObjectW(bitmap, sizeof(section), &section);
    if (bytes < static_cast<int>(sizeof(BITMAP))) {
        return;
    }
    const BITMAP& bm = section.dsBm;
    if (bm.bmWidth <= 0 || bm.bmHeight == 0) {
        return;
    }
    int width = bm.bmWidth;
    int height = std::abs(bm.bmHeight);
    int size = std::min(g.iconSize, std::max(width, height) * static_cast<int>(g.dpi) / 96);
    size = std::min(size, static_cast<int>(std::min(box.right - box.left, box.bottom - box.top)));
    int x = box.left + (box.right - box.left - size) / 2;
    int y = box.top + (box.bottom - box.top - size) / 2;

    // A 32-bit picture usually has an alpha channel, but not always.
    bool hasAlpha = bm.bmBitsPixel == 32;
    if (hasAlpha && bytes == sizeof(DIBSECTION) && bm.bmBits) {
        hasAlpha = false;
        const BYTE* bits = static_cast<const BYTE*>(bm.bmBits);
        for (int i = 0; i < width * height; i++) {
            if (bits[i * 4 + 3]) {
                hasAlpha = true;
                break;
            }
        }
    }

    HDC memory = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(memory, bitmap);
    SetStretchBltMode(dc, HALFTONE);
    if (hasAlpha) {
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        AlphaBlend(dc, x, y, size, size, memory, 0, 0, width, height, blend);
    } else {
        StretchBlt(dc, x, y, size, size, memory, 0, 0, width, height, SRCCOPY);
    }
    SelectObject(memory, old);
    DeleteDC(memory);
}

void DrawItemPicture(HDC dc, const CompactMenuItem& item, RECT box,
                     COLORREF color) {
    if (item.bitmap) {
        DrawMenuBitmap(dc, item.bitmap, box);
    } else if (item.icon) {
        DrawIconEx(dc, box.left + (box.right - box.left - g.iconSize) / 2,
                   box.top + (box.bottom - box.top - g.iconSize) / 2,
                   item.icon, g.iconSize, g.iconSize, 0, nullptr, DI_NORMAL);
    } else if (item.glyph) {
        if (item.mirrored) {
            int saved = SaveDC(dc);
            SetGraphicsMode(dc, GM_ADVANCED);
            XFORM flip = {-1, 0, 0, 1,
                          static_cast<FLOAT>(box.left + box.right), 0};
            ModifyWorldTransform(dc, &flip, MWT_LEFTMULTIPLY);
            DrawGlyph(dc, item.glyph, g.iconFont, box, color);
            RestoreDC(dc, saved);
        } else {
            DrawGlyph(dc, item.glyph, g.iconFont, box, color);
        }
    }
}

// The icon for one of Windows' own commands, which come without a picture.
WCHAR GlyphForVerb(const std::wstring& verb) {
    if (verb == L"runas" || verb == L"runasuser") {
        return kGlyphAdmin;
    }
    if (verb == L"setdesktopwallpaper") {
        return kGlyphBackground;
    }
    if (verb == L"rotate90" || verb == L"rotate270") {
        return kGlyphTurn;
    }
    if (verb == L"mount" || verb == L"eject") {
        return kGlyphDisc;
    }
    if (verb == L"install") {
        return kGlyphInstall;
    }
    if (verb == L"pintostartscreen" || verb == L"taskbarpin") {
        return kGlyphPinTo;
    }
    if (verb == L"taskbarunpin") {
        return kGlyphUnpinFrom;
    }
    return 0;
}

// Works out how wide each button in the top row has to be: just the icon, or
// its own label. Returns the total.
int MeasureTopButtons(HDC dc) {
    int total = 0;
    HGDIOBJ old = SelectObject(dc, g.textFont);
    for (TopButton& button : g_compact.buttons) {
        button.width = S(40);
        if (g.menuLabels) {
            SIZE size = {};
            GetTextExtentPoint32W(dc, button.label.c_str(),
                                  static_cast<int>(button.label.size()), &size);
            button.width = std::max(S(44), static_cast<int>(size.cx) + S(16));
        }
        total += button.width;
    }
    SelectObject(dc, old);
    return total;
}

// A button's place in the row. Room that's left is shared between them.
RECT TopCell(const RECT& row, int index) {
    int count = static_cast<int>(g_compact.buttons.size());
    int needed = 0;
    int before = 0;
    for (int i = 0; i < count; i++) {
        if (i < index) {
            before += g_compact.buttons[i].width;
        }
        needed += g_compact.buttons[i].width;
    }
    int spare = std::max<int>(0, row.right - row.left - S(8) - needed);
    int left = row.left + S(4) + before + spare * index / count;
    int right = row.left + S(4) + before + g_compact.buttons[index].width +
                spare * (index + 1) / count;
    RECT cell = {left, row.top + S(4), right, row.bottom - S(4)};
    return cell;
}

void MeasureCompactItem(MEASUREITEMSTRUCT* measure) {
    auto* item = reinterpret_cast<const CompactMenuItem*>(measure->itemData);
    if (!item) {
        return;
    }
    if (item->separator) {
        measure->itemWidth = S(40);
        measure->itemHeight = S(9);
        return;
    }
    HDC dc = GetDC(g.main);
    if (item->topRow) {
        measure->itemWidth = MeasureTopButtons(dc) + S(8);
        measure->itemHeight = g.menuLabels ? S(64) : S(44);
        ReleaseDC(g.main, dc);
        return;
    }
    HGDIOBJ old = SelectObject(dc, g.textFont);
    if (item->rotateRow) {
        int widest = 0;
        SIZE size = {};
        for (const TopButton& button : g_compact.rotate) {
            GetTextExtentPoint32W(dc, button.label.c_str(),
                                  static_cast<int>(button.label.size()), &size);
            widest = std::max(widest, static_cast<int>(size.cx));
        }
        SelectObject(dc, old);
        ReleaseDC(g.main, dc);
        measure->itemWidth = 2 * (widest + S(20) + S(10) + S(24)) + S(24);
        measure->itemHeight = std::max<int>(S(20), size.cy) + S(22);
        return;
    }
    SIZE text = {};
    GetTextExtentPoint32W(dc, item->text.c_str(),
                          static_cast<int>(item->text.size()), &text);
    SIZE shortcut = {};
    if (!item->shortcut.empty()) {
        GetTextExtentPoint32W(dc, item->shortcut.c_str(),
                              static_cast<int>(item->shortcut.size()),
                              &shortcut);
    }
    SelectObject(dc, old);
    ReleaseDC(g.main, dc);
    measure->itemWidth = S(12) + S(20) + S(12) + text.cx +
                         (shortcut.cx ? S(40) + shortcut.cx : 0) + S(36);
    measure->itemHeight = std::max<int>(S(20), text.cy) + S(16);
}

void DrawCompactTopRow(const DRAWITEMSTRUCT* draw) {
    HDC dc = draw->hDC;
    RECT rc = draw->rcItem;
    bool selected = (draw->itemState & ODS_SELECTED) != 0;
    g_compact.topRowWindow = WindowFromDC(dc);
    g_compact.topRowRect = rc;
    g_compact.topRowSelected = selected;
    if (selected && g_compact.hot < 0) {
        g_compact.hot = 0;  // Reached with the keyboard
    }

    int count = static_cast<int>(g_compact.buttons.size());
    if (count == 0) {
        return;
    }
    SetBkMode(dc, TRANSPARENT);
    for (int i = 0; i < count; i++) {
        const TopButton& button = g_compact.buttons[i];
        RECT cell = TopCell(rc, i);
        COLORREF color = button.disabled ? g.colors.subtle : g.colors.text;
        if (selected && i == g_compact.hot && !button.disabled) {
            RECT hot = cell;
            InflateRect(&hot, -S(2), 0);
            FillRoundRect(dc, hot, g.colors.hover);
        }
        RECT picture = {cell.left, cell.top + S(6), cell.right,
                        cell.top + S(30)};
        CompactMenuItem look;
        look.glyph = button.glyph;
        look.bitmap = button.bitmap;
        if (!g.menuLabels) {
            DrawItemPicture(dc, look, cell, color);
            continue;
        }
        DrawItemPicture(dc, look, picture, color);
        RECT label = {cell.left + S(2), cell.top + S(32), cell.right - S(2),
                      cell.bottom - S(2)};
        HGDIOBJ old = SelectObject(dc, g.textFont);
        SetTextColor(dc, color);
        DrawTextW(dc, button.label.c_str(),
                  static_cast<int>(button.label.size()), &label,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
        SelectObject(dc, old);
    }
}

// The two buttons' places in their row.
RECT RotateCell(const RECT& row, int index) {
    int left = row.left + S(8);
    int right = row.right - S(8);
    int middle = (left + right) / 2;
    RECT cell = {index == 0 ? left : middle + S(3), row.top + S(3),
                 index == 0 ? middle - S(3) : right, row.bottom - S(3)};
    return cell;
}

void DrawRotateRow(const DRAWITEMSTRUCT* draw) {
    HDC dc = draw->hDC;
    bool disabled =
        reinterpret_cast<const CompactMenuItem*>(draw->itemData)->disabled;
    bool selected = (draw->itemState & ODS_SELECTED) && !disabled;
    COLORREF color = disabled ? g.colors.subtle : g.colors.text;
    g_compact.rotateWindow = WindowFromDC(dc);
    g_compact.rotateRect = draw->rcItem;
    g_compact.rotateSelected = selected;
    if (selected && g_compact.rotateHot < 0) {
        g_compact.rotateHot = 0;  // Reached with the keyboard
    }
    SetBkMode(dc, TRANSPARENT);
    for (int i = 0; i < static_cast<int>(g_compact.rotate.size()); i++) {
        const TopButton& button = g_compact.rotate[i];
        RECT cell = RotateCell(draw->rcItem, i);
        bool hot = selected && i == g_compact.rotateHot;
        FillRoundRect(dc, cell, g.colors.border);
        RECT inside = cell;
        InflateRect(&inside, -std::max(1, S(1)), -std::max(1, S(1)));
        FillRoundRect(dc, inside, hot ? g.colors.hover : g.colors.bar);

        HGDIOBJ old = SelectObject(dc, g.textFont);
        SIZE size = {};
        GetTextExtentPoint32W(dc, button.label.c_str(),
                              static_cast<int>(button.label.size()), &size);
        int x = std::max<int>(cell.left + S(6),
                              (cell.left + cell.right - size.cx - S(30)) / 2);
        RECT picture = {x, cell.top, x + S(20), cell.bottom};
        CompactMenuItem look;
        look.glyph = button.glyph;
        look.mirrored = button.action == TopAction::RotateLeft;
        DrawItemPicture(dc, look, picture, color);
        SelectObject(dc, g.textFont);
        RECT label = {x + S(30), cell.top, cell.right - S(4), cell.bottom};
        SetTextColor(dc, color);
        DrawTextW(dc, button.label.c_str(),
                  static_cast<int>(button.label.size()), &label,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
        SelectObject(dc, old);
    }
}

void DrawCompactItem(const DRAWITEMSTRUCT* draw) {
    auto* item = reinterpret_cast<const CompactMenuItem*>(draw->itemData);
    if (!item) {
        return;
    }
    HDC dc = draw->hDC;
    RECT rc = draw->rcItem;
    FillRect(dc, &rc, g.barBrush);

    if (item->separator) {
        int y = (rc.top + rc.bottom) / 2;
        RECT line = {rc.left + S(10), y, rc.right - S(10),
                     y + std::max(1, S(1))};
        HBRUSH brush = CreateSolidBrush(g.colors.border);
        FillRect(dc, &line, brush);
        DeleteObject(brush);
    } else if (item->topRow) {
        DrawCompactTopRow(draw);
    } else if (item->rotateRow) {
        DrawRotateRow(draw);
    } else {
        bool selected = (draw->itemState & ODS_SELECTED) && !item->disabled;
        if (selected) {
            RECT hot = rc;
            InflateRect(&hot, -S(4), -S(1));
            FillRoundRect(dc, hot, g.colors.hover);
        }
        COLORREF color = item->disabled || item->subtle ? g.colors.subtle
                                                        : g.colors.text;
        RECT picture = {rc.left + S(12), rc.top, rc.left + S(32), rc.bottom};
        if (item->checked) {
            DrawGlyph(dc, kGlyphCheck, g.iconFont, picture, color);
        } else {
            DrawItemPicture(dc, *item, picture, color);
        }

        SetBkMode(dc, TRANSPARENT);
        HGDIOBJ old = SelectObject(dc, g.textFont);
        int right = rc.right - S(14);
        if (item->submenu) {
            RECT chevron = {right - S(14), rc.top, right, rc.bottom};
            DrawGlyph(dc, kGlyphChevronRight, g.smallIconFont, chevron, color);
            right -= S(22);
        }
        SelectObject(dc, g.textFont);
        if (!item->shortcut.empty()) {
            RECT shortcut = {rc.left, rc.top, right, rc.bottom};
            SetTextColor(dc, g.colors.subtle);
            DrawTextW(dc, item->shortcut.c_str(),
                      static_cast<int>(item->shortcut.size()), &shortcut,
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SIZE size = {};
            GetTextExtentPoint32W(dc, item->shortcut.c_str(),
                                  static_cast<int>(item->shortcut.size()),
                                  &size);
            right -= size.cx + S(24);
        }
        RECT text = {picture.right + S(12), rc.top, right, rc.bottom};
        SetTextColor(dc, color);
        DrawTextW(dc, item->text.c_str(), static_cast<int>(item->text.size()),
                  &text,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
        SelectObject(dc, old);
    }

    // Windows draws its own (light) submenu arrow after this; keep it off.
    ExcludeClipRect(dc, rc.left, rc.top, rc.right, rc.bottom);
}

// Follows the mouse and the arrow keys over the top row of buttons, which is
// one menu item to Windows.
LRESULT CALLBACK CompactMenuFilter(int code, WPARAM wParam, LPARAM lParam) {
    if (code == MSGF_MENU) {
        auto* msg = reinterpret_cast<MSG*>(lParam);
        switch (msg->message) {
            case WM_RBUTTONUP:
            case WM_NCRBUTTONUP:
                g_compact.rightClick = true;
                break;
            case WM_LBUTTONUP:
            case WM_NCLBUTTONUP:
            case WM_KEYDOWN:
                g_compact.rightClick = false;
                break;
        }
    }
    if (code == MSGF_MENU && g_compact.rotateWindow) {
        auto* msg = reinterpret_cast<MSG*>(lParam);
        int hot = g_compact.rotateHot;
        bool arrow = msg->message == WM_KEYDOWN && g_compact.rotateSelected &&
                     (msg->wParam == VK_LEFT || msg->wParam == VK_RIGHT);
        if (msg->message == WM_MOUSEMOVE) {
            POINT pt = msg->pt;
            ScreenToClient(g_compact.rotateWindow, &pt);
            const RECT& rc = g_compact.rotateRect;
            if (PtInRect(&rc, pt)) {
                hot = pt.x < (rc.left + rc.right) / 2 ? 0 : 1;
            } else if (!g_compact.rotateSelected) {
                hot = -1;
            }
        } else if (arrow) {
            hot = msg->wParam == VK_LEFT ? 0 : 1;
        }
        if (hot != g_compact.rotateHot) {
            g_compact.rotateHot = hot;
            InvalidateRect(g_compact.rotateWindow, &g_compact.rotateRect,
                           FALSE);
        }
        if (arrow) {
            return TRUE;
        }
    }
    if (code == MSGF_MENU && g_compact.topRowWindow) {
        auto* msg = reinterpret_cast<MSG*>(lParam);
        int count = static_cast<int>(g_compact.buttons.size());
        if (msg->message == WM_MOUSEMOVE && count > 0) {
            POINT pt = msg->pt;
            ScreenToClient(g_compact.topRowWindow, &pt);
            const RECT& rc = g_compact.topRowRect;
            int hot = -1;
            if (PtInRect(&rc, pt)) {
                hot = 0;
                while (hot < count - 1 && pt.x >= TopCell(rc, hot).right) {
                    hot++;
                }
            }
            if (hot != g_compact.hot && (hot >= 0 || !g_compact.topRowSelected)) {
                g_compact.hot = hot;
                InvalidateRect(g_compact.topRowWindow, &rc, FALSE);
            }
        } else if (msg->message == WM_KEYDOWN && g_compact.topRowSelected &&
                   (msg->wParam == VK_LEFT || msg->wParam == VK_RIGHT) &&
                   count > 0) {
            int step = msg->wParam == VK_LEFT ? -1 : 1;
            g_compact.hot = std::clamp(g_compact.hot + step, 0, count - 1);
            InvalidateRect(g_compact.topRowWindow, &g_compact.topRowRect,
                           FALSE);
            return TRUE;
        }
    }
    return CallNextHookEx(g_compact.hook, code, wParam, lParam);
}

bool SetClipboardText(const std::wstring& text) {
    if (!OpenClipboard(g.main)) {
        return false;
    }
    EmptyClipboard();
    bool ok = false;
    size_t bytes = (text.size() + 1) * sizeof(WCHAR);
    if (HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(memory), text.c_str(), bytes);
        GlobalUnlock(memory);
        ok = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
        if (!ok) {
            GlobalFree(memory);
        }
    }
    CloseClipboard();
    return ok;
}

std::wstring ClipboardText() {
    std::wstring text;
    if (!OpenClipboard(g.main)) {
        return text;
    }
    if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
        if (auto* chars = static_cast<PCWSTR>(GlobalLock(data))) {
            text.assign(chars, wcsnlen(chars, GlobalSize(data) / sizeof(WCHAR)));
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return text;
}

void CopyItemPaths(IShellItemArray* items) {
    DWORD count = 0;
    if (!items || FAILED(items->GetCount(&count)) || count == 0) {
        return;
    }
    std::wstring text;
    for (DWORD i = 0; i < count; i++) {
        ComPtr<IShellItem> item;
        PWSTR path = nullptr;
        if (SUCCEEDED(items->GetItemAt(i, item.Put())) &&
            SUCCEEDED(item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING,
                                           &path))) {
            if (!text.empty()) {
                text += L"\r\n";
            }
            text += L"\"" + std::wstring(path) + L"\"";
            CoTaskMemFree(path);
        }
    }
    if (!text.empty()) {
        SetClipboardText(text);
    }
}

// Ctrl+Shift+C, as in File Explorer.
void CopySelectedPaths(Pane* pane) {
    ComPtr<IFolderView2> folderView;
    ComPtr<IShellItemArray> items;
    if (pane && pane->browser &&
        SUCCEEDED(pane->browser->GetCurrentView(
            IID_PPV_ARGS(folderView.Put()))) &&
        SUCCEEDED(folderView->GetSelection(FALSE, items.Put())) && items) {
        CopyItemPaths(items.Get());
    }
}

void InvokeClassicCommand(IContextMenu* contextMenu,
                          HWND owner,
                          UINT id,
                          POINT pt) {
    CMINVOKECOMMANDINFOEX info = {sizeof(info)};
    info.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE | CMIC_MASK_ASYNCOK;
    if (IsKeyDown(VK_SHIFT)) {
        info.fMask |= CMIC_MASK_SHIFT_DOWN;
    }
    if (IsKeyDown(VK_CONTROL)) {
        info.fMask |= CMIC_MASK_CONTROL_DOWN;
    }
    info.hwnd = owner;
    info.lpVerb = MAKEINTRESOURCEA(id - kClassicFirst);
    info.lpVerbW = MAKEINTRESOURCEW(id - kClassicFirst);
    info.nShow = SW_SHOWNORMAL;
    info.ptInvoke = pt;
    contextMenu->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&info));
}

// The apps Windows suggests for opening files with this extension.
std::vector<OpenWithApp> ListOpenWithApps(const std::wstring& extension) {
    std::vector<OpenWithApp> apps;
    ComPtr<IEnumAssocHandlers> handlers;
    if (extension.empty() ||
        FAILED(SHAssocEnumHandlers(extension.c_str(), ASSOC_FILTER_RECOMMENDED,
                                   handlers.Put())) ||
        !handlers) {
        return apps;
    }
    for (;;) {
        ComPtr<IAssocHandler> handler;
        ULONG fetched = 0;
        if (handlers->Next(1, handler.Put(), &fetched) != S_OK || !fetched) {
            break;
        }
        PWSTR name = nullptr;
        if (FAILED(handler->GetUIName(&name)) || !name) {
            continue;
        }
        OpenWithApp app;
        app.name = name;
        CoTaskMemFree(name);
        app.handler = std::move(handler);
        apps.push_back(std::move(app));
        if (apps.size() >= 16) {
            break;
        }
    }
    return apps;
}

HICON OpenWithAppIcon(IAssocHandler* handler) {
    PWSTR path = nullptr;
    int index = 0;
    HICON icon = nullptr;
    if (SUCCEEDED(handler->GetIconLocation(&path, &index)) && path) {
        // Store apps give a resource reference instead of a file.
        if (path[0] && path[0] != L'@') {
            SHDefExtractIconW(path, index, 0, &icon, nullptr,
                              MAKELONG(g.iconSize, g.iconSize));
        }
        CoTaskMemFree(path);
    }
    return icon;
}

std::wstring HandlerPath(IAssocHandler* handler) {
    PWSTR name = nullptr;
    std::wstring result;
    if (SUCCEEDED(handler->GetName(&name)) && name) {
        result = name;
        CoTaskMemFree(name);
    }
    return result;
}

void HookPaneView(Pane* pane);
HMENU BuildConvertMenu(const std::vector<std::wstring>& files);
bool HandleConvertCommand(UINT command,
                          Pane* pane,
                          const std::vector<std::wstring>& files);
void AddResizeMenu(HMENU menu, const std::vector<std::wstring>& files);
bool HandleResizeCommand(UINT command,
                         Pane* pane,
                         const std::vector<std::wstring>& files);
void AddTrimMenu(HMENU menu, const std::vector<std::wstring>& files);
bool HandleTrimCommand(UINT command,
                       Pane* pane,
                       const std::vector<std::wstring>& files);
constexpr WCHAR kGlyphConvertMenu = 0xE8AB;
void AddCheckMenu(HMENU menu, Pane* pane, const std::vector<std::wstring>& files);
bool HandleCheckCommand(UINT command,
                        Pane* pane,
                        const std::vector<std::wstring>& files);
void AddTerminalMenu(HMENU menu);
void AddLocksMenu(HMENU menu, const std::vector<std::wstring>& paths);
bool HandleLocksCommand(UINT command, const std::vector<std::wstring>& paths);
void AddSizesMenu(HMENU menu, const std::vector<std::wstring>& paths);
bool HandleSizesCommand(UINT command,
                        Pane* pane,
                        const std::vector<std::wstring>& paths);
void AddSimilarMenu(HMENU menu, const std::vector<std::wstring>& paths);
bool HandleSimilarCommand(UINT command,
                          Pane* pane,
                          const std::vector<std::wstring>& paths);
void AddPhotosMenu(HMENU menu, const std::vector<std::wstring>& paths);
bool HandlePhotosCommand(UINT command,
                         Pane* pane,
                         const std::vector<std::wstring>& paths);
void AddDuplicatesMenu(HMENU menu, const std::vector<std::wstring>& paths);
bool HandleDuplicatesCommand(UINT command,
                             Pane* pane,
                             const std::vector<std::wstring>& paths);

void AddFolderViewMenus(HMENU menu, IFolderView2* folderView);
bool HandleFolderViewCommand(UINT command, IFolderView2* folderView);

std::wstring TopButtonTip(const TopButton& button) {
    switch (button.action) {
        case TopAction::Cut: return L"Cut (Ctrl+X)";
        case TopAction::Copy:
            return L"Copy (Ctrl+C). Right-click to copy to the other pane";
        case TopAction::Move: return L"Move to the other pane (F8)";
        case TopAction::Rename: return L"Rename (F2)";
        case TopAction::Delete: return L"Delete (Del)";
        case TopAction::NewFolder: return L"New folder (Ctrl+Shift+N)";
        case TopAction::Paste: return L"Paste (Ctrl+V)";
        case TopAction::Undo: return L"Undo (Ctrl+Z)";
        default: return button.label;
    }
}

TOOLINFOW TopTipInfo() {
    TOOLINFOW info = {};
    info.cbSize = TTTOOLINFOW_V1_SIZE;
    info.uFlags = TTF_TRACK | TTF_ABSOLUTE | TTF_TRANSPARENT;
    info.hwnd = g.main;
    info.uId = 1;
    return info;
}

void ShowTopTip(int index) {
    TOOLINFOW info = TopTipInfo();
    std::wstring text = TopButtonTip(g_compact.buttons[index]);
    info.lpszText = text.data();
    SendMessageW(g_compact.tip, TTM_UPDATETIPTEXTW, 0,
                 reinterpret_cast<LPARAM>(&info));
    DWORD size = static_cast<DWORD>(SendMessageW(
        g_compact.tip, TTM_GETBUBBLESIZE, 0, reinterpret_cast<LPARAM>(&info)));

    // Above the menu, so it doesn't cover the rows. Below the buttons if
    // there's no room.
    RECT cell = TopCell(g_compact.topRowRect, index);
    MapWindowPoints(g_compact.topRowWindow, nullptr,
                    reinterpret_cast<POINT*>(&cell), 2);
    RECT menu = {};
    GetWindowRect(g_compact.topRowWindow, &menu);
    MONITORINFO monitor = {sizeof(monitor)};
    GetMonitorInfoW(MonitorFromRect(&cell, MONITOR_DEFAULTTONEAREST), &monitor);
    int x = (cell.left + cell.right - LOWORD(size)) / 2;
    x = std::max<int>(monitor.rcWork.left,
                      std::min<int>(x, monitor.rcWork.right - LOWORD(size)));
    int y = menu.top - HIWORD(size) - S(4);
    if (y < monitor.rcWork.top) {
        y = cell.bottom + S(4);
    }
    SendMessageW(g_compact.tip, TTM_TRACKPOSITION, 0,
                 MAKELPARAM(static_cast<WORD>(x), static_cast<WORD>(y)));
    SendMessageW(g_compact.tip, TTM_TRACKACTIVATE, TRUE,
                 reinterpret_cast<LPARAM>(&info));
    SetWindowPos(g_compact.tip, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    g_compact.tipButton = index;
}

void HideTopTip() {
    if (g_compact.tip && g_compact.tipButton >= 0) {
        TOOLINFOW info = TopTipInfo();
        SendMessageW(g_compact.tip, TTM_TRACKACTIVATE, FALSE,
                     reinterpret_cast<LPARAM>(&info));
    }
    g_compact.tipButton = -1;
}

// Runs while the menu is open. The first tooltip takes a moment, the next
// ones come right away, as on a toolbar.
void CALLBACK TopTipTimer(HWND, UINT, UINT_PTR, DWORD) {
    if (!g_compact.tip) {
        return;
    }
    int wanted = g_compact.topRowSelected && g_compact.topRowWindow &&
                         IsWindowVisible(g_compact.topRowWindow) &&
                         g_compact.hot >= 0 &&
                         g_compact.hot <
                             static_cast<int>(g_compact.buttons.size())
                     ? g_compact.hot
                     : -1;
    if (wanted != g_compact.tipWaiting) {
        g_compact.tipWaiting = wanted;
        g_compact.tipSince = GetTickCount64();
    }
    if (wanted < 0) {
        HideTopTip();
    } else if (wanted != g_compact.tipButton &&
               (g_compact.tipButton >= 0 ||
                GetTickCount64() - g_compact.tipSince >= 400)) {
        ShowTopTip(wanted);
    }
}

void CreateTopTip() {
    if (g.menuLabels || g_compact.buttons.empty()) {
        return;
    }
    g_compact.tip = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TRANSPARENT, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, g.main, nullptr,
        g.instance, nullptr);
    if (!g_compact.tip) {
        return;
    }
    SetWindowTheme(g_compact.tip, g.dark ? L"DarkMode_Explorer" : nullptr,
                   nullptr);
    SendMessageW(g_compact.tip, WM_SETFONT,
                 reinterpret_cast<WPARAM>(g.textFont), FALSE);
    TOOLINFOW info = TopTipInfo();
    WCHAR empty[] = L"";
    info.lpszText = empty;
    SendMessageW(g_compact.tip, TTM_ADDTOOLW, 0,
                 reinterpret_cast<LPARAM>(&info));
}

// Shows a menu made with the functions above. Returns the chosen command.
// `stay` can run a command itself and return true to keep the menu open.
UINT TrackCompactMenu(HMENU menu,
                      POINT pt,
                      const std::function<bool(UINT)>& stay = nullptr) {
    g_compact.active = true;
    UINT command = 0;
    UINT animation = 0;
    CreateTopTip();
    UINT_PTR tipTimer =
        g_compact.tip ? SetTimer(nullptr, 0, 60, TopTipTimer) : 0;
    do {
        g_compact.rotateHot = -1;
        g_compact.rotateWindow = nullptr;
        g_compact.rotateSelected = false;
        g_compact.topRowWindow = nullptr;
        g_compact.topRowSelected = false;
        g_compact.hook = SetWindowsHookExW(WH_MSGFILTER, CompactMenuFilter,
                                           nullptr, GetCurrentThreadId());
        command = TrackPopupMenuEx(menu,
                                   TPM_RETURNCMD | TPM_RIGHTBUTTON |
                                       TPM_LEFTALIGN | TPM_TOPALIGN | animation,
                                   pt.x, pt.y, g.main, nullptr);
        if (g_compact.hook) {
            UnhookWindowsHookEx(g_compact.hook);
            g_compact.hook = nullptr;
        }
        g_compact.topRowSelected = false;
        HideTopTip();
        animation = TPM_NOANIMATION;
    } while (command && stay && stay(command));
    if (tipTimer) {
        KillTimer(nullptr, tipTimer);
    }
    if (g_compact.tip) {
        DestroyWindow(g_compact.tip);
        g_compact.tip = nullptr;
    }
    g_compact.active = false;
    DestroyMenu(menu);
    for (auto& item : g_compact.items) {
        if (item->icon) {
            DestroyIcon(item->icon);
        }
    }
    g_compact.items.clear();
    return command;
}

// The Favorites menu, or the Pairs menu. Right-click an item to move or
// remove it; the menu then opens again.
void ShowSavedFoldersMenu(HWND button, bool pairs) {
    enum : UINT { kToggle = 1000, kOnBar, kFirst = 2000 };
    HideSuggestions();
    SetPropW(button, L"checked", reinterpret_cast<HANDLE>(1));
    InvalidateRect(button, nullptr, FALSE);
    bool again = true;
    while (again) {
        again = false;
        g_compact = CompactMenu();
        HMENU menu = CreateCompactPopup();
        for (size_t i = 0; i < g_favorites.size(); i++) {
            const Favorite& favorite = g_favorites[i];
            if (favorite.pair != pairs) {
                continue;
            }
            std::wstring name = favorite.name;
            if (name.size() > 60) {
                name = name.substr(0, 57) + L"...";
            }
            CompactMenuItem* item = AddCompactCommand(
                menu, kFirst + static_cast<UINT>(i), name,
                pairs ? kGlyphPair : 0,
                i < 9 ? L"Ctrl+" + std::to_wstring(i + 1) : L"");
            item->subtle = !favorite.Found();
            if (!pairs && g.smallImages && favorite.icon >= 0) {
                item->icon = ImageList_GetIcon(
                    g.smallImages, favorite.icon,
                    favorite.Found() ? ILD_TRANSPARENT : ILD_BLEND50);
            }
        }
        if (GetMenuItemCount(menu) == 0) {
            auto none = std::make_unique<CompactMenuItem>();
            none->text = pairs ? L"No saved pairs yet" : L"No favorites yet";
            none->disabled = true;
            AddCompactItem(menu, 0, std::move(none));
        }
        AddCompactSeparator(menu);
        if (pairs) {
            bool possible = false;
            bool saved = FindOpenPair(&possible) >= 0;
            auto item = std::make_unique<CompactMenuItem>();
            item->text = saved ? L"Remove the open pair"
                               : L"Save the two open folders";
            item->glyph = saved ? kGlyphDelete : kGlyphAdd;
            item->shortcut = L"Ctrl+Shift+D";
            item->disabled = !possible;
            AddCompactItem(menu, kToggle, std::move(item));
        } else {
            Pidl folder = GetPaneFolder(ActivePane());
            bool saved = folder && FindFavorite(folder.Get()) >= 0;
            std::wstring name =
                folder ? PidlName(folder.Get(), SIGDN_NORMALDISPLAY) : L"";
            if (name.size() > 40) {
                name = name.substr(0, 37) + L"...";
            }
            auto item = std::make_unique<CompactMenuItem>();
            item->text = (saved ? L"Remove \"" : L"Add \"") + name + L"\"";
            item->glyph = saved ? kGlyphDelete : kGlyphAdd;
            item->shortcut = L"Ctrl+D";
            item->disabled = !folder || !CanBeFavorite(folder.Get());
            AddCompactItem(menu, kToggle, std::move(item));
            AddCompactCommand(menu, kOnBar, L"Show favorites on the bar", 0)
                ->checked = g.favoritesOnBar;
        }

        RECT rc = {};
        GetWindowRect(button, &rc);
        UINT command = TrackCompactMenu(menu, {rc.left, rc.bottom + S(2)});
        if (command == kToggle) {
            if (pairs) {
                TogglePair();
            } else {
                ToggleFavorite(ActivePane());
            }
        } else if (command == kOnBar) {
            RunCommand(IDM_FAVORITES_BAR);
        } else if (command >= kFirst &&
                   command - kFirst < g_favorites.size()) {
            int index = static_cast<int>(command - kFirst);
            if (g_compact.rightClick) {
                POINT pt = {};
                GetCursorPos(&pt);
                again = ShowFavoriteContextMenu(index, pt, true);
            } else {
                OpenFavorite(index, IsKeyDown(VK_CONTROL) ? OtherPane()
                                                          : ActivePane());
            }
        }
    }
    RemovePropW(button, L"checked");
    InvalidateRect(button, nullptr, FALSE);
    FocusView(ActivePane());
}

void AddTopRow(HMENU menu) {
    if (!g_compact.buttons.empty()) {
        auto row = std::make_unique<CompactMenuItem>();
        row->topRow = true;
        AddCompactItem(menu, IDC_TOP_ROW, std::move(row));
        AddCompactSeparator(menu);
    }
}

// What other apps add to the classic menu.
void AddExtensionsMenu(HMENU menu,
                       IContextMenu* contextMenu,
                       const std::vector<const ClassicEntry*>& extensions) {
    if (extensions.empty()) {
        return;
    }
    HMENU appMenu = CreateCompactPopup();
    for (const ClassicEntry* entry : extensions) {
        AddMirroredEntry(appMenu, contextMenu, *entry);
    }
    RemoveTrailingSeparator(appMenu);
    if (GetMenuItemCount(appMenu) == 0) {
        DestroyMenu(appMenu);
        return;
    }
    auto item = std::make_unique<CompactMenuItem>();
    item->text = L"App extensions";
    item->glyph = kGlyphExtensions;
    AddCompactItem(menu, 0, std::move(item), appMenu);
}

// "Customize menu", with the settings for the menu of selected items if
// wanted.
void AddCustomizeMenu(HMENU menu, bool forItems) {
    HMENU customize = CreateCompactPopup();
    AddCompactCommand(customize, IDC_SHOW_CLASSIC, L"Show classic menu",
                      kGlyphMore, L"Shift+right-click");
    AddCompactSeparator(customize);
    AddCompactCommand(customize, IDC_BUTTON_LABELS, L"Show button labels", 0)
        ->checked = g.menuLabels;
    if (forItems) {
        AddCompactCommand(customize, IDC_QUICK_SHARE_BUTTON,
                          L"Quick Share button", 0)
            ->checked = g.menuQuickShare;
        AddCompactCommand(customize, IDC_NANAZIP_ON_MENU,
                          L"NanaZip on this menu", 0)
            ->checked = g.menuNanaZip;
    }
    AddCompactCommand(customize, IDC_ALWAYS_CLASSIC,
                      L"Always use the classic menu", 0)
        ->checked = g.classicMenu;
    auto item = std::make_unique<CompactMenuItem>();
    item->text = L"Customize menu";
    item->glyph = kGlyphSettings;
    AddCompactItem(menu, 0, std::move(item), customize);
}

bool HandleCustomizeCommand(UINT command, HWND source, LPARAM lParam) {
    if (command == IDC_SHOW_CLASSIC) {
        g_classicMenuWindow = source;
        g_classicMenuPoint = lParam;
        PostMessageW(g.main, kShowClassicMenu, 0, 0);
    } else if (command == IDC_BUTTON_LABELS) {
        g.menuLabels = !g.menuLabels;
        SaveSettings();
    } else if (command == IDC_QUICK_SHARE_BUTTON) {
        g.menuQuickShare = !g.menuQuickShare;
        SaveSettings();
    } else if (command == IDC_NANAZIP_ON_MENU) {
        g.menuNanaZip = !g.menuNanaZip;
        SaveSettings();
    } else if (command == IDC_ALWAYS_CLASSIC) {
        g.classicMenu = !g.classicMenu;
        SaveSettings();
    } else {
        return false;
    }
    return true;
}

// Entries of the classic menu for an empty spot that DualPane's menu for it
// has in its own way. The rest goes under "App extensions".
bool IsCoveredFolderEntry(const ClassicEntry& entry) {
    static const std::set<std::wstring> verbs = {
        L"refresh", L"paste", L"pastelink",  // Paste shortcut
        L"undo",    L"redo",  L"properties",
        L"{9f156763-7844-4dc4-b2b1-901f640f5155}",  // Open in Terminal
    };
    static const std::set<std::wstring> texts = {
        L"view",  L"sort by",        L"group by",         L"new",
        L"paste", L"paste shortcut", L"open in terminal", L"refresh",
        L"properties",
    };
    return verbs.count(entry.verb) || texts.count(LowerText(entry.text));
}

// Shows DualPane's menu for an empty spot in the folder. New folder, Paste,
// Undo and the New list are Windows' own commands, so they ask, rename and
// undo as in File Explorer.
bool ShowFolderMenu(Pane* pane,
                    IShellView* view,
                    IFolderView2* folderView,
                    HWND source,
                    LPARAM lParam,
                    POINT pt) {
    ComPtr<IContextMenu> contextMenu;
    if (FAILED(view->GetItemObject(SVGIO_BACKGROUND,
                                   IID_PPV_ARGS(contextMenu.Put()))) ||
        !contextMenu) {
        return false;
    }
    // Lets New folder select the folder and start typing its name.
    IUnknown_SetSite(contextMenu.Get(), view);
    HMENU classic = CreatePopupMenu();
    if (FAILED(contextMenu->QueryContextMenu(classic, 0, kClassicFirst,
                                             kClassicLast, CMF_NORMAL))) {
        IUnknown_SetSite(contextMenu.Get(), nullptr);
        DestroyMenu(classic);
        return false;
    }

    std::vector<ClassicEntry> entries =
        ReadClassicMenu(contextMenu.Get(), classic);
    auto findVerb = [](const std::vector<ClassicEntry>& list,
                       PCWSTR verb) -> const ClassicEntry* {
        for (const ClassicEntry& entry : list) {
            if (entry.verb == verb) {
                return &entry;
            }
        }
        return nullptr;
    };
    const ClassicEntry* newMenu = nullptr;
    std::vector<const ClassicEntry*> extensions;
    for (const ClassicEntry& entry : entries) {
        if (entry.submenu && LowerText(entry.text) == L"new") {
            newMenu = &entry;
        } else if (!entry.separator && !entry.text.empty() &&
                   !IsCoveredFolderEntry(entry)) {
            extensions.push_back(&entry);
        }
    }
    std::vector<ClassicEntry> newEntries;
    if (newMenu) {
        InitClassicSubmenu(contextMenu.Get(), *newMenu);
        newEntries = ReadClassicMenu(contextMenu.Get(), newMenu->submenu);
    }

    g_compact = CompactMenu();
    auto addButton = [](TopAction action, PCWSTR label, WCHAR glyph,
                        const ClassicEntry* entry) {
        TopButton button;
        button.action = action;
        button.label = label;
        button.glyph = glyph;
        button.classicId = entry && !entry->disabled ? entry->id : 0;
        button.disabled = !button.classicId && action != TopAction::Refresh;
        g_compact.buttons.push_back(std::move(button));
    };
    addButton(TopAction::NewFolder, L"New folder", kGlyphNewFolder,
              findVerb(newEntries, L"newfolder"));
    addButton(TopAction::Paste, L"Paste", kGlyphPaste,
              findVerb(entries, L"paste"));
    addButton(TopAction::Undo, L"Undo", kGlyphUndo, findVerb(entries, L"undo"));
    addButton(TopAction::Refresh, L"Refresh", kGlyphRefresh, nullptr);

    HMENU menu = CreateCompactPopup();
    AddTopRow(menu);
    AddFolderViewMenus(menu, folderView);
    AddCompactSeparator(menu);
    if (!newEntries.empty()) {
        HMENU submenu = CreateCompactPopup();
        for (const ClassicEntry& entry : newEntries) {
            AddMirroredEntry(submenu, contextMenu.Get(), entry, 1);
        }
        RemoveTrailingSeparator(submenu);
        auto item = std::make_unique<CompactMenuItem>();
        item->text = L"New";
        item->glyph = kGlyphAdd;
        AddCompactItem(menu, 0, std::move(item), submenu);
    }
    // In search results, these are for the folder that was searched.
    std::wstring folder = TerminalFolder(pane);
    if (!folder.empty()) {
        AddTerminalMenu(menu);
        AddCompactSeparator(menu);
        AddCompactCommand(menu, IDC_FOLDER_SIZES, L"Folder sizes", kGlyphChart);
        AddCompactCommand(menu, IDC_FIND_DUPLICATES, L"Find duplicates",
                          kGlyphCopy);
        AddCompactCommand(menu, IDC_FIND_SIMILAR, L"Find similar photos",
                          kGlyphPicture);
        AddCompactCommand(menu, IDC_SORT_PHOTOS, L"Sort photos by date",
                          kGlyphCalendar);
        AddCompactSeparator(menu);
        AddCompactCommand(menu, IDC_COPY_PATH, L"Copy folder path", kGlyphPath);
    }
    Pidl open = GetPaneFolder(pane);
    if (!pane->inSearchResults && open && CanBeFavorite(open.Get())) {
        bool isFavorite = FindFavorite(open.Get()) >= 0;
        AddCompactCommand(menu, IDC_FAVORITE,
                          isFavorite ? L"Remove from Favorites"
                                     : L"Add to Favorites",
                          isFavorite ? kGlyphStarFilled : kGlyphStar);
    }
    AddCompactSeparator(menu);
    const ClassicEntry* properties = findVerb(entries, L"properties");
    if (properties && !properties->disabled) {
        AddCompactCommand(menu, properties->id, L"Properties", kGlyphWrench);
    }
    AddExtensionsMenu(menu, contextMenu.Get(), extensions);
    AddCustomizeMenu(menu, false);

    UINT command = TrackCompactMenu(menu, pt);
    TopButton button = {};
    if (command == IDC_TOP_ROW && g_compact.hot >= 0 &&
        g_compact.hot < static_cast<int>(g_compact.buttons.size())) {
        button = g_compact.buttons[g_compact.hot];
        command = button.classicId;
    }

    HWND viewWindow = nullptr;
    view->GetWindow(&viewWindow);
    if (button.action == TopAction::Refresh) {
        Refresh(pane);
    } else if (command >= kClassicFirst && command <= kClassicLast) {
        bool creates = std::any_of(
            newEntries.begin(), newEntries.end(),
            [&](const ClassicEntry& entry) { return entry.id == command; });
        if (creates && !pane->inSearchResults) {
            ClearSearch(pane);  // The filter could hide the new item
        }
        InvokeClassicCommand(contextMenu.Get(), viewWindow ? viewWindow : source,
                             command, pt);
        if (button.action == TopAction::Undo) {
            FocusView(pane);
        }
    } else if (command == IDC_COPY_PATH) {
        SetClipboardText(L"\"" + folder + L"\"");
    } else if (command == IDC_FAVORITE) {
        ToggleFavorite(pane);
    } else if (command == IDC_FOLDER_SIZES) {
        ShowOpenFolderSizes();
    } else if (command == IDC_FIND_SIMILAR) {
        ShowFindSimilar();
    } else if (command == IDC_SORT_PHOTOS) {
        SortOpenFolderPhotos();
    } else if (command == IDC_FIND_DUPLICATES) {
        ShowFindDuplicates();
    } else if (!HandleTerminalCommand(command, folder) &&
               !HandleFolderViewCommand(command, folderView)) {
        HandleCustomizeCommand(command, source, lParam);
    }

    g_compact.buttons.clear();
    IUnknown_SetSite(contextMenu.Get(), nullptr);
    DestroyMenu(classic);
    return true;
}

// Shows DualPane's menu for the selected items, or for the folder when
// nothing is selected. Returns false to let the folder view show its own
// menu instead.
bool ShowCompactMenu(Pane* pane, HWND source, LPARAM lParam) {
    ComPtr<IShellView> view;
    ComPtr<IFolderView2> folderView;
    ComPtr<IShellItemArray> items;
    DWORD count = 0;
    if (!pane->browser ||
        FAILED(pane->browser->GetCurrentView(IID_PPV_ARGS(view.Put()))) ||
        FAILED(view->QueryInterface(IID_PPV_ARGS(folderView.Put())))) {
        return false;
    }
    HWND viewWindow = nullptr;
    view->GetWindow(&viewWindow);

    // Where to show it: at the mouse, or for the menu key, near the view's
    // corner if the mouse isn't over the view.
    POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    if (pt.x == -1 && pt.y == -1) {
        RECT rc = {};
        GetWindowRect(viewWindow ? viewWindow : source, &rc);
        GetCursorPos(&pt);
        if (!PtInRect(&rc, pt)) {
            pt = {rc.left + S(40), rc.top + S(40)};
        }
    } else if (IsWindowClass(WindowFromPoint(pt), L"SysHeader32")) {
        return false;  // The column headings have their own menu
    }
    SetActivePane(pane->index);

    int selected = 0;
    if (SUCCEEDED(folderView->ItemCount(SVGIO_SELECTION, &selected)) &&
        selected == 0) {
        return ShowFolderMenu(pane, view.Get(), folderView.Get(), source,
                              lParam, pt);
    }
    if (FAILED(folderView->GetSelection(FALSE, items.Put())) || !items ||
        FAILED(items->GetCount(&count)) || count == 0) {
        return false;
    }

    ComPtr<IContextMenu> contextMenu;
    if (FAILED(view->GetItemObject(SVGIO_SELECTION,
                                   IID_PPV_ARGS(contextMenu.Put()))) ||
        !contextMenu) {
        return false;
    }
    HMENU classic = CreatePopupMenu();
    if (FAILED(contextMenu->QueryContextMenu(
            classic, 0, kClassicFirst, kClassicLast,
            CMF_NORMAL | CMF_CANRENAME | CMF_ITEMMENU))) {
        DestroyMenu(classic);
        return false;
    }

    // What's selected.
    bool singleFolder = false;
    bool allFiles = true;
    bool canRename = false;
    std::wstring extension;
    std::wstring firstPath;
    Pidl firstPidl;
    std::vector<std::wstring> filePaths;  // For "Convert to"
    std::vector<std::wstring> allPaths;   // Files and folders
    for (DWORD i = 0; i < count; i++) {
        ComPtr<IShellItem> item;
        if (FAILED(items->GetItemAt(i, item.Put()))) {
            allFiles = false;
            continue;
        }
        SFGAOF attributes = 0;
        item->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM | SFGAO_CANRENAME |
                                SFGAO_FILESYSTEM,
                            &attributes);
        bool folder = (attributes & SFGAO_FOLDER) && !(attributes & SFGAO_STREAM);
        canRename = canRename || (attributes & SFGAO_CANRENAME);
        PWSTR name = nullptr;
        std::wstring itemExtension;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &name))) {
            itemExtension = LowerText(PathFindExtensionW(name));
            CoTaskMemFree(name);
        }
        if (attributes & SFGAO_FILESYSTEM) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                allPaths.push_back(path);
                if (!folder) {
                    filePaths.push_back(path);
                }
                CoTaskMemFree(path);
            }
        }
        if (folder || itemExtension.empty() ||
            (i > 0 && itemExtension != extension)) {
            allFiles = false;
        }
        if (i == 0) {
            extension = itemExtension;
            singleFolder = folder && count == 1;
            SHGetIDListFromObject(item.Get(), firstPidl.Put());
            PWSTR path = nullptr;
            if ((attributes & SFGAO_FILESYSTEM) &&
                SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                firstPath = path;
                CoTaskMemFree(path);
            }
        }
    }

    // Read the classic menu.
    std::vector<ClassicEntry> entries =
        ReadClassicMenu(contextMenu.Get(), classic);
    UINT defaultId = GetMenuDefaultItem(classic, FALSE, 0);
    auto findVerb = [&](PCWSTR verb) -> UINT {
        for (const ClassicEntry& entry : entries) {
            if (entry.verb == verb) {
                return entry.id;
            }
        }
        return 0;
    };
    const ClassicEntry* quickShare = nullptr;
    const ClassicEntry* nanaZip = nullptr;
    std::vector<const ClassicEntry*> mainVerbs;
    std::vector<const ClassicEntry*> extensions;
    for (const ClassicEntry& entry : entries) {
        if (entry.separator || entry.text.empty() || entry.id == defaultId ||
            IsCoveredClassicEntry(entry)) {
            continue;
        }
        if (!quickShare && !entry.submenu && IsQuickShareEntry(entry)) {
            quickShare = &entry;
        }
        if (!nanaZip && IsNanaZipEntry(entry)) {
            nanaZip = &entry;
            if (g.menuNanaZip) {
                continue;  // On the main menu instead
            }
        }
        if (!entry.submenu && IsMainMenuVerb(entry.verb)) {
            mainVerbs.push_back(&entry);
        } else {
            extensions.push_back(&entry);
        }
    }
    UINT shareId = findVerb(L"modernshare");
    if (!shareId) {
        for (const ClassicEntry& entry : entries) {
            if (!entry.submenu && LowerText(entry.text) == L"share") {
                shareId = entry.id;
            }
        }
    }

    // The row of buttons.
    g_compact = CompactMenu();
    auto addButton = [](TopAction action, PCWSTR label, WCHAR glyph,
                        UINT classicId, HBITMAP bitmap = nullptr) {
        TopButton button;
        button.action = action;
        button.label = label;
        button.glyph = glyph;
        button.classicId = classicId;
        button.bitmap = bitmap;
        g_compact.buttons.push_back(std::move(button));
    };
    if (UINT id = findVerb(L"cut")) {
        addButton(TopAction::Cut, L"Cut", kGlyphCut, id);
    }
    if (UINT id = findVerb(L"copy")) {
        // Right-click it to copy to the other pane instead.
        addButton(TopAction::Copy, L"Copy", kGlyphCopy, id);
    }
    if (findVerb(L"cut")) {
        addButton(TopAction::Move, L"Move", kGlyphMove, 0);
    }
    if (canRename) {
        addButton(TopAction::Rename, L"Rename", kGlyphRename, 0);
    }
    if (shareId) {
        addButton(TopAction::Share, L"Share", kGlyphShare, shareId);
    }
    if (quickShare && g.menuQuickShare) {
        addButton(TopAction::QuickShare, L"Quick Share", kGlyphShare,
                  quickShare->id, quickShare->bitmap);
    }
    if (UINT id = findVerb(L"delete")) {
        addButton(TopAction::Delete, L"Delete", kGlyphDelete, id);
    }

    HMENU menu = CreateCompactPopup();
    AddTopRow(menu);

    // Open, with the default app's icon when there is one.
    if (singleFolder || defaultId) {
        CompactMenuItem* open =
            AddCompactCommand(menu, IDC_OPEN, L"Open", kGlyphOpen, L"Enter");
        if (singleFolder) {
            open->glyph = kGlyphOpen;
        }
        if (allFiles) {
            g_compact.apps = ListOpenWithApps(extension);
            WCHAR exe[MAX_PATH] = {};
            DWORD size = ARRAYSIZE(exe);
            if (!g_compact.apps.empty() &&
                SUCCEEDED(AssocQueryStringW(ASSOCF_NOTRUNCATE,
                                            ASSOCSTR_EXECUTABLE,
                                            extension.c_str(), nullptr, exe,
                                            &size))) {
                for (const OpenWithApp& app : g_compact.apps) {
                    if (_wcsicmp(HandlerPath(app.handler.Get()).c_str(), exe) ==
                        0) {
                        open->icon = OpenWithAppIcon(app.handler.Get());
                        break;
                    }
                }
            }
        }
    }
    if (singleFolder) {
        AddCompactCommand(menu, IDC_OPEN_OTHER_PANE, L"Open in other pane",
                          kGlyphOpenPane, L"Ctrl+M");
        if (!firstPath.empty()) {
            AddTerminalMenu(menu);
        }
    }
    if (allFiles) {
        HMENU openWith = CreateCompactPopup();
        for (size_t i = 0; i < g_compact.apps.size(); i++) {
            CompactMenuItem* app = AddCompactCommand(
                openWith, IDC_OPEN_WITH_FIRST + static_cast<UINT>(i),
                g_compact.apps[i].name, 0);
            app->icon = OpenWithAppIcon(g_compact.apps[i].handler.Get());
        }
        if (count == 1 && !firstPath.empty()) {
            AddCompactSeparator(openWith);
            AddCompactCommand(openWith, IDC_CHOOSE_APP, L"Choose another app",
                              0);
        }
        RemoveTrailingSeparator(openWith);
        if (GetMenuItemCount(openWith) > 0) {
            auto item = std::make_unique<CompactMenuItem>();
            item->text = L"Open with";
            item->glyph = kGlyphOpenWith;
            AddCompactItem(menu, 0, std::move(item), openWith);
        } else {
            DestroyMenu(openWith);
        }
    }
    // Windows' own commands, each in the section it fits.
    auto addVerbs = [&](std::initializer_list<PCWSTR> verbs) {
        for (const ClassicEntry* entry : mainVerbs) {
            if (std::find(verbs.begin(), verbs.end(), entry->verb) ==
                verbs.end()) {
                continue;
            }
            size_t before = g_compact.items.size();
            AddMirroredEntry(menu, contextMenu.Get(), *entry);
            if (!entry->bitmap && g_compact.items.size() > before) {
                CompactMenuItem* added = g_compact.items.back().get();
                added->glyph = GlyphForVerb(entry->verb);
                added->mirrored = entry->verb == L"rotate270";
            }
        }
    };
    addVerbs({L"runas", L"runasuser", L"mount", L"eject", L"install"});

    // What can be done with pictures, videos and documents.
    AddCompactSeparator(menu);
    const ClassicEntry* rotateLeft = nullptr;
    const ClassicEntry* rotateRight = nullptr;
    for (const ClassicEntry* entry : mainVerbs) {
        if (entry->verb == L"rotate270") {
            rotateLeft = entry;
        } else if (entry->verb == L"rotate90") {
            rotateRight = entry;
        }
    }
    if (rotateLeft && rotateRight) {
        for (const ClassicEntry* entry : {rotateLeft, rotateRight}) {
            TopButton button;
            button.action = entry == rotateLeft ? TopAction::RotateLeft
                                                : TopAction::RotateRight;
            button.label = entry->text;
            button.glyph = kGlyphTurn;
            button.classicId = entry->id;
            g_compact.rotate.push_back(std::move(button));
        }
        auto row = std::make_unique<CompactMenuItem>();
        row->rotateRow = true;
        // Gray for a photo that can't be changed, such as a read-only one.
        row->disabled = rotateLeft->disabled || rotateRight->disabled;
        AddCompactItem(menu, IDC_ROTATE_ROW, std::move(row));
    } else {
        addVerbs({L"rotate270", L"rotate90"});
    }
    bool onlyFiles = filePaths.size() == count;
    if (onlyFiles) {
        AddTrimMenu(menu, filePaths);
    }
    AddResizeMenu(menu, filePaths);
    if (HMENU convert = BuildConvertMenu(filePaths)) {
        auto item = std::make_unique<CompactMenuItem>();
        item->text = L"Convert to";
        item->glyph = kGlyphConvertMenu;
        AddCompactItem(menu, 0, std::move(item), convert);
    }
    addVerbs({L"setdesktopwallpaper"});

    AddCompactSeparator(menu);
    AddCompactCommand(menu, IDC_COPY_PATH, L"Copy as path", kGlyphPath,
                      L"Ctrl+Shift+C");
    if (!allPaths.empty() && allPaths.size() == count) {
        AddCompactCommand(menu, IDC_BASKET,
                          AllInBasket(allPaths) ? L"Remove from basket"
                                                : L"Add to basket",
                          kGlyphBasket, L"Ctrl+B");
    }
    if (nanaZip && g.menuNanaZip) {
        AddMirroredEntry(menu, contextMenu.Get(), *nanaZip);
    }
    if (singleFolder && firstPidl && CanBeFavorite(firstPidl.Get())) {
        bool isFavorite = FindFavorite(firstPidl.Get()) >= 0;
        AddCompactCommand(menu, IDC_FAVORITE,
                          isFavorite ? L"Remove from Favorites"
                                     : L"Add to Favorites",
                          isFavorite ? kGlyphStarFilled : kGlyphStar);
    }
    addVerbs({L"pintostartscreen", L"taskbarpin", L"taskbarunpin"});
    HMENU tools = CreateCompactPopup();
    if (onlyFiles) {
        AddCheckMenu(tools, pane, filePaths);
    }
    if (allPaths.size() == count) {
        AddSizesMenu(tools, allPaths);
        AddLocksMenu(tools, allPaths);
        AddDuplicatesMenu(tools, allPaths);
        AddSimilarMenu(tools, allPaths);
        AddPhotosMenu(tools, allPaths);
    }
    if (GetMenuItemCount(tools) > 0) {
        auto item = std::make_unique<CompactMenuItem>();
        item->text = filePaths.empty() ? L"Folder tools" : L"File tools";
        item->glyph = kGlyphFileTools;
        AddCompactItem(menu, 0, std::move(item), tools);
    } else {
        DestroyMenu(tools);
    }

    AddCompactSeparator(menu);
    if (UINT id = findVerb(L"properties")) {
        AddCompactCommand(menu, id, L"Properties", kGlyphWrench, L"Alt+Enter");
    }

    AddExtensionsMenu(menu, contextMenu.Get(), extensions);
    AddCustomizeMenu(menu, true);

    HWND owner = viewWindow ? viewWindow : source;
    UINT command = TrackCompactMenu(menu, pt, [&](UINT chosen) {
        // The menu stays open, to turn a photo twice or back again.
        int index = g_compact.rotateHot;
        if (chosen != IDC_ROTATE_ROW || index < 0 ||
            index >= static_cast<int>(g_compact.rotate.size())) {
            return false;
        }
        if (count == 1 && !firstPath.empty()) {
            WatchPreviewFile(pane, firstPath);
        }
        InvokeClassicCommand(contextMenu.Get(), owner,
                             g_compact.rotate[index].classicId, pt);
        return IsWindow(owner) != FALSE;
    });
    int hot = g_compact.hot;
    bool rightClick = g_compact.rightClick;

    if (HandleConvertCommand(command, pane, filePaths) ||
        HandleResizeCommand(command, pane, filePaths) ||
        HandleTrimCommand(command, pane, filePaths) ||
        HandleCheckCommand(command, pane, filePaths) ||
        HandleLocksCommand(command, allPaths) ||
        HandleDuplicatesCommand(command, pane, allPaths) ||
        HandleSizesCommand(command, pane, allPaths) ||
        HandleSimilarCommand(command, pane, allPaths) ||
        HandlePhotosCommand(command, pane, allPaths) ||
        HandleTerminalCommand(command, firstPath)) {
        // Done
    } else if (command >= kClassicFirst && command <= kClassicLast) {
        InvokeClassicCommand(contextMenu.Get(), owner, command, pt);
    } else if (command == IDC_TOP_ROW && hot >= 0 &&
               hot < static_cast<int>(g_compact.buttons.size())) {
        const TopButton& button = g_compact.buttons[hot];
        if (button.action == TopAction::Rename) {
            if (count < 2 || !ShowBatchRename(pane)) {
                folderView->DoRename();
            }
        } else if (button.action == TopAction::Move) {
            TransferSelection(true);
        } else if (button.action == TopAction::Copy && rightClick) {
            TransferSelection(false);
        } else if (button.classicId) {
            InvokeClassicCommand(contextMenu.Get(), owner, button.classicId,
                                 pt);
        }
    } else if (command == IDC_OPEN) {
        if (singleFolder && firstPidl) {
            Navigate(pane, firstPidl.Get());
        } else if (defaultId) {
            InvokeClassicCommand(contextMenu.Get(), owner, defaultId, pt);
        }
    } else if (command == IDC_OPEN_OTHER_PANE && firstPidl) {
        Navigate(g.panes[1 - pane->index], firstPidl.Get());
    } else if (command == IDC_COPY_PATH) {
        CopyItemPaths(items.Get());
    } else if (command == IDC_BASKET) {
        ToggleInBasket(allPaths);
    } else if (command == IDC_FAVORITE && firstPidl) {
        int index = FindFavorite(firstPidl.Get());
        if (index >= 0) {
            g_favorites.erase(g_favorites.begin() + index);
            OnFavoritesChanged();
        } else if (AddFavorite(firstPidl.Get())) {
            OnFavoritesChanged();
        } else {
            MessageBeep(MB_ICONINFORMATION);
        }
    } else if (command >= IDC_OPEN_WITH_FIRST &&
               command <= IDC_OPEN_WITH_LAST &&
               command - IDC_OPEN_WITH_FIRST < g_compact.apps.size()) {
        ComPtr<IDataObject> data;
        if (SUCCEEDED(items->BindToHandler(nullptr, BHID_DataObject,
                                           IID_PPV_ARGS(data.Put())))) {
            g_compact.apps[command - IDC_OPEN_WITH_FIRST].handler->Invoke(
                data.Get());
        }
    } else if (command == IDC_CHOOSE_APP && !firstPath.empty()) {
        OPENASINFO info = {};
        info.pcszFile = firstPath.c_str();
        info.oaifInFlags = OAIF_ALLOW_REGISTRATION | OAIF_REGISTER_EXT |
                           OAIF_EXEC;
        SHOpenWithDialog(owner, &info);
    } else {
        HandleCustomizeCommand(command, source, lParam);
    }

    g_compact.buttons.clear();
    g_compact.rotate.clear();
    g_compact.apps.clear();
    DestroyMenu(classic);
    return true;
}

// Shows the folder view's own menu, after "Show classic menu".
void ShowClassicMenuNow() {
    HWND target = g_classicMenuWindow;
    g_classicMenuWindow = nullptr;
    if (!target || !IsWindow(target)) {
        return;
    }
    g_classicMenuOnce = true;
    SendMessageW(target, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(target),
                 g_classicMenuPoint);
    g_classicMenuOnce = false;
}

LRESULT CALLBACK ViewMenuSubclassProc(HWND hWnd,
                                      UINT uMsg,
                                      WPARAM wParam,
                                      LPARAM lParam,
                                      UINT_PTR,
                                      DWORD_PTR refData) {
    if (uMsg == WM_CONTEXTMENU && !g_compact.active && !g_classicMenuOnce &&
        !g.classicMenu) {
        bool keyboard = GET_X_LPARAM(lParam) == -1 && GET_Y_LPARAM(lParam) == -1;
        // Shift+right-click shows the classic menu, as in File Explorer.
        if ((keyboard || !IsKeyDown(VK_SHIFT)) &&
            ShowCompactMenu(reinterpret_cast<Pane*>(refData), hWnd, lParam)) {
            return 0;
        }
    }
    if (uMsg == WM_NCDESTROY) {
        RemovePropW(hWnd, L"DualPaneDropTarget");
        RemoveWindowSubclass(hWnd, ViewMenuSubclassProc, 1);
    }
    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

// Dragging files between the panes. Windows' own drop handling asks about
// names that clash in its own way, so DualPane stands in front of it: files
// from one of the panes, or from File Explorer, are copied or moved like the
// buttons do it, and everything else is passed on.

struct PaneDrop {
    std::vector<std::wstring> paths;
    std::wstring folder;
    bool move = false;
};
std::unique_ptr<PaneDrop> g_paneDrop;
std::wstring g_dropReport;  // What happened to the last one

void FinishPaneDrop() {
    std::unique_ptr<PaneDrop> drop = std::move(g_paneDrop);
    if (!drop) {
        return;
    }
    ComPtr<IShellItemArray> items = ItemsFromPaths(drop->paths);
    Pidl folder;
    SHParseDisplayName(drop->folder.c_str(), nullptr, folder.Put(), 0, nullptr);
    if (!items || !folder) {
        MessageBeep(MB_ICONWARNING);
        return;
    }
    Pidl source;
    SHParseDisplayName(ParentPath(drop->paths[0]).c_str(), nullptr,
                       source.Put(), 0, nullptr);
    std::vector<std::wstring> names;
    TransferItems(items.Get(), folder.Get(),
                  PidlName(source.Get(), SIGDN_NORMALDISPLAY), drop->move,
                  &names);
    // Select them where they are now, as Windows does.
    for (Pane* pane : g.panes) {
        std::wstring shown = SaveFolderPath(GetPaneFolder(pane).Get());
        if (!names.empty() &&
            _wcsicmp(shown.c_str(), drop->folder.c_str()) == 0) {
            pane->pendingSelect = names;
            pane->pendingSelectFolder = shown;
            pane->pendingSelectUntil = GetTickCount64() + 10000;
        }
    }
}

// The names of what's under the mouse in a folder view. False if that can't be
// told. In a list with columns the mouse is on a cell, which is called like its
// column. The row around it has the item's name.
bool NamesUnderMouse(HWND view, POINT point, std::vector<std::wstring>& names) {
    using FromWindow = HRESULT(WINAPI*)(HWND, DWORD, REFIID, void**);
    static const auto fromWindow =
        reinterpret_cast<FromWindow>(reinterpret_cast<void*>(GetProcAddress(
            LoadLibraryW(L"oleacc.dll"), "AccessibleObjectFromWindow")));
    ComPtr<IAccessible> at;
    if (!fromWindow ||
        FAILED(fromWindow(view, static_cast<DWORD>(OBJID_CLIENT),
                          IID_IAccessible,
                          reinterpret_cast<void**>(at.Put())))) {
        return false;
    }
    // Down to the smallest thing under the mouse
    long child = CHILDID_SELF;
    for (int depth = 0;; depth++) {
        VARIANT hit;
        VariantInit(&hit);
        if (depth == 20 || FAILED(at->accHitTest(point.x, point.y, &hit))) {
            return false;
        }
        if (hit.vt == VT_DISPATCH && hit.pdispVal) {
            ComPtr<IAccessible> next;
            hit.pdispVal->QueryInterface(IID_IAccessible,
                                         reinterpret_cast<void**>(next.Put()));
            VariantClear(&hit);
            if (!next) {
                return false;
            }
            at = std::move(next);
            continue;
        }
        if (hit.vt != VT_I4) {
            VariantClear(&hit);
            return false;
        }
        child = hit.lVal;
        break;
    }
    // And back up to the list
    for (int depth = 0; depth < 20; depth++) {
        VARIANT self;
        self.vt = VT_I4;
        self.lVal = child;
        VARIANT role;
        VariantInit(&role);
        if (FAILED(at->get_accRole(self, &role)) || role.vt != VT_I4) {
            VariantClear(&role);
            return false;
        }
        if (role.lVal == ROLE_SYSTEM_LIST || role.lVal == ROLE_SYSTEM_PANE ||
            role.lVal == ROLE_SYSTEM_CLIENT ||
            role.lVal == ROLE_SYSTEM_WINDOW) {
            return true;
        }
        BSTR text = nullptr;
        if (at->get_accName(self, &text) == S_OK && text && *text) {
            names.push_back(text);
        }
        SysFreeString(text);
        if (child != CHILDID_SELF) {
            child = CHILDID_SELF;
            continue;
        }
        ComPtr<IDispatch> parent;
        ComPtr<IAccessible> next;
        if (at->get_accParent(parent.Put()) != S_OK || !parent.Get() ||
            FAILED(parent->QueryInterface(
                IID_IAccessible, reinterpret_cast<void**>(next.Put())))) {
            return false;
        }
        at = std::move(next);
    }
    return false;
}

// Whether files can be dropped on it, like on a zip file or a program.
bool TakesDrops(const std::wstring& path) {
    ComPtr<IShellItem> item;
    SFGAOF attributes = 0;
    return FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr,
                                              IID_PPV_ARGS(item.Put()))) ||
           FAILED(item->GetAttributes(SFGAO_DROPTARGET, &attributes)) ||
           (attributes & SFGAO_DROPTARGET);
}

// What Windows says a drop would do: "Move to Music" has the name "Music".
bool ReadDropDescription(IDataObject* data, DROPDESCRIPTION& description) {
    static const CLIPFORMAT format =
        static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"DropDescription"));
    FORMATETC request = {format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium = {};
    if (FAILED(data->GetData(&request, &medium))) {
        return false;
    }
    bool read = false;
    if (medium.tymed == TYMED_HGLOBAL &&
        GlobalSize(medium.hGlobal) >= sizeof(description)) {
        if (void* memory = GlobalLock(medium.hGlobal)) {
            memcpy(&description, memory, sizeof(description));
            GlobalUnlock(medium.hGlobal);
            description.szInsert[MAX_PATH - 1] = 0;
            read = true;
        }
    }
    ReleaseStgMedium(&medium);
    return read;
}

// What in the folder shows this name and takes files that are dropped on it.
// Zip files, shortcuts and programs do, and their extension may be hidden.
struct DropMatches {
    bool folder = false;
    bool file = false;
};

DropMatches FindDropMatches(const std::wstring& start,
                            const std::wstring& name) {
    DropMatches matches;
    if (name.empty() ||
        name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) {
        return matches;
    }
    matches.folder = IsFolderPath(start + name);
    WIN32_FIND_DATAW found = {};
    HANDLE find = FindFirstFileW((start + name + L"*").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) {
        return matches;
    }
    do {
        std::wstring file = found.cFileName;
        size_t dot = file.rfind(L'.');
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            (_wcsicmp(file.c_str(), name.c_str()) == 0 ||
             (dot != std::wstring::npos &&
              _wcsicmp(file.substr(0, dot).c_str(), name.c_str()) == 0)) &&
            TakesDrops(start + file)) {
            matches.file = true;
        }
    } while (!matches.file && FindNextFileW(find, &found));
    FindClose(find);
    return matches;
}

// Whether there's a file or folder whose path starts like this.
bool StartsFileName(const std::wstring& path) {
    WIN32_FIND_DATAW found = {};
    HANDLE find = FindFirstFileW((path + L"*").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) {
        return false;
    }
    FindClose(find);
    return true;
}

// The folder on disk a drop on this pane goes to: the open one, or one of the
// folders in it. Empty if that isn't certain. `name` is what Windows calls it,
// if it said so. `why` gets how that was worked out, for the report.
std::wstring PaneDropFolder(Pane* pane,
                            HWND view,
                            POINT point,
                            const std::wstring& name,
                            std::wstring& why) {
    Pidl open = GetPaneFolder(pane);
    std::wstring path = SaveFolderPath(open.Get());
    if (path.empty() || !IsFolderPath(path)) {
        why = L"the pane's folder isn't on disk";
        return L"";
    }
    bool library = PidlName(open.Get(), SIGDN_FILESYSPATH).empty();
    std::wstring start = path.back() == L'\\' ? path : path + L"\\";
    std::wstring openName = PidlName(open.Get(), SIGDN_NORMALDISPLAY);
    bool isOpen = _wcsicmp(openName.c_str(), name.c_str()) == 0;
    DropMatches matches = FindDropMatches(start, name);
    if (isOpen && !matches.folder && !matches.file && !library) {
        return path;
    }
    if (!isOpen && matches.folder && !matches.file && !library) {
        return start + name;
    }
    // The name alone doesn't settle it, so see what the mouse is on.
    if (library && !isOpen) {
        why = L"a folder in a library";
        return L"";
    }
    std::vector<std::wstring> under;
    if (!NamesUnderMouse(view, point, under)) {
        why = L"can't tell what's under the mouse";
        return L"";
    }
    for (const std::wstring& item : under) {
        bool blocked = false;
        if (!name.empty()) {
            // Something in the folder has that name, and the mouse is on it.
            blocked = _wcsicmp(item.c_str(), name.c_str()) == 0;
        } else {
            // Anything that takes files, or that isn't known by this name on
            // disk, like a folder with a translated name.
            DropMatches on = FindDropMatches(start, item);
            blocked = on.folder || on.file || !StartsFileName(start + item);
        }
        if (blocked) {
            why = L"the mouse was on \"" + item + L"\"";
            return L"";
        }
    }
    if (!isOpen && matches.file) {
        why = L"a file with that name";
        return L"";
    }
    return path;
}

// Whether the drag comes from File Explorer or the like, with files that stay
// where they are once the drag is over. Programs that unpack files for a drag
// don't have Windows' own list of items, or use the temporary folder.
bool IsFromExplorer(IDataObject* data) {
    static const CLIPFORMAT format = static_cast<CLIPFORMAT>(
        RegisterClipboardFormatW(L"Shell IDList Array"));
    FORMATETC request = {format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return data->QueryGetData(&request) == S_OK;
}

bool IsTemporary(const std::wstring& path) {
    WCHAR folder[MAX_PATH + 1] = {};
    WCHAR full[MAX_PATH + 1] = {};
    GetTempPathW(ARRAYSIZE(folder), folder);
    if (!GetLongPathNameW(folder, full, ARRAYSIZE(full))) {
        wcscpy_s(full, folder);
    }
    return _wcsnicmp(path.c_str(), full, wcslen(full)) == 0 ||
           _wcsnicmp(path.c_str(), folder, wcslen(folder)) == 0;
}

// Windows adds flags to what a drop does, like DROPEFFECT_SCROLL. Newer
// versions have ones that aren't documented, such as 0x20000000.
constexpr DWORD kDropKinds =
    DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;

class PaneDropTarget final : public IDropTarget {
   public:
    PaneDropTarget(int pane, HWND view, IDropTarget* inner)
        : pane_(pane), view_(view) {
        inner->AddRef();
        *inner_.Put() = inner;
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG refs = --refs_;
        if (refs == 0) {
            delete this;
        }
        return refs;
    }

    IFACEMETHODIMP DragEnter(IDataObject* data,
                             DWORD keys,
                             POINTL pt,
                             DWORD* effect) override {
        // While DualPane itself is the source, one of its windows has the
        // mouse. Dragging with the right button shows Windows' menu.
        ours_ = GetCapture() != nullptr;
        rightButton_ = keys & MK_RBUTTON;
        HRESULT hr = inner_->DragEnter(data, keys, pt, effect);
        effect_ = *effect & kDropKinds;
        return hr;
    }
    IFACEMETHODIMP DragOver(DWORD keys, POINTL pt, DWORD* effect) override {
        HRESULT hr = inner_->DragOver(keys, pt, effect);
        effect_ = *effect & kDropKinds;
        return hr;
    }
    IFACEMETHODIMP DragLeave() override { return inner_->DragLeave(); }

    IFACEMETHODIMP Drop(IDataObject* data,
                        DWORD keys,
                        POINTL pt,
                        DWORD* effect) override {
        auto drop = std::make_unique<PaneDrop>();
        std::wstring why;
        if (rightButton_) {
            why = L"right mouse button";
        } else if (g_paneDrop) {
            why = L"another drop is still going on";
        } else if (!ours_ && !IsFromExplorer(data)) {
            why = L"from another program";
        } else if (Plan(data, {pt.x, pt.y}, *drop, why)) {
            why.clear();
        }
        g_dropReport = why.empty() ? L"handled by DualPane"
                                   : L"left to Windows: " + why;
        if (!why.empty()) {
            return inner_->Drop(data, keys, pt, effect);
        }
        inner_->DragLeave();
        // The source mustn't delete anything, and it has to finish first.
        *effect = DROPEFFECT_NONE;
        g_paneDrop = std::move(drop);
        if (!ours_) {
            SetForegroundWindow(g.main);
        }
        PostMessageW(g.main, kPaneDrop, 0, 0);
        return S_OK;
    }

   private:
    // Only for files and folders on disk, going to a folder on disk.
    // `why` gets what went wrong otherwise.
    bool Plan(IDataObject* data,
              POINT point,
              PaneDrop& drop,
              std::wstring& why) const {
        DROPDESCRIPTION description = {};
        if (effect_ != DROPEFFECT_COPY && effect_ != DROPEFFECT_MOVE) {
            why = L"neither copy nor move (" + std::to_wstring(effect_) + L")";
            return false;
        }
        // Without a description, or with an unknown one, the place of the
        // mouse has to do.
        bool described = ReadDropDescription(data, description);
        if (described && description.type != DROPIMAGE_COPY &&
            description.type != DROPIMAGE_MOVE &&
            description.type != DROPIMAGE_INVALID &&
            description.type != DROPIMAGE_NOIMAGE) {
            why = L"another kind of drop (" +
                  std::to_wstring(static_cast<int>(description.type)) + L")";
            return false;
        }
        std::wstring name = described ? description.szInsert : L"";
        drop.move = effect_ == DROPEFFECT_MOVE;
        drop.folder =
            PaneDropFolder(g.panes[pane_], view_, point, name, why);
        if (!why.empty()) {
            why += L"; Windows said \"" + name + L"\"";
        }
        ComPtr<IShellItemArray> items;
        DWORD count = 0;
        if (drop.folder.empty()) {
            return false;
        }
        why = L"not only files on disk";
        if (FAILED(SHCreateShellItemArrayFromDataObject(
                data, IID_PPV_ARGS(items.Put()))) ||
            FAILED(items->GetCount(&count)) || count == 0) {
            return false;
        }
        bool elsewhere = false;
        for (DWORD i = 0; i < count; i++) {
            ComPtr<IShellItem> item;
            if (FAILED(items->GetItemAt(i, item.Put()))) {
                return false;
            }
            std::wstring path = FileSystemPath(item.Get());
            std::wstring parent = ParentPath(path);
            size_t length = path.size();
            if (parent.empty() ||
                GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES ||
                (!ours_ && IsTemporary(path)) ||
                // A folder into itself: Windows explains that.
                (_wcsnicmp(drop.folder.c_str(), path.c_str(), length) == 0 &&
                 (drop.folder.size() == length ||
                  drop.folder[length] == L'\\'))) {
                return false;
            }
            elsewhere |= _wcsicmp(parent.c_str(), drop.folder.c_str()) != 0;
            drop.paths.push_back(path);
        }
        why = L"already in that folder";
        return elsewhere || !drop.move;
    }

    ULONG refs_ = 1;
    int pane_;
    HWND view_;
    ComPtr<IDropTarget> inner_;
    bool ours_ = false;       // From one of the panes
    bool rightButton_ = false;
    DWORD effect_ = DROPEFFECT_NONE;
};

// Puts a PaneDropTarget in front of the window's own drop target. OLE keeps
// that in a window property. If it isn't there, the view itself is one.
constexpr WCHAR kOurDropTarget[] = L"DualPaneDropTarget";

void HookDropTarget(HWND window, Pane* pane, IShellView* view) {
    constexpr WCHAR kOleTarget[] = L"OleDropTargetInterface";
    HANDLE known = GetPropW(window, kOurDropTarget);
    ComPtr<IDropTarget> target;
    if (auto* registered =
            static_cast<IDropTarget*>(GetPropW(window, kOleTarget))) {
        if (registered == known) {
            return;
        }
        registered->AddRef();
        *target.Put() = registered;
    } else if (known || !IsWindowClass(window, L"DirectUIHWND") ||
               FAILED(view->QueryInterface(IID_PPV_ARGS(target.Put())))) {
        return;
    }
    auto* ours = new PaneDropTarget(pane->index, window, target.Get());
    if (SUCCEEDED(RevokeDragDrop(window))) {
        if (SUCCEEDED(RegisterDragDrop(window, ours))) {
            HANDLE now = GetPropW(window, kOleTarget);
            SetPropW(window, kOurDropTarget, now ? now : window);
        } else {
            RegisterDragDrop(window, target.Get());
        }
    }
    ours->Release();
}

struct ViewHook {
    Pane* pane;
    IShellView* view;
};

BOOL CALLBACK HookViewChild(HWND child, LPARAM lParam) {
    if (IsWindowClass(child, L"DirectUIHWND") ||
        IsWindowClass(child, L"DUIViewWndClassName") ||
        IsWindowClass(child, L"SysListView32")) {
        auto* hook = reinterpret_cast<ViewHook*>(lParam);
        SetWindowSubclass(child, ViewMenuSubclassProc, 1,
                          reinterpret_cast<DWORD_PTR>(hook->pane));
        HookDropTarget(child, hook->pane, hook->view);
    }
    return TRUE;
}

// Catches right-clicks on the folder view. Its windows change when the pane
// goes to another folder, so this runs again then (and with the status
// timer, in case the view adds windows later).
void HookPaneView(Pane* pane) {
    ComPtr<IShellView> view;
    HWND viewWindow = nullptr;
    if (!pane || !pane->browser ||
        FAILED(pane->browser->GetCurrentView(IID_PPV_ARGS(view.Put()))) ||
        FAILED(view->GetWindow(&viewWindow)) || !viewWindow) {
        return;
    }
    SetWindowSubclass(viewWindow, ViewMenuSubclassProc, 1,
                      reinterpret_cast<DWORD_PTR>(pane));
    HookDropTarget(viewWindow, pane, view.Get());
    ViewHook hook = {pane, view.Get()};
    EnumChildWindows(viewWindow, HookViewChild,
                     reinterpret_cast<LPARAM>(&hook));
}

// Shows what happened to the last drop, to find out why one was left to
// Windows. Nothing is sent anywhere.
void ShowDropReport() {
    WCHAR build[32] = L"";
    DWORD size = sizeof(build);
    RegGetValueW(HKEY_LOCAL_MACHINE,
                 L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                 L"CurrentBuildNumber", RRF_RT_REG_SZ, nullptr, build, &size);
    DWORD revision = 0;
    size = sizeof(revision);
    RegGetValueW(HKEY_LOCAL_MACHINE,
                 L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"UBR",
                 RRF_RT_REG_DWORD, nullptr, &revision, &size);
    std::wstring text = L"DualPane " + ShortVersion(AppVersion()) + L", Windows " + build +
                        L"." + std::to_wstring(revision);
    for (Pane* pane : g.panes) {
        ComPtr<IShellView> view;
        HWND window = nullptr;
        bool ready = false;
        if (SUCCEEDED(pane->browser->GetCurrentView(
                IID_PPV_ARGS(view.Put()))) &&
            SUCCEEDED(view->GetWindow(&window))) {
            EnumChildWindows(
                window,
                [](HWND child, LPARAM found) -> BOOL {
                    if (GetPropW(child, kOurDropTarget)) {
                        *reinterpret_cast<bool*>(found) = true;
                    }
                    return TRUE;
                },
                reinterpret_cast<LPARAM>(&ready));
            ready = ready || GetPropW(window, kOurDropTarget);
        }
        text += pane->index == 0 ? L"\nLeft pane: " : L"\nRight pane: ";
        text += ready ? L"ready" : L"not ready";
    }
    text += L"\nLast drop: " +
            (g_dropReport.empty() ? L"none seen yet" : g_dropReport);
    if (ShowMessage(L"Drag and drop report", text,
                    {{kGlyphCopy, L"Copy"}, {kGlyphClose, L"Close"}}, 1) == 0) {
        SetClipboardText(text);
    }
}

////////////////////////////////////////////////////////////////////////////////
// Text boxes in DualPane's own windows: a borderless edit control inside a
// rounded box that the window paints.

void PaintTextBox(HDC dc, RECT box) {
    FillRoundRect(dc, box, g.colors.border);
    InflateRect(&box, -std::max(1, S(1)), -std::max(1, S(1)));
    FillRoundRect(dc, box, g.colors.editBackground);
}

HWND CreateTextBox(HWND parent, int id, PCWSTR cue, DWORD extraStyle = 0) {
    HWND edit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extraStyle, 0, 0,
        0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        g.instance, nullptr);
    SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(g.textFont), FALSE);
    if (cue) {
        SendMessageW(edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue));
    }
    return edit;
}

void PlaceTextBox(HWND edit, RECT box) {
    int height = g.textHeight + S(2);
    SetWindowPos(edit, nullptr, box.left + S(10),
                 box.top + (box.bottom - box.top - height) / 2,
                 std::max(0, static_cast<int>(box.right - box.left) - S(20)),
                 height, SWP_NOZORDER | SWP_NOACTIVATE);
}

bool IsWindows11OrLater() {
    static int result = -1;
    if (result < 0) {
        using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
        auto rtlGetVersion = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(
            GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
        OSVERSIONINFOW version = {sizeof(version)};
        result = rtlGetVersion && rtlGetVersion(&version) == 0 &&
                         version.dwBuildNumber >= 22000
                     ? 1
                     : 0;
    }
    return result == 1;
}

constexpr int kDwmBorderColor = 34;       // DWMWA_BORDER_COLOR
constexpr int kDwmCornerPreference = 33;  // DWMWA_WINDOW_CORNER_PREFERENCE

void StyleDialogWindow(HWND window, bool rounded) {
    BOOL dark = g.dark;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                          sizeof(dark));
    if (rounded) {
        int round = 2;  // DWMWCP_ROUND
        DwmSetWindowAttribute(window, kDwmCornerPreference, &round,
                              sizeof(round));
        COLORREF border = g.colors.border;
        DwmSetWindowAttribute(window, kDwmBorderColor, &border, sizeof(border));
    }
}

////////////////////////////////////////////////////////////////////////////////
// Recent folders
//
// DualPane remembers the folders the panes have shown, and suggests them
// under the search box (see "Search box suggestions").

std::vector<std::wstring> g_recentFolders;  // Most recent first
constexpr size_t kMaxRecentFolders = 200;

void LoadRecentFolders() {
    if (g.iniPath.empty()) {
        return;
    }
    std::vector<WCHAR> buffer(32768);
    DWORD length = GetPrivateProfileSectionW(
        L"RecentFolders", buffer.data(), static_cast<DWORD>(buffer.size()),
        g.iniPath.c_str());
    const WCHAR* end = buffer.data() + length;
    for (const WCHAR* line = buffer.data(); line < end && *line;
         line += wcslen(line) + 1) {
        const WCHAR* equals = wcschr(line, L'=');
        if (equals && equals[1] && g_recentFolders.size() < kMaxRecentFolders) {
            g_recentFolders.push_back(equals + 1);
        }
    }
}

void SaveRecentFolders() {
    if (g.iniPath.empty()) {
        return;
    }
    std::wstring section;
    for (size_t i = 0; i < g_recentFolders.size(); i++) {
        section += std::to_wstring(i + 1) + L"=" + g_recentFolders[i];
        section += L'\0';
    }
    section += L'\0';
    WritePrivateProfileSectionW(L"RecentFolders", section.c_str(),
                                g.iniPath.c_str());
}

void ForgetFolder(const std::wstring& path) {
    g_recentFolders.erase(
        std::remove_if(g_recentFolders.begin(), g_recentFolders.end(),
                       [&](const std::wstring& entry) {
                           return _wcsicmp(entry.c_str(), path.c_str()) == 0;
                       }),
        g_recentFolders.end());
}

void RememberFolder(PCIDLIST_ABSOLUTE pidl) {
    std::wstring path = PidlName(pidl, SIGDN_FILESYSPATH);
    if (path.empty()) {
        return;  // Search results, This PC, ...
    }
    ForgetFolder(path);
    g_recentFolders.insert(g_recentFolders.begin(), path);
    if (g_recentFolders.size() > kMaxRecentFolders) {
        g_recentFolders.resize(kMaxRecentFolders);
    }
}

////////////////////////////////////////////////////////////////////////////////
// Quick Share button
//
// Files sent from a phone with Quick Share land in a folder on the PC
// (Downloads, unless that was changed in Quick Share's settings). The button
// shows how many new files have arrived, and opens the folder with them
// selected. Right-click it to move them straight to the other pane.

constexpr WCHAR kGlyphInbox = 0xE8B5;  // Download-to-tray picture

struct InboxFile {
    std::wstring name;
    ULONGLONG created = 0;
};

ULONGLONG NowFileTime() {
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    return FileTimeValue(now);
}

std::wstring KnownFolderPath(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path))) {
        result = path;
    }
    CoTaskMemFree(path);
    return result;
}

std::wstring InboxFolder() {
    if (!g.inboxFolder.empty()) {
        return g.inboxFolder;
    }
    std::wstring downloads = KnownFolderPath(FOLDERID_Downloads);
    std::wstring quickShare = downloads + L"\\Quick Share";
    DWORD attributes = GetFileAttributesW(quickShare.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        return quickShare;
    }
    return downloads;
}

// Files that arrived after `since`, oldest first.
std::vector<InboxFile> NewInboxFiles(const std::wstring& folder,
                                     ULONGLONG since,
                                     ULONGLONG* newest = nullptr) {
    std::vector<InboxFile> files;
    if (folder.empty()) {
        return files;
    }
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic,
                                   &data, FindExSearchNameMatch, nullptr,
                                   FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) {
        return files;
    }
    static const PCWSTR partial[] = {L".crdownload", L".part", L".partial",
                                     L".download", L".tmp"};
    do {
        if (wcscmp(data.cFileName, L".") == 0 ||
            wcscmp(data.cFileName, L"..") == 0 ||
            (data.dwFileAttributes &
             (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) {
            continue;
        }
        PCWSTR extension = PathFindExtensionW(data.cFileName);
        bool unfinished = false;
        for (PCWSTR ending : partial) {
            unfinished = unfinished || _wcsicmp(extension, ending) == 0;
        }
        if (unfinished) {
            continue;  // Still arriving
        }
        ULONGLONG created = FileTimeValue(data.ftCreationTime);
        if (created > since) {
            files.push_back({data.cFileName, created});
            if (newest && created > *newest) {
                *newest = created;
            }
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    std::sort(files.begin(), files.end(),
              [](const InboxFile& a, const InboxFile& b) {
                  return a.created < b.created;
              });
    return files;
}

void UpdateInboxButton() {
    if (!g.inboxButton) {
        return;
    }
    std::wstring label = L"Quick Share";
    if (g.inboxNew > 0) {
        label += L" (" + std::to_wstring(g.inboxNew) + L")";
        SetPropW(g.inboxButton, L"accent", reinterpret_cast<HANDLE>(1));
    } else {
        RemovePropW(g.inboxButton, L"accent");
    }
    std::wstring current = GetWindowString(g.inboxButton);
    if (current != label) {
        SetWindowTextW(g.inboxButton, label.c_str());
        LayoutMain();
    }
    InvalidateRect(g.inboxButton, nullptr, FALSE);
}

// Runs with the status timer; looks at the folder every few seconds.
void CheckInbox(bool now = false) {
    if (!g.showInbox || !g.inboxButton) {
        return;
    }
    ULONGLONG tick = GetTickCount64();
    if (!now && tick - g.inboxCheckedAt < 3000) {
        return;
    }
    g.inboxCheckedAt = tick;
    int count = static_cast<int>(NewInboxFiles(InboxFolder(), g.inboxSeen).size());
    if (count != g.inboxNew) {
        g.inboxNew = count;
        UpdateInboxButton();
    }
}

void SaveInboxSettings() {
    if (g.iniPath.empty()) {
        return;
    }
    WriteIniString(L"QuickShareFolder", g.inboxFolder);
    WriteIniString(L"QuickShareSeen", std::to_wstring(g.inboxSeen));
    WriteIniInt(L"ShowQuickShareButton", g.showInbox ? 1 : 0);
}

// Opens the Quick Share folder in the active pane and selects the new files;
// with `move`, then moves them to the other pane.
void OpenInbox(bool move) {
    std::wstring folder = InboxFolder();
    Pidl pidl;
    if (folder.empty() ||
        FAILED(SHParseDisplayName(folder.c_str(), nullptr, pidl.Put(), 0,
                                  nullptr))) {
        ShowMessage(L"Couldn't find the Quick Share folder",
                    L"\"" + folder +
                        L"\" can't be found. Right-click the Quick Share "
                        L"button and choose \"Change folder\" to pick the "
                        L"folder Quick Share saves to.",
                    {{kGlyphClose, L"Close"}});
        return;
    }
    ULONGLONG newest = g.inboxSeen;
    std::vector<InboxFile> files = NewInboxFiles(folder, g.inboxSeen, &newest);

    Pane* pane = ActivePane();
    pane->pendingSelect.clear();
    for (const InboxFile& file : files) {
        pane->pendingSelect.push_back(file.name);
    }
    pane->pendingSelectFolder = folder;
    pane->pendingSelectUntil = GetTickCount64() + 10000;
    pane->pendingMove = move && !files.empty();
    if (move && files.empty()) {
        MessageBeep(MB_ICONINFORMATION);
    }

    Pidl current = GetPaneFolder(pane);
    if (!current || !ILIsEqual(current.Get(), pidl.Get())) {
        Navigate(pane, pidl.Get());
    }
    g.inboxSeen = std::max(newest, g.inboxSeen);
    g.inboxNew = 0;
    SaveInboxSettings();
    UpdateInboxButton();
    FocusView(pane);
}

// Selects the files OpenInbox asked for, once the folder has listed them.
// Runs with the status timer.
void ApplyPendingSelection(Pane* pane) {
    if (pane->pendingSelect.empty()) {
        return;
    }
    auto clear = [pane]() {
        pane->pendingSelect.clear();
        pane->pendingMove = false;
    };
    if (GetTickCount64() > pane->pendingSelectUntil) {
        clear();
        return;
    }
    Pidl folder = GetPaneFolder(pane);
    if (_wcsicmp(PidlName(folder.Get(), SIGDN_FILESYSPATH).c_str(),
                 pane->pendingSelectFolder.c_str()) != 0) {
        return;  // Still going there
    }
    ComPtr<IShellView> view;
    ComPtr<IFolderView2> folderView;
    if (FAILED(pane->browser->GetCurrentView(IID_PPV_ARGS(view.Put()))) ||
        FAILED(view->QueryInterface(IID_PPV_ARGS(folderView.Put())))) {
        return;
    }
    int wanted = 0;
    bool first = true;
    for (const std::wstring& name : pane->pendingSelect) {
        std::wstring path = pane->pendingSelectFolder;
        if (path.empty() || path.back() != L'\\') {
            path += L'\\';
        }
        path += name;
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
            continue;  // Moved or deleted since
        }
        wanted++;
        Pidl item;
        if (FAILED(SHParseDisplayName(path.c_str(), nullptr, item.Put(), 0,
                                      nullptr))) {
            continue;
        }
        UINT flags = SVSI_SELECT;
        if (first) {
            flags |= SVSI_DESELECTOTHERS | SVSI_ENSUREVISIBLE | SVSI_FOCUSED;
            first = false;
        }
        view->SelectItem(ILFindLastID(item.Get()), flags);
    }
    if (wanted == 0) {
        clear();
        return;
    }
    // The folder may not have listed new files yet; try again next time.
    ComPtr<IShellItemArray> selection;
    DWORD selected = 0;
    if (FAILED(folderView->GetSelection(FALSE, selection.Put())) ||
        !selection || FAILED(selection->GetCount(&selected)) ||
        static_cast<int>(selected) < wanted) {
        return;
    }
    bool move = pane->pendingMove;
    clear();
    if (move) {
        SetActivePane(pane->index);
        TransferSelection(true);
    }
}

void ChooseInboxFolder() {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr,
                                CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(dialog.Put())))) {
        return;
    }
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dialog->SetTitle(L"Choose the folder Quick Share saves to");
    ComPtr<IShellItem> start;
    if (SUCCEEDED(SHCreateItemFromParsingName(InboxFolder().c_str(), nullptr,
                                              IID_PPV_ARGS(start.Put())))) {
        dialog->SetFolder(start.Get());
    }
    ComPtr<IShellItem> result;
    PWSTR path = nullptr;
    if (SUCCEEDED(dialog->Show(g.main)) &&
        SUCCEEDED(dialog->GetResult(result.Put())) &&
        SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        g.inboxFolder = path;
        CoTaskMemFree(path);
        SaveInboxSettings();
        CheckInbox(true);
    }
}

void SetInboxButtonShown(bool show) {
    g.showInbox = show;
    ShowWindow(g.inboxButton, show ? SW_SHOW : SW_HIDE);
    SaveInboxSettings();
    LayoutMain();
    if (show) {
        CheckInbox(true);
    }
}

enum : UINT {
    IDM_INBOX_OPEN = 3600,
    IDM_INBOX_MOVE,
    IDM_INBOX_CHANGE,
    IDM_INBOX_DOWNLOADS,
    IDM_INBOX_MARK_SEEN,
    IDM_INBOX_HIDE,
};

void ShowInboxMenu() {
    std::wstring folder = InboxFolder();
    HMENU menu = CreatePopupMenu();
    std::wstring openText = g.inboxNew > 0
                                ? L"Open and select the new files"
                                : L"Open the Quick Share folder";
    AppendMenuW(menu, MF_STRING, IDM_INBOX_OPEN, openText.c_str());
    AppendMenuW(menu, MF_STRING | (g.inboxNew > 0 ? 0 : MF_GRAYED),
                IDM_INBOX_MOVE, L"Move the new files to the other pane");
    AppendMenuW(menu, MF_STRING | (g.inboxNew > 0 ? 0 : MF_GRAYED),
                IDM_INBOX_MARK_SEEN, L"Mark as seen");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    std::wstring where = L"Folder: " + folder;
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, where.c_str());
    AppendMenuW(menu, MF_STRING, IDM_INBOX_CHANGE, L"Change folder...");
    if (!g.inboxFolder.empty()) {
        AppendMenuW(menu, MF_STRING, IDM_INBOX_DOWNLOADS,
                    L"Use the Downloads folder");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_INBOX_HIDE, L"Hide this button");

    RECT rc;
    GetWindowRect(g.inboxButton, &rc);
    TPMPARAMS params = {sizeof(params), rc};
    UINT command = TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_RIGHTALIGN | TPM_TOPALIGN |
                  TPM_VERTICAL,
        rc.right, rc.bottom, g.main, &params);
    DestroyMenu(menu);
    switch (command) {
        case IDM_INBOX_OPEN:
            OpenInbox(false);
            break;
        case IDM_INBOX_MOVE:
            OpenInbox(true);
            break;
        case IDM_INBOX_MARK_SEEN:
            g.inboxSeen = NowFileTime();
            g.inboxNew = 0;
            SaveInboxSettings();
            UpdateInboxButton();
            break;
        case IDM_INBOX_CHANGE:
            ChooseInboxFolder();
            break;
        case IDM_INBOX_DOWNLOADS:
            g.inboxFolder.clear();
            SaveInboxSettings();
            CheckInbox(true);
            break;
        case IDM_INBOX_HIDE:
            SetInboxButtonShown(false);
            ShowMessage(L"Quick Share button hidden",
                        L"To show it again, click the ... button at the top "
                        L"right and choose \"Show the Quick Share button\".",
                        {{kGlyphClose, L"Close"}});
            break;
    }
}

// A folder the search box can suggest.
struct FolderEntry {
    std::wstring path;
    std::wstring name;
    std::wstring parent;
    bool favorite = false;
};

FolderEntry MakeFolderEntry(const std::wstring& path, bool favorite) {
    FolderEntry entry;
    entry.path = path;
    entry.favorite = favorite;
    std::wstring trimmed = path;
    while (trimmed.size() > 3 && trimmed.back() == L'\\') {
        trimmed.pop_back();
    }
    entry.name = PathFindFileNameW(trimmed.c_str());
    if (entry.name.empty() || entry.name == trimmed ||
        PathIsRootW(trimmed.c_str())) {
        entry.name = trimmed;
    } else {
        entry.parent = trimmed.substr(0, trimmed.size() - entry.name.size());
        if (entry.parent.size() > 3 && entry.parent.back() == L'\\') {
            entry.parent.pop_back();
        }
    }
    return entry;
}

bool IsSubsequence(const std::wstring& needle, const std::wstring& text) {
    size_t at = 0;
    for (WCHAR c : needle) {
        at = text.find(c, at);
        if (at == std::wstring::npos) {
            return false;
        }
        at++;
    }
    return true;
}

// How well a folder matches the typed words, or -1 if it doesn't.
int FolderMatchScore(const FolderEntry& entry,
                     const std::vector<std::wstring>& words) {
    std::wstring name = LowerText(entry.name);
    std::wstring path = LowerText(entry.path);
    int score = entry.favorite ? 1 : 0;
    for (const std::wstring& word : words) {
        size_t at = name.find(word);
        if (at == 0) {
            score += 40;
        } else if (at != std::wstring::npos) {
            score += 25;
        } else if (path.find(word) != std::wstring::npos) {
            score += 8;
        } else if (word.size() >= 3 && IsSubsequence(word, name)) {
            score += 3;
        } else {
            return -1;
        }
    }
    return score;
}

////////////////////////////////////////////////////////////////////////////////
// The basket: files and folders picked in any folder, to copy or move
// together later. It only remembers where they are. Saved in the [Basket]
// section of DualPane.ini.

constexpr WCHAR kBasketPanelClass[] = L"DualPaneBasket";
constexpr WCHAR kBasketListClass[] = L"DualPaneBasketList";
// lParam: BasketMeasure*
constexpr UINT kBasketMeasured = WM_APP + 60;
constexpr size_t kMaxBasket = 500;

struct BasketItem {
    std::wstring path;
    bool isFolder = false;
    int icon = -1;
    // Looked up in the background while the panel is shown
    bool measured = false;
    bool found = true;
    ULONGLONG size = 0;
};

struct BasketMeasure {
    std::wstring path;
    bool found = false;
    ULONGLONG size = 0;
};

struct BasketRow {
    int item = -1;  // -1: the name of a folder, above what's from there
    std::wstring text;
    int top = 0;
    int height = 0;
};

struct Basket {
    std::vector<BasketItem> items;
    HWND panel = nullptr;
    HWND list = nullptr;
    HWND empty = nullptr;
    HWND copy = nullptr;
    HWND move = nullptr;
    std::vector<BasketRow> rows;
    int rowsHeight = 0;
    int folders = 0;
    int scroll = 0;
    int hot = -1;         // Row under the mouse
    bool hotCross = false;
    int selected = -1;    // Row picked with the arrow keys
    std::wstring destination;  // Name of the active pane's folder
    RECT titleRect = {};
    RECT destinationRect = {};
    int lineY[2] = {};
    std::shared_ptr<std::atomic<bool>> cancel;  // Of the measuring
    // When clicking the button closed the panel; that click mustn't open it
    ULONGLONG closedByButton = 0;
} g_basket;

enum : int { ID_BASKET_LIST = 1, ID_BASKET_EMPTY, ID_BASKET_COPY, ID_BASKET_MOVE };

int FindInBasket(const std::wstring& path) {
    for (size_t i = 0; i < g_basket.items.size(); i++) {
        if (_wcsicmp(g_basket.items[i].path.c_str(), path.c_str()) == 0) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool AllInBasket(const std::vector<std::wstring>& paths) {
    return !paths.empty() &&
           std::all_of(paths.begin(), paths.end(),
                       [](const std::wstring& path) {
                           return FindInBasket(path) >= 0;
                       });
}

void LoadBasket() {
    int count =
        GetPrivateProfileIntW(L"Basket", L"Count", 0, g.iniPath.c_str());
    for (int i = 1; i <= count && g_basket.items.size() < kMaxBasket; i++) {
        std::wstring buffer(33000, 0);
        buffer.resize(GetPrivateProfileStringW(
            L"Basket", (L"Item" + std::to_wstring(i)).c_str(), L"",
            buffer.data(), static_cast<DWORD>(buffer.size()),
            g.iniPath.c_str()));
        BasketItem item;
        item.path = buffer;
        if (item.path.size() > 3 && item.path.back() == L'\\') {
            item.path.pop_back();  // Marks a folder
            item.isFolder = true;
        }
        if (!item.path.empty() && FindInBasket(item.path) < 0) {
            g_basket.items.push_back(std::move(item));
        }
    }
}

void SaveBasket() {
    if (g.iniPath.empty() || !EnsureUnicodeIni(g.iniPath)) {
        return;
    }
    // Written in one go, as every write goes through the whole file. Windows
    // takes up to 32,767 characters that way; the rest goes one by one.
    std::wstring section =
        L"Count=" + std::to_wstring(g_basket.items.size()) + L'\0';
    size_t i = 0;
    auto value = [](const BasketItem& item) {
        return item.path + (item.isFolder ? L"\\" : L"");
    };
    for (; i < g_basket.items.size(); i++) {
        std::wstring line = L"Item" + std::to_wstring(i + 1) + L"=" +
                            value(g_basket.items[i]) + L'\0';
        if (section.size() + line.size() > 30000) {
            break;
        }
        section += line;
    }
    section += L'\0';
    WritePrivateProfileSectionW(L"Basket", section.c_str(), g.iniPath.c_str());
    for (; i < g_basket.items.size(); i++) {
        WritePrivateProfileStringW(
            L"Basket", (L"Item" + std::to_wstring(i + 1)).c_str(),
            value(g_basket.items[i]).c_str(), g.iniPath.c_str());
    }
}

void UpdateBasketButton() {
    if (!g.basketButton) {
        return;
    }
    std::wstring label = L"Basket";
    if (g_basket.items.empty()) {
        RemovePropW(g.basketButton, L"accent");
    } else {
        label += L" (" + std::to_wstring(g_basket.items.size()) + L")";
        SetPropW(g.basketButton, L"accent", reinterpret_cast<HANDLE>(1));
    }
    if (GetWindowString(g.basketButton) != label) {
        SetWindowTextW(g.basketButton, label.c_str());
        if (g.panes[0] && g.panes[1]) {
            LayoutMain();
        }
    }
    InvalidateRect(g.basketButton, nullptr, FALSE);
}

void OnBasketChanged() {
    SaveBasket();
    UpdateBasketButton();
}

// Adds what isn't in the basket yet. Drives can't be added.
void AddToBasket(const std::vector<std::wstring>& paths) {
    bool added = false;
    bool full = false;
    for (const std::wstring& path : paths) {
        DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || ParentPath(path).empty() ||
            FindInBasket(path) >= 0) {
            continue;
        }
        if (g_basket.items.size() >= kMaxBasket) {
            full = true;
            break;
        }
        BasketItem item;
        item.path = path;
        item.isFolder = attributes & FILE_ATTRIBUTE_DIRECTORY;
        g_basket.items.push_back(std::move(item));
        added = true;
    }
    if (added) {
        OnBasketChanged();
    }
    if (full) {
        ShowMessage(L"The basket is full",
                    L"It can hold " + std::to_wstring(kMaxBasket) +
                        L" files and folders. Some of these weren't added.",
                    {{kGlyphClose, L"Close"}});
    } else if (!added) {
        MessageBeep(MB_ICONINFORMATION);
    }
}

// Takes them out of the basket if they're all in it; otherwise adds them.
void ToggleInBasket(const std::vector<std::wstring>& paths) {
    if (!AllInBasket(paths)) {
        AddToBasket(paths);
        return;
    }
    for (const std::wstring& path : paths) {
        int index = FindInBasket(path);
        if (index >= 0) {
            g_basket.items.erase(g_basket.items.begin() + index);
        }
    }
    OnBasketChanged();
}

std::vector<std::wstring> PathsOfItems(IShellItemArray* items) {
    std::vector<std::wstring> paths;
    DWORD count = 0;
    if (!items || FAILED(items->GetCount(&count))) {
        return paths;
    }
    for (DWORD i = 0; i < count; i++) {
        ComPtr<IShellItem> item;
        if (SUCCEEDED(items->GetItemAt(i, item.Put()))) {
            std::wstring path = FileSystemPath(item.Get());
            if (!path.empty()) {
                paths.push_back(std::move(path));
            }
        }
    }
    return paths;
}

std::vector<std::wstring> SelectedPaths(Pane* pane) {
    ComPtr<IFolderView2> folderView;
    ComPtr<IShellItemArray> items;
    if (pane->browser &&
        SUCCEEDED(pane->browser->GetCurrentView(
            IID_PPV_ARGS(folderView.Put()))) &&
        SUCCEEDED(folderView->GetSelection(FALSE, items.Put()))) {
        return PathsOfItems(items.Get());
    }
    return {};
}

// Copies or moves everything to the active pane's folder. What was moved
// leaves the basket; what was skipped or couldn't be moved stays.
void TransferBasket(bool move) {
    HideBasketPanel();
    Pane* pane = ActivePane();
    Pidl folder = GetPaneFolder(pane);
    std::wstring folderPath = SaveFolderPath(folder.Get());
    auto isThere = [&](const std::wstring& path) {
        return _wcsicmp(ParentPath(path).c_str(), folderPath.c_str()) == 0;
    };
    std::vector<std::wstring> paths;
    for (const BasketItem& item : g_basket.items) {
        if (GetFileAttributesW(item.path.c_str()) != INVALID_FILE_ATTRIBUTES) {
            paths.push_back(item.path);
        }
    }
    if (paths.empty()) {
        ShowMessage(L"Nothing to " + std::wstring(move ? L"move" : L"copy"),
                    L"What's in the basket can't be found right now. It may "
                    L"have been moved, renamed or deleted, or its drive isn't "
                    L"connected.",
                    {{kGlyphClose, L"Close"}});
        FocusView(pane);
        return;
    }
    if (move && std::all_of(paths.begin(), paths.end(), isThere)) {
        ShowMessage(L"Already in this folder",
                    L"Everything in the basket is already in \"" +
                        PidlName(folder.Get(), SIGDN_NORMALDISPLAY) + L"\".",
                    {{kGlyphClose, L"Close"}});
        FocusView(pane);
        return;
    }
    if (move) {
        // Something from inside a folder that's in the basket too goes first.
        std::stable_sort(paths.begin(), paths.end(),
                         [](const std::wstring& a, const std::wstring& b) {
                             return a.size() > b.size();
                         });
    }
    TransferItems(ItemsFromPaths(paths).Get(), folder.Get(), L"the basket",
                  move);
    if (move) {
        std::set<std::wstring> gone;
        for (const std::wstring& path : paths) {
            if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
                gone.insert(path);
            }
        }
        if (!gone.empty()) {
            std::erase_if(g_basket.items, [&](const BasketItem& item) {
                return gone.count(item.path) || isThere(item.path);
            });
            OnBasketChanged();
        }
    }
    FocusView(pane);
}

bool BasketPanelShown() {
    return g_basket.panel && IsWindowVisible(g_basket.panel);
}

void HideBasketPanel(bool activateMain) {
    if (g_basket.cancel) {
        *g_basket.cancel = true;
        g_basket.cancel.reset();
    }
    if (!BasketPanelShown()) {
        return;
    }
    bool active = activateMain && GetActiveWindow() == g_basket.panel;
    ShowWindow(g_basket.panel, SW_HIDE);
    RemovePropW(g.basketButton, L"checked");
    InvalidateRect(g.basketButton, nullptr, FALSE);
    if (active) {
        SetActiveWindow(g.main);
    }
}

// Looks up sizes, and what's still there, without holding up the window: a
// folder can be big, and a drive can be slow.
void MeasureBasket() {
    if (g_basket.cancel) {
        *g_basket.cancel = true;
    }
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    g_basket.cancel = cancel;
    std::vector<std::wstring> paths;
    for (BasketItem& item : g_basket.items) {
        item.measured = false;
        paths.push_back(item.path);
    }
    std::thread([paths, cancel, window = g.main] {
        for (const std::wstring& path : paths) {
            auto result = std::make_unique<BasketMeasure>();
            result->path = path;
            WIN32_FILE_ATTRIBUTE_DATA data = {};
            if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard,
                                     &data)) {
                result->found = true;
                if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    foldersizes::Tree tree = foldersizes::Measure(
                        {path}, {}, *cancel, [](uint64_t) {});
                    result->size = tree.empty() ? 0 : tree[0].size;
                } else {
                    result->size =
                        (static_cast<ULONGLONG>(data.nFileSizeHigh) << 32) |
                        data.nFileSizeLow;
                }
            }
            if (*cancel) {
                return;
            }
            if (PostMessageW(window, kBasketMeasured, 0,
                             reinterpret_cast<LPARAM>(result.get()))) {
                result.release();
            }
        }
    }).detach();
}

void OnBasketMeasured(WPARAM, LPARAM lParam) {
    std::unique_ptr<BasketMeasure> result(
        reinterpret_cast<BasketMeasure*>(lParam));
    int index = FindInBasket(result->path);
    if (index < 0) {
        return;
    }
    BasketItem& item = g_basket.items[index];
    item.measured = true;
    item.found = result->found;
    item.size = result->size;
    if (BasketPanelShown()) {
        InvalidateRect(g_basket.list, nullptr, FALSE);
        InvalidateRect(g_basket.panel, &g_basket.titleRect, FALSE);
    }
}

// The rows of the list: what's from the same folder is kept together.
void BuildBasketRows() {
    g_basket.rows.clear();
    std::vector<std::wstring> folders;
    for (const BasketItem& item : g_basket.items) {
        std::wstring parent = ParentPath(item.path);
        if (std::none_of(folders.begin(), folders.end(),
                         [&](const std::wstring& folder) {
                             return _wcsicmp(folder.c_str(), parent.c_str()) ==
                                    0;
                         })) {
            folders.push_back(parent);
        }
    }
    int y = 0;
    for (const std::wstring& folder : folders) {
        std::wstring name = PathFindFileNameW(folder.c_str());
        for (const std::wstring& other : folders) {
            // Two folders with the same name: show where they are.
            if (&other != &folder &&
                _wcsicmp(PathFindFileNameW(other.c_str()), name.c_str()) == 0) {
                name = folder;
                break;
            }
        }
        BasketRow header;
        header.text = name;
        header.top = y;
        header.height = S(26);
        y += header.height;
        g_basket.rows.push_back(std::move(header));
        for (size_t i = 0; i < g_basket.items.size(); i++) {
            BasketItem& item = g_basket.items[i];
            if (_wcsicmp(ParentPath(item.path).c_str(), folder.c_str()) != 0) {
                continue;
            }
            if (item.icon < 0) {
                // By the kind of file, so a drive that's gone doesn't matter
                SHFILEINFOW info = {};
                SHGetFileInfoW(item.path.c_str(),
                               item.isFolder ? FILE_ATTRIBUTE_DIRECTORY
                                             : FILE_ATTRIBUTE_NORMAL,
                               &info, sizeof(info),
                               SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX |
                                   SHGFI_SMALLICON);
                item.icon = info.iIcon;
            }
            BasketRow row;
            row.item = static_cast<int>(i);
            row.text = PathFindFileNameW(item.path.c_str());
            row.top = y;
            row.height = S(32);
            y += row.height;
            g_basket.rows.push_back(std::move(row));
        }
    }
    g_basket.rowsHeight = y;
    g_basket.folders = static_cast<int>(folders.size());
}

void ScrollBasket(int position) {
    RECT rc;
    GetClientRect(g_basket.list, &rc);
    position = std::clamp(position, 0,
                          std::max(0, g_basket.rowsHeight -
                                          static_cast<int>(rc.bottom)));
    g_basket.scroll = position;
    SCROLLINFO info = {sizeof(info)};
    info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    info.nMax = std::max(0, g_basket.rowsHeight - 1);
    info.nPage = rc.bottom;
    info.nPos = position;
    SetScrollInfo(g_basket.list, SB_VERT, &info, TRUE);
    InvalidateRect(g_basket.list, nullptr, FALSE);
}

// Sizes the panel to what's in it, under the button.
void LayoutBasketPanel() {
    BuildBasketRows();
    bool any = !g_basket.items.empty();
    int width = S(420);
    int margin = S(12);

    RECT button;
    GetWindowRect(g.basketButton, &button);
    MONITORINFO monitor = {sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(g.main, MONITOR_DEFAULTTONEAREST),
                    &monitor);
    const RECT& work = monitor.rcWork;
    int top = button.bottom + S(4);

    int y = S(10);
    int emptyWidth = LabelButtonWidth(g_basket.empty);
    SetWindowPos(g_basket.empty, nullptr, width - S(8) - emptyWidth, y,
                 emptyWidth, S(30),
                 SWP_NOZORDER | SWP_NOACTIVATE |
                     (any ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    g_basket.titleRect = {margin + S(4), y, width - S(12) - emptyWidth,
                          y + S(30)};
    y += S(30) + S(8);
    g_basket.lineY[0] = y;
    y += S(4);
    int footer = S(4) + S(8) + S(24) + S(4) + S(34) + S(12);
    int listHeight =
        any ? std::min({g_basket.rowsHeight, S(420),
                        std::max(S(90), static_cast<int>(work.bottom) - top -
                                            y - footer - S(8))})
            : S(60);
    SetWindowPos(g_basket.list, nullptr, S(6), y, width - S(12), listHeight,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    y += listHeight + S(4);
    g_basket.lineY[1] = y;
    if (any) {
        y += S(8);
        g_basket.destinationRect = {margin + S(4), y, width - margin,
                                    y + S(24)};
        y += S(24) + S(4);
        int half = (width - 2 * margin - S(8)) / 2;
        SetWindowPos(g_basket.copy, nullptr, margin, y, half, S(34),
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SetWindowPos(g_basket.move, nullptr, width - margin - half, y, half,
                     S(34), SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        y += S(34) + S(12);
    } else {
        ShowWindow(g_basket.copy, SW_HIDE);
        ShowWindow(g_basket.move, SW_HIDE);
        y += S(8);
    }
    int left = std::clamp<int>(
        button.right - width + S(60), work.left,
        std::max<int>(work.left, work.right - width - S(8)));
    SetWindowPos(g_basket.panel, nullptr, left, top, width, y,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    g_basket.selected =
        std::min(g_basket.selected, static_cast<int>(g_basket.rows.size()) - 1);
    ScrollBasket(g_basket.scroll);
    InvalidateRect(g_basket.panel, nullptr, FALSE);
}

void RemoveBasketRow(int row) {
    if (row < 0 || row >= static_cast<int>(g_basket.rows.size()) ||
        g_basket.rows[row].item < 0) {
        return;
    }
    g_basket.items.erase(g_basket.items.begin() + g_basket.rows[row].item);
    OnBasketChanged();
    g_basket.hot = -1;
    LayoutBasketPanel();
    // Stay near it, for the next Delete.
    if (g_basket.selected >= 0 &&
        g_basket.rows[g_basket.selected].item < 0) {
        g_basket.selected--;
    }
    if (g_basket.items.empty()) {
        g_basket.selected = -1;
        SetFocus(g_basket.list);
    }
}

void ShowBasketPanel() {
    HideSuggestions();
    if (!g_basket.panel) {
        g_basket.panel = CreateWindowExW(
            WS_EX_TOOLWINDOW, kBasketPanelClass, L"Basket",
            WS_POPUP | WS_CLIPCHILDREN, 0, 0, 0, 0, g.main, nullptr,
            g.instance, nullptr);
        if (!g_basket.panel) {
            return;
        }
        g_basket.list = CreateWindowExW(
            0, kBasketListClass, L"Files in the basket",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL, 0, 0, 0, 0,
            g_basket.panel,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_BASKET_LIST)),
            g.instance, nullptr);
        g_basket.copy = CreateButton(g_basket.panel, ID_BASKET_COPY,
                                     kGlyphCopy, L"Copy here",
                                     L"Everything stays in the basket, to copy "
                                     L"it somewhere else too");
        g_basket.move = CreateButton(g_basket.panel, ID_BASKET_MOVE,
                                     kGlyphMove, L"Move here",
                                     L"What's moved leaves the basket");
        g_basket.empty = CreateButton(g_basket.panel, ID_BASKET_EMPTY,
                                      kGlyphDelete, L"Empty",
                                      L"Takes everything out of the basket. No "
                                      L"files are deleted");
        SetPropW(g_basket.copy, L"primary", reinterpret_cast<HANDLE>(1));
        for (HWND button : {g_basket.copy, g_basket.move}) {
            SetPropW(button, L"filled", reinterpret_cast<HANDLE>(1));
        }
        for (HWND button : {g_basket.copy, g_basket.move, g_basket.empty}) {
            SetWindowLongPtrW(button, GWL_STYLE,
                              GetWindowLongPtrW(button, GWL_STYLE) |
                                  WS_TABSTOP);
        }
    }
    StyleDialogWindow(g_basket.panel, true);
    SetWindowTheme(g_basket.list, g.dark ? L"DarkMode_Explorer" : L"Explorer",
                   nullptr);

    // It has to be a folder files can go to, not search results.
    Pidl folder = GetPaneFolder(ActivePane());
    ComPtr<IShellItem> item;
    SFGAOF attributes = 0;
    bool possible =
        folder && CanBeFavorite(folder.Get()) &&
        !ActivePane()->inSearchResults &&
        (!SaveFolderPath(folder.Get()).empty() ||
         (SUCCEEDED(SHCreateItemFromIDList(folder.Get(),
                                           IID_PPV_ARGS(item.Put()))) &&
          SUCCEEDED(item->GetAttributes(SFGAO_DROPTARGET, &attributes)) &&
          (attributes & SFGAO_DROPTARGET)));
    g_basket.destination =
        possible ? PidlName(folder.Get(), SIGDN_NORMALDISPLAY) : L"";
    EnableWindow(g_basket.copy, possible);
    EnableWindow(g_basket.move, possible);

    g_basket.scroll = 0;
    g_basket.hot = -1;
    g_basket.selected = -1;
    MeasureBasket();
    LayoutBasketPanel();
    SetPropW(g.basketButton, L"checked", reinterpret_cast<HANDLE>(1));
    InvalidateRect(g.basketButton, nullptr, FALSE);
    ShowWindow(g_basket.panel, SW_SHOW);
    SetFocus(g_basket.list);
}

void ToggleBasketPanel() {
    ULONGLONG closed = g_basket.closedByButton;
    g_basket.closedByButton = 0;
    if (BasketPanelShown()) {
        HideBasketPanel();
    } else if (!closed || GetTickCount64() - closed > 1000) {
        ShowBasketPanel();
    }
}

void PaintBasketPanel(HDC dc, const RECT& rc) {
    FillRect(dc, &rc, g.barBrush);
    SetBkMode(dc, TRANSPARENT);
    HBRUSH line = CreateSolidBrush(g.colors.border);
    for (int i = 0; i < (g_basket.items.empty() ? 1 : 2); i++) {
        RECT divider = {S(12), g_basket.lineY[i], rc.right - S(12),
                        g_basket.lineY[i] + std::max(1, S(1))};
        FillRect(dc, &divider, line);
    }
    DeleteObject(line);

    LOGFONTW font = {};
    GetObjectW(g.textFont, sizeof(font), &font);
    font.lfWeight = FW_SEMIBOLD;
    HFONT bold = CreateFontIndirectW(&font);
    HGDIOBJ oldFont = SelectObject(dc, bold);
    auto draw = [&](const std::wstring& text, RECT& where, COLORREF color) {
        SetTextColor(dc, color);
        DrawTextW(dc, text.c_str(), -1, &where,
                  DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
        SIZE size = {};
        GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()),
                              &size);
        where.left += size.cx;
    };

    // Windows 11 draws a border of its own.
    int corners = 2;  // DWMWCP_ROUND
    if (FAILED(DwmSetWindowAttribute(g_basket.panel, kDwmCornerPreference,
                                     &corners, sizeof(corners)))) {
        HBRUSH border = CreateSolidBrush(g.colors.border);
        FrameRect(dc, &rc, border);
        DeleteObject(border);
    }

    size_t count = g_basket.items.size();
    RECT title = g_basket.titleRect;
    draw(count == 0 ? L"The basket is empty"
                    : std::to_wstring(count) +
                          (count == 1 ? L" item" : L" items"),
         title, g.colors.text);
    if (count > 0) {
        ULONGLONG total = 0;
        bool ready = true;
        for (const BasketItem& item : g_basket.items) {
            total += item.measured ? item.size : 0;
            ready = ready && item.measured;
        }
        SelectObject(dc, g.textFont);
        title.left += S(10);
        draw((ready ? FormatBytes(total) : L"...") + L", from " +
                 std::to_wstring(g_basket.folders) +
                 (g_basket.folders == 1 ? L" folder" : L" folders"),
             title, g.colors.subtle);

        RECT where = g_basket.destinationRect;
        if (g_basket.destination.empty()) {
            draw(L"Open a folder in the active pane to copy or move them to.",
                 where, g.colors.subtle);
        } else {
            draw(L"To the active pane: ", where, g.colors.subtle);
            SelectObject(dc, bold);
            draw(g_basket.destination, where, g.colors.text);
        }
    }
    SelectObject(dc, oldFont);
    DeleteObject(bold);
}

RECT BasketCrossRect(const BasketRow& row, int right) {
    int top = row.top - g_basket.scroll;
    return {right - S(34), top + S(3), right - S(8), top + row.height - S(3)};
}

void PaintBasketList(HDC dc, const RECT& rc) {
    FillRect(dc, &rc, g.barBrush);
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(dc, g.textFont);
    if (g_basket.items.empty()) {
        RECT hint = {S(10), S(8), rc.right - S(10), rc.bottom};
        SetTextColor(dc, g.colors.subtle);
        DrawTextW(dc,
                  L"Right-click files or folders and choose \"Add to "
                  L"basket\", press Ctrl+B, or drag them onto the Basket "
                  L"button. Then copy or move them all at once.",
                  -1, &hint, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, oldFont);
        return;
    }
    auto fill = [&](const RECT& where, COLORREF color) {
        HBRUSH brush = CreateSolidBrush(color);
        HGDIOBJ oldBrush = SelectObject(dc, brush);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, where.left, where.top, where.right + 1, where.bottom + 1,
                  S(8), S(8));
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(brush);
    };
    for (size_t i = 0; i < g_basket.rows.size(); i++) {
        const BasketRow& row = g_basket.rows[i];
        RECT line = {S(4), row.top - g_basket.scroll, rc.right - S(4),
                     row.top - g_basket.scroll + row.height};
        if (line.bottom <= 0 || line.top >= rc.bottom) {
            continue;
        }
        if (row.item < 0) {
            RECT text = {line.left + S(6), line.top + S(4), line.right - S(6),
                         line.bottom};
            SetTextColor(dc, g.colors.subtle);
            DrawTextW(dc, row.text.c_str(), -1, &text,
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_PATH_ELLIPSIS |
                          DT_NOPREFIX);
            continue;
        }
        const BasketItem& item = g_basket.items[row.item];
        bool hot = static_cast<int>(i) == g_basket.hot;
        if (hot || static_cast<int>(i) == g_basket.selected) {
            fill(line, g.colors.hover);
        }
        bool missing = item.measured && !item.found;
        if (g.smallImages && item.icon >= 0) {
            // Faded into the background if it's missing
            ImageList_DrawEx(g.smallImages, item.icon, dc, line.left + S(8),
                             line.top + (row.height - g.iconSize) / 2, 0, 0,
                             CLR_NONE, g.colors.bar,
                             missing ? ILD_TRANSPARENT | ILD_BLEND50
                                     : ILD_TRANSPARENT);
        }
        RECT cross = BasketCrossRect(row, rc.right);
        if (hot && g_basket.hotCross) {
            fill(cross, g.colors.pressed);
        }
        DrawGlyph(dc, kGlyphClose, g.smallIconFont, cross,
                  hot && g_basket.hotCross ? g.colors.text : g.colors.subtle);

        std::wstring size = !item.measured ? L"..."
                            : missing      ? L"Not found"
                                           : FormatBytes(item.size);
        SIZE extent = {};
        GetTextExtentPoint32W(dc, size.c_str(), static_cast<int>(size.size()),
                              &extent);
        RECT sizeRect = {cross.left - S(8) - extent.cx, line.top,
                         cross.left - S(8), line.bottom};
        SetTextColor(dc, g.colors.subtle);
        DrawTextW(dc, size.c_str(), -1, &sizeRect,
                  DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX |
                      DT_NOCLIP);
        RECT text = {line.left + S(8) + g.iconSize + S(10), line.top,
                     sizeRect.left - S(10), line.bottom};
        SetTextColor(dc, missing ? g.colors.subtle : g.colors.text);
        DrawTextW(dc, row.text.c_str(), -1, &text,
                  DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
    }
    SelectObject(dc, oldFont);
}

void PaintBuffered(HWND hWnd, void (*paint)(HDC, const RECT&)) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hWnd, &ps);
    RECT rc;
    GetClientRect(hWnd, &rc);
    HDC memory = CreateCompatibleDC(dc);
    HBITMAP bitmap = CreateCompatibleBitmap(dc, std::max<int>(rc.right, 1),
                                            std::max<int>(rc.bottom, 1));
    HGDIOBJ old = SelectObject(memory, bitmap);
    paint(memory, rc);
    BitBlt(dc, 0, 0, rc.right, rc.bottom, memory, 0, 0, SRCCOPY);
    SelectObject(memory, old);
    DeleteObject(bitmap);
    DeleteDC(memory);
    EndPaint(hWnd, &ps);
}

void SelectBasketRow(int step) {
    int count = static_cast<int>(g_basket.rows.size());
    int row = g_basket.selected;
    do {
        row += step;
    } while (row >= 0 && row < count && g_basket.rows[row].item < 0);
    if (row < 0 || row >= count) {
        return;
    }
    g_basket.selected = row;
    RECT rc;
    GetClientRect(g_basket.list, &rc);
    int top = g_basket.rows[row].top;
    int bottom = top + g_basket.rows[row].height;
    if (row == 1) {
        top = 0;  // With the folder's name
    }
    if (top < g_basket.scroll) {
        ScrollBasket(top);
    } else if (bottom > g_basket.scroll + rc.bottom) {
        ScrollBasket(bottom - rc.bottom);
    }
    InvalidateRect(g_basket.list, nullptr, FALSE);
}

LRESULT CALLBACK BasketListProc(HWND hWnd,
                                UINT uMsg,
                                WPARAM wParam,
                                LPARAM lParam) {
    auto setHot = [&](int row, bool cross) {
        if (row != g_basket.hot || cross != g_basket.hotCross) {
            g_basket.hot = row;
            g_basket.hotCross = cross;
            InvalidateRect(hWnd, nullptr, FALSE);
        }
    };
    auto hitTest = [&](bool* cross) {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT rc;
        GetClientRect(hWnd, &rc);
        *cross = false;
        for (size_t i = 0; i < g_basket.rows.size(); i++) {
            const BasketRow& row = g_basket.rows[i];
            int y = pt.y + g_basket.scroll;
            if (row.item >= 0 && y >= row.top && y < row.top + row.height &&
                PtInRect(&rc, pt)) {
                RECT where = BasketCrossRect(row, rc.right);
                *cross = PtInRect(&where, pt);
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    bool cross = false;
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            PaintBuffered(hWnd, PaintBasketList);
            return 0;
        case WM_GETDLGCODE:
            return DLGC_WANTARROWS;
        case WM_KILLFOCUS:
            g_basket.selected = -1;
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;
        case WM_MOUSEMOVE: {
            int row = hitTest(&cross);
            setHot(row, cross);
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hWnd, 0};
            TrackMouseEvent(&track);
            return 0;
        }
        case WM_MOUSELEAVE:
            setHot(-1, false);
            return 0;
        case WM_LBUTTONDOWN: {
            SetFocus(hWnd);
            int row = hitTest(&cross);
            if (row >= 0 && cross) {
                g_basket.selected = -1;
                RemoveBasketRow(row);
            } else if (row >= 0) {
                g_basket.selected = row;
                InvalidateRect(hWnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_DOWN || wParam == VK_UP) {
                SelectBasketRow(wParam == VK_DOWN ? 1 : -1);
            } else if (wParam == VK_DELETE) {
                RemoveBasketRow(g_basket.selected);
            }
            return 0;
        case WM_MOUSEWHEEL:
            ScrollBasket(g_basket.scroll -
                         GET_WHEEL_DELTA_WPARAM(wParam) * S(96) / WHEEL_DELTA);
            return 0;
        case WM_VSCROLL: {
            SCROLLINFO info = {sizeof(info)};
            info.fMask = SIF_ALL;
            GetScrollInfo(hWnd, SB_VERT, &info);
            int page = static_cast<int>(info.nPage);
            int position = info.nPos;
            switch (LOWORD(wParam)) {
                case SB_LINEUP: position -= S(32); break;
                case SB_LINEDOWN: position += S(32); break;
                case SB_PAGEUP: position -= page; break;
                case SB_PAGEDOWN: position += page; break;
                case SB_THUMBTRACK: position = info.nTrackPos; break;
                case SB_TOP: position = 0; break;
                case SB_BOTTOM: position = info.nMax; break;
            }
            ScrollBasket(position);
            return 0;
        }
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

LRESULT CALLBACK BasketPanelProc(HWND hWnd,
                                 UINT uMsg,
                                 WPARAM wParam,
                                 LPARAM lParam) {
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            PaintBuffered(hWnd, PaintBasketPanel);
            return 0;
        case WM_ACTIVATE:
            // Clicking anywhere else closes it, as with a menu.
            if (LOWORD(wParam) == WA_INACTIVE && BasketPanelShown()) {
                POINT pt;
                GetCursorPos(&pt);
                // A click on the button comes right after this.
                if (WindowFromPoint(pt) == g.basketButton) {
                    g_basket.closedByButton = GetTickCount64();
                }
                HideBasketPanel(false);
                // If it went to another program, the title bar has to show it.
                if (!lParam) {
                    SendMessageW(g.main, WM_NCACTIVATE, FALSE, 0);
                }
            }
            return 0;
        case WM_MOUSEWHEEL:
            return SendMessageW(g_basket.list, uMsg, wParam, lParam);
        case WM_DRAWITEM:
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        case WM_COMMAND:
            if (HIWORD(wParam) != BN_CLICKED) {
                break;
            }
            switch (LOWORD(wParam)) {
                case ID_BASKET_EMPTY:
                    g_basket.items.clear();
                    OnBasketChanged();
                    LayoutBasketPanel();
                    SetFocus(g_basket.list);
                    return 0;
                case ID_BASKET_COPY:
                    TransferBasket(false);
                    return 0;
                case ID_BASKET_MOVE:
                    TransferBasket(true);
                    return 0;
            }
            break;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// Keys in the panel: Esc closes it, Enter presses the button (or copies), and
// Tab goes around. Returns whether the message was for the panel.
bool HandleBasketPanelMessage(MSG& msg) {
    if (!BasketPanelShown() ||
        (msg.hwnd != g_basket.panel && !IsChild(g_basket.panel, msg.hwnd))) {
        return false;
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
        HideBasketPanel();
        FocusView(ActivePane());
        return true;
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
        HWND button = msg.hwnd == g_basket.list ? g_basket.copy : msg.hwnd;
        if (IsWindowVisible(button) && IsWindowEnabled(button)) {
            SendMessageW(button, BM_CLICK, 0, 0);
        }
        return true;
    }
    if (!IsDialogMessageW(g_basket.panel, &msg)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}

// Dropping files on the button adds them. They stay where they are.
class BasketDropTarget final : public IDropTarget {
   public:
    BasketDropTarget() {
        CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(helper_.Put()));
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG refs = --refs_;
        if (refs == 0) {
            delete this;
        }
        return refs;
    }

    IFACEMETHODIMP DragEnter(IDataObject* data,
                             DWORD,
                             POINTL pt,
                             DWORD* effect) override {
        ComPtr<IShellItemArray> items;
        paths_.clear();
        if (SUCCEEDED(SHCreateShellItemArrayFromDataObject(
                data, IID_PPV_ARGS(items.Put())))) {
            paths_ = PathsOfItems(items.Get());
        }
        *effect = Effect(*effect);
        if (helper_) {
            POINT point = {pt.x, pt.y};
            helper_->DragEnter(g.basketButton, data, &point, *effect);
        }
        if (*effect) {
            SetPropW(g.basketButton, L"checked", reinterpret_cast<HANDLE>(1));
            InvalidateRect(g.basketButton, nullptr, FALSE);
        }
        return S_OK;
    }
    IFACEMETHODIMP DragOver(DWORD, POINTL pt, DWORD* effect) override {
        *effect = Effect(*effect);
        if (helper_) {
            POINT point = {pt.x, pt.y};
            helper_->DragOver(&point, *effect);
        }
        return S_OK;
    }
    IFACEMETHODIMP DragLeave() override {
        if (helper_) {
            helper_->DragLeave();
        }
        EndDrag();
        return S_OK;
    }
    IFACEMETHODIMP Drop(IDataObject* data,
                        DWORD,
                        POINTL pt,
                        DWORD* effect) override {
        *effect = Effect(*effect);
        if (helper_) {
            POINT point = {pt.x, pt.y};
            helper_->Drop(data, &point, *effect);
        }
        std::vector<std::wstring> paths = std::move(paths_);
        bool allowed = *effect != DROPEFFECT_NONE;
        EndDrag();
        if (allowed) {
            AddToBasket(paths);
        }
        return S_OK;
    }

   private:
    // A link, never a move: the source mustn't delete anything.
    DWORD Effect(DWORD allowed) const {
        if (paths_.empty()) {
            return DROPEFFECT_NONE;
        }
        return allowed & DROPEFFECT_LINK ? DROPEFFECT_LINK
                                         : allowed & DROPEFFECT_COPY;
    }
    void EndDrag() {
        paths_.clear();
        RemovePropW(g.basketButton, L"checked");
        InvalidateRect(g.basketButton, nullptr, FALSE);
    }

    ULONG refs_ = 1;
    ComPtr<IDropTargetHelper> helper_;
    std::vector<std::wstring> paths_;
};

void CreateBasketButton() {
    g.basketButton = CreateButton(
        g.main, ID_BASKET, kGlyphBasket, L"Basket",
        L"Collect files from several folders, then copy or move them together. "
        L"Drag files here or press Ctrl+B to add them");
    auto* target = new BasketDropTarget();
    RegisterDragDrop(g.basketButton, target);
    target->Release();
    UpdateBasketButton();
}


////////////////////////////////////////////////////////////////////////////////
// Search box suggestions
//
// Typing in a pane's search box still filters the folder. A list under the
// box also offers folders you've visited whose names match, searching this
// folder and its subfolders, and searching all your files (with the Windows
// search index). Up/Down and Enter choose, Esc closes the list.

constexpr WCHAR kSuggestClass[] = L"DualPaneSuggest";
constexpr size_t kMaxFolderSuggestions = 5;

struct SuggestRow {
    enum Kind {
        Folder,
        RecentFile,
        SearchHere,
        SearchEverywhere,
        ShowRecent
    } kind = Folder;
    FolderEntry folder;  // Also a recent file's name and where it is
    std::wstring text;   // For the other rows
    int icon = -1;       // A recent file's icon
    bool lineBefore = false;
    int top = 0;
    int height = 0;
};

struct Suggestions {
    HWND window = nullptr;
    Pane* pane = nullptr;
    std::vector<SuggestRow> rows;
    int selected = -1;  // -1: none, so Enter searches subfolders as before
    int folderIcon = -1;
} g_suggest;

void HideSuggestions() {
    if (g_suggest.window && IsWindowVisible(g_suggest.window)) {
        ShowWindow(g_suggest.window, SW_HIDE);
    }
    g_suggest.pane = nullptr;
    g_suggest.rows.clear();
    g_suggest.selected = -1;
}

bool SuggestionsShown(Pane* pane) {
    return g_suggest.window && g_suggest.pane == pane &&
           IsWindowVisible(g_suggest.window) && !g_suggest.rows.empty();
}

void PaintSuggestions(HDC dc) {
    RECT rc;
    GetClientRect(g_suggest.window, &rc);
    FillRect(dc, &rc, g.barBrush);
    if (!IsWindows11OrLater()) {
        HBRUSH border = CreateSolidBrush(g.colors.border);
        FrameRect(dc, &rc, border);
        DeleteObject(border);
    }
    SetBkMode(dc, TRANSPARENT);
    for (size_t i = 0; i < g_suggest.rows.size(); i++) {
        const SuggestRow& row = g_suggest.rows[i];
        if (row.lineBefore) {
            RECT line = {S(10), row.top - S(5), rc.right - S(10),
                         row.top - S(5) + std::max(1, S(1))};
            HBRUSH brush = CreateSolidBrush(g.colors.border);
            FillRect(dc, &line, brush);
            DeleteObject(brush);
        }
        RECT box = {S(6), row.top, rc.right - S(6), row.top + row.height};
        if (static_cast<int>(i) == g_suggest.selected) {
            FillRoundRect(dc, box, g.colors.hover);
        }
        int textLeft = box.left + S(10) + g.iconSize + S(12);
        int textRight = box.right - S(30);
        if (row.kind == SuggestRow::Folder ||
            row.kind == SuggestRow::RecentFile) {
            int icon = row.kind == SuggestRow::RecentFile ? row.icon
                                                          : g_suggest.folderIcon;
            if (g.smallImages && icon >= 0) {
                ImageList_Draw(g.smallImages, icon, dc,
                               box.left + S(10),
                               box.top + (row.height - g.iconSize) / 2,
                               ILD_TRANSPARENT);
            }
            int middle = (box.top + box.bottom) / 2;
            bool twoLines = !row.folder.parent.empty();
            HGDIOBJ old = SelectObject(dc, g.boldFont);
            SetTextColor(dc, g.colors.text);
            RECT name = {textLeft, twoLines ? box.top + S(3) : box.top,
                         textRight, twoLines ? middle + S(1) : box.bottom};
            DrawTextW(dc, row.folder.name.c_str(), -1, &name,
                      DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX |
                          (twoLines ? DT_BOTTOM : DT_VCENTER));
            if (twoLines) {
                SelectObject(dc, g.textFont);
                SetTextColor(dc, g.colors.subtle);
                std::wstring parent = row.folder.parent;
                RECT path = {textLeft, middle + S(1), textRight,
                             box.bottom - S(3)};
                DrawTextW(dc, parent.data(), -1, &path,
                          DT_LEFT | DT_TOP | DT_SINGLELINE | DT_PATH_ELLIPSIS |
                              DT_NOPREFIX | DT_MODIFYSTRING);
            }
            if (row.folder.favorite) {
                RECT star = {box.right - S(28), box.top, box.right - S(6),
                             box.bottom};
                DrawGlyph(dc, kGlyphStarFilled, g.smallIconFont, star,
                          g.colors.accent);
            }
            SelectObject(dc, old);
        } else {
            RECT glyph = {box.left + S(10), box.top,
                          box.left + S(10) + g.iconSize, box.bottom};
            DrawGlyph(dc,
                      row.kind == SuggestRow::ShowRecent ? kGlyphHistory
                                                         : kGlyphSearch,
                      g.smallIconFont, glyph, g.colors.text);
            HGDIOBJ old = SelectObject(dc, g.textFont);
            SetTextColor(dc, g.colors.text);
            RECT text = {textLeft, box.top, box.right - S(10), box.bottom};
            DrawTextW(dc, row.text.c_str(), -1, &text,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                          DT_NOPREFIX);
            SelectObject(dc, old);
        }
    }
}

int SuggestionAt(POINT pt) {
    for (size_t i = 0; i < g_suggest.rows.size(); i++) {
        const SuggestRow& row = g_suggest.rows[i];
        if (pt.y >= row.top && pt.y < row.top + row.height) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void SearchEverywhere(Pane* pane);
void ChooseSuggestion(int index);
void ShowRecentFiles(Pane* pane);
void ShowRecentFileInPane(Pane* pane, const std::wstring& path);

LRESULT CALLBACK SuggestWndProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                                LPARAM lParam) {
    switch (uMsg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;  // Keep typing in the search box
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            HDC memory = CreateCompatibleDC(dc);
            HBITMAP bitmap = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
            HGDIOBJ oldBitmap = SelectObject(memory, bitmap);
            PaintSuggestions(memory);
            BitBlt(dc, 0, 0, rc.right, rc.bottom, memory, 0, 0, SRCCOPY);
            SelectObject(memory, oldBitmap);
            DeleteObject(bitmap);
            DeleteDC(memory);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            int row = SuggestionAt({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            if (row != g_suggest.selected) {
                g_suggest.selected = row;
                InvalidateRect(hWnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hWnd, 0};
            TrackMouseEvent(&track);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (g_suggest.selected >= 0) {
                g_suggest.selected = -1;
                InvalidateRect(hWnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            int row = SuggestionAt({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            if (row >= 0) {
                ChooseSuggestion(row);
            }
            return 0;
        }
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

void PlaceSuggestions(Pane* pane, int height) {
    int y = height;
    // Under the search box, lined up with its right edge.
    RECT box = pane->searchBox;
    MapWindowPoints(pane->hwnd, nullptr, reinterpret_cast<POINT*>(&box), 2);
    int width = std::max(static_cast<int>(box.right - box.left), S(460));
    int x = box.right - width;
    MONITORINFO monitor = {sizeof(monitor)};
    if (GetMonitorInfoW(MonitorFromRect(&box, MONITOR_DEFAULTTONEAREST),
                        &monitor)) {
        x = std::max(x, static_cast<int>(monitor.rcWork.left) + S(4));
    }
    SetWindowPos(g_suggest.window, nullptr, x, box.bottom + S(4), width, y,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_suggest.window, nullptr, FALSE);
}

int RecentSuggestions(Pane* pane);

// Rebuilds the list for what's in the pane's search box.
void UpdateSuggestions(Pane* pane) {
    std::wstring query = Trimmed(GetWindowString(pane->search));
    if (GetFocus() != pane->search) {
        HideSuggestions();
        return;
    }
    if (!g_suggest.window) {
        g_suggest.window = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kSuggestClass, L"",
            WS_POPUP, 0, 0, 0, 0, g.main, nullptr, g.instance, nullptr);
        if (!g_suggest.window) {
            return;
        }
        StyleDialogWindow(g_suggest.window, true);
        SHFILEINFOW info = {};
        if (SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY, &info,
                           sizeof(info),
                           SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX |
                               SHGFI_SMALLICON)) {
            g_suggest.folderIcon = info.iIcon;
        }
    }
    if (query.empty()) {
        // Nothing typed yet: recent files and folders.
        PlaceSuggestions(pane, RecentSuggestions(pane));
        return;
    }

    std::vector<std::wstring> words;
    std::wstring lower = LowerText(query);
    size_t start = 0;
    while (start < lower.size()) {
        size_t end = lower.find(L' ', start);
        if (end == std::wstring::npos) {
            end = lower.size();
        }
        if (end > start) {
            words.push_back(lower.substr(start, end - start));
        }
        start = end + 1;
    }

    // Folders: recent ones, then favorites, without the one showing now.
    std::wstring current = LowerText(
        PidlName(GetPaneFolder(pane).Get(), SIGDN_FILESYSPATH));
    std::vector<FolderEntry> candidates;
    std::set<std::wstring> seen = {current};
    for (const std::wstring& path : g_recentFolders) {
        if (seen.insert(LowerText(path)).second) {
            candidates.push_back(MakeFolderEntry(path, false));
        }
    }
    for (const Favorite& favorite : g_favorites) {
        if (favorite.pair) {
            continue;
        }
        std::wstring path = PidlName(favorite.pidl.Get(), SIGDN_FILESYSPATH);
        if (path.empty()) {
            continue;
        }
        if (seen.insert(LowerText(path)).second) {
            candidates.push_back(MakeFolderEntry(path, true));
        } else {
            for (FolderEntry& entry : candidates) {
                if (_wcsicmp(entry.path.c_str(), path.c_str()) == 0) {
                    entry.favorite = true;
                }
            }
        }
    }
    // Windows' own folders, even before a pane has shown them.
    for (const KNOWNFOLDERID* id :
         {&FOLDERID_Desktop, &FOLDERID_Documents, &FOLDERID_Downloads,
          &FOLDERID_Pictures, &FOLDERID_Music, &FOLDERID_Videos}) {
        std::wstring path = KnownFolderPath(*id);
        if (!path.empty() && seen.insert(LowerText(path)).second) {
            candidates.push_back(MakeFolderEntry(path, false));
        }
    }
    std::vector<std::pair<int, size_t>> scored;
    for (size_t i = 0; i < candidates.size(); i++) {
        int score = FolderMatchScore(candidates[i], words);
        if (score >= 0) {
            scored.push_back({score, i});
        }
    }
    std::stable_sort(scored.begin(), scored.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });

    g_suggest.pane = pane;
    g_suggest.rows.clear();
    g_suggest.selected = -1;
    int y = S(6);
    int folderHeight = std::max(S(44), 2 * g.textHeight + S(10));
    for (size_t i = 0; i < scored.size() && i < kMaxFolderSuggestions; i++) {
        SuggestRow row;
        row.kind = SuggestRow::Folder;
        row.folder = candidates[scored[i].second];
        row.top = y;
        row.height = folderHeight;
        y += row.height;
        g_suggest.rows.push_back(std::move(row));
    }
    if (!g_suggest.rows.empty()) {
        y += S(9);  // Room for a line
    }
    Pidl origin = (pane->inSearchResults && pane->searchOrigin)
                      ? ClonePidl(pane->searchOrigin.Get())
                      : GetPaneFolder(pane);
    std::wstring here = PidlName(origin.Get(), SIGDN_NORMALDISPLAY);
    SuggestRow searchHere;
    searchHere.kind = SuggestRow::SearchHere;
    searchHere.text = L"Search \u201C" + query + L"\u201D in " + here +
                      L" and its subfolders";
    searchHere.lineBefore = !g_suggest.rows.empty();
    SuggestRow everywhere;
    everywhere.kind = SuggestRow::SearchEverywhere;
    everywhere.text = L"Search \u201C" + query + L"\u201D in all your files";
    for (SuggestRow* row : {&searchHere, &everywhere}) {
        row->top = y;
        row->height = std::max(S(36), g.textHeight + S(16));
        y += row->height;
        g_suggest.rows.push_back(std::move(*row));
    }
    y += S(6);

    PlaceSuggestions(pane, y);
}

void MoveSuggestion(int step) {
    int count = static_cast<int>(g_suggest.rows.size());
    if (count == 0) {
        return;
    }
    int next = g_suggest.selected + step;
    if (next < -1) {
        next = count - 1;
    } else if (next >= count) {
        next = -1;
    }
    g_suggest.selected = next;
    InvalidateRect(g_suggest.window, nullptr, FALSE);
}

void ChooseSuggestion(int index) {
    Pane* pane = g_suggest.pane;
    if (!pane || index < 0 || index >= static_cast<int>(g_suggest.rows.size())) {
        return;
    }
    SuggestRow row = g_suggest.rows[index];
    HideSuggestions();
    switch (row.kind) {
        case SuggestRow::Folder:
            if (OpenPath(pane, row.folder.path.c_str())) {
                FocusView(pane);
            } else {
                ForgetFolder(row.folder.path);
                ShowMessage(L"Couldn't open that folder",
                            L"\"" + row.folder.path +
                                L"\" can't be found. It may have been moved, "
                                L"renamed or deleted, or it's on a drive that "
                                L"isn't connected. It's been taken off the "
                                L"suggestions.",
                            {{kGlyphClose, L"Close"}});
            }
            break;
        case SuggestRow::SearchHere:
            SearchSubfolders(pane);
            break;
        case SuggestRow::SearchEverywhere:
            SearchEverywhere(pane);
            break;
        case SuggestRow::RecentFile:
            ShowRecentFileInPane(pane, row.folder.path);
            break;
        case SuggestRow::ShowRecent:
            ShowRecentFiles(pane);
            break;
    }
}

// Del with the cursor at the end of the search text takes the highlighted
// folder off the suggestions.
bool ForgetSelectedSuggestion(Pane* pane) {
    if (!SuggestionsShown(pane) || g_suggest.selected < 0 ||
        g_suggest.rows[g_suggest.selected].kind != SuggestRow::Folder ||
        g_suggest.rows[g_suggest.selected].folder.favorite) {
        return false;
    }
    DWORD selStart = 0, selEnd = 0;
    SendMessageW(pane->search, EM_GETSEL, reinterpret_cast<WPARAM>(&selStart),
                 reinterpret_cast<LPARAM>(&selEnd));
    if (selStart != selEnd ||
        static_cast<int>(selEnd) != GetWindowTextLengthW(pane->search)) {
        return false;
    }
    ForgetFolder(g_suggest.rows[g_suggest.selected].folder.path);
    UpdateSuggestions(pane);
    return true;
}

// Searches your user folder (Desktop, Documents, Downloads, Pictures, ...),
// which Windows indexes, so results come quickly.
void SearchEverywhere(Pane* pane) {
    std::wstring query = Trimmed(GetWindowString(pane->search));
    Pidl profile;
    if (query.empty() ||
        FAILED(SHGetKnownFolderIDList(FOLDERID_Profile, 0, nullptr,
                                      profile.Put()))) {
        return;
    }
    ShowSearchResults(pane, profile.Get(), query,
                      query + L" - Search results in your files");
}

////////////////////////////////////////////////////////////////////////////////
// Recent files
//
// The Recent button (on the favorites bar) shows the files in your user
// folders that changed or arrived in the past week, newest first, as search
// results in the pane: real files, so they can be copied, moved and so on.
// The search box, before anything is typed, lists the files you opened
// recently (from Windows' own Recent items).

constexpr int kRecentDays = 7;

// IConditionFactory, which builds search conditions, isn't in MinGW's
// headers.
struct IConditionFactoryLocal : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE MakeNot(ICondition* condition,
                                              BOOL simplify,
                                              ICondition** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE MakeAndOr(CONDITION_TYPE type,
                                                IEnumUnknown* conditions,
                                                BOOL simplify,
                                                ICondition** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE MakeLeaf(LPCWSTR propertyName,
                                               CONDITION_OPERATION operation,
                                               LPCWSTR valueType,
                                               const PROPVARIANT* value,
                                               IUnknown* propertyNameTerm,
                                               IUnknown* operationTerm,
                                               IUnknown* valueTerm,
                                               BOOL expand,
                                               ICondition** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE Resolve(ICondition* condition,
                                              int options,
                                              const SYSTEMTIME* now,
                                              ICondition** result) = 0;
};
// Neither are the interfaces that read what's typed in a search box.
struct IQuerySolutionLocal : public IConditionFactoryLocal {
    virtual HRESULT STDMETHODCALLTYPE GetQuery(ICondition** query,
                                               IUnknown** mainType) = 0;
    // More methods follow, which DualPane doesn't use.
};
struct IQueryParserLocal : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Parse(LPCWSTR text,
                                            IEnumUnknown* customProperties,
                                            IQuerySolutionLocal** result) = 0;
    // More methods follow, which DualPane doesn't use.
};
struct IQueryParserManagerLocal : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateLoadedParser(LPCWSTR catalog,
                                                         LANGID language,
                                                         REFIID riid,
                                                         void** parser) = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeOptions(
        BOOL naturalLanguage,
        BOOL autoWildcard,
        IQueryParserLocal* parser) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetOption(int option,
                                                const PROPVARIANT* value) = 0;
};
const IID kIIDQueryParser = {
    0x2EBDEE67, 0x3505, 0x43F8, {0x99, 0x46, 0xEA, 0x44, 0xAB, 0xC8, 0xE5, 0xB0}};
const IID kIIDQueryParserManager = {
    0xA879E3C4, 0xAF77, 0x44FB, {0x8F, 0x37, 0xEB, 0xD1, 0x48, 0x7C, 0xF9, 0x20}};
const CLSID kCLSIDQueryParserManager = {
    0x5088B39A, 0x29B4, 0x4D9D, {0x82, 0x45, 0x4E, 0xE2, 0x89, 0x22, 0x2F, 0x66}};

const IID kIIDConditionFactory = {
    0xA5EFE073, 0xB16F, 0x474F, {0x9F, 0x3E, 0x9F, 0x8B, 0x49, 0x7A, 0x3E, 0x08}};
const CLSID kCLSIDConditionFactory = {
    0xE03E85B0, 0x7BE3, 0x4000, {0xBA, 0x98, 0x6C, 0x13, 0xDE, 0x9F, 0xA4, 0x86}};

// Property keys, spelled out so no extra library is needed.
const PROPERTYKEY kKeyItemName = {
    {0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 10};
const PROPERTYKEY kKeySize = {
    {0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 12};
const PROPERTYKEY kKeyDateModified = {
    {0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 14};
const PROPERTYKEY kKeyFolderPath = {
    {0xE3E0584C, 0xB788, 0x4A5A, {0xBB, 0x20, 0x7F, 0x5A, 0x44, 0xC9, 0xAC, 0xDD}}, 6};

// A list of conditions to combine with "and" or "or".
class ConditionList final : public IEnumUnknown {
   public:
    explicit ConditionList(std::vector<ICondition*> items) : items_(items) {
        for (ICondition* item : items_) {
            item->AddRef();
        }
    }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_IEnumUnknown) {
            *ppv = static_cast<IEnumUnknown*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs_); }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG refs = InterlockedDecrement(&refs_);
        if (refs == 0) {
            delete this;
        }
        return refs;
    }
    IFACEMETHODIMP Next(ULONG count, IUnknown** out, ULONG* fetched) override {
        ULONG done = 0;
        while (done < count && at_ < items_.size()) {
            out[done] = items_[at_++];
            out[done]->AddRef();
            done++;
        }
        if (fetched) {
            *fetched = done;
        }
        return done == count ? S_OK : S_FALSE;
    }
    IFACEMETHODIMP Skip(ULONG count) override {
        at_ = std::min(items_.size(), at_ + count);
        return at_ < items_.size() ? S_OK : S_FALSE;
    }
    IFACEMETHODIMP Reset() override {
        at_ = 0;
        return S_OK;
    }
    IFACEMETHODIMP Clone(IEnumUnknown** result) override {
        *result = nullptr;
        return E_NOTIMPL;
    }

   private:
    ~ConditionList() {
        for (ICondition* item : items_) {
            item->Release();
        }
    }
    std::vector<ICondition*> items_;
    size_t at_ = 0;
    LONG refs_ = 1;
};

HRESULT CombineConditions(IConditionFactoryLocal* factory,
                          CONDITION_TYPE type,
                          std::vector<ICondition*> items,
                          ICondition** result) {
    auto* list = new ConditionList(std::move(items));
    HRESULT hr = factory->MakeAndOr(type, list, FALSE, result);
    list->Release();
    return hr;
}

// Files (not folders) changed or created since `since`.
bool MakeRecentCondition(ULONGLONG since, ComPtr<ICondition>& result) {
    ComPtr<IConditionFactoryLocal> factory;
    if (FAILED(CoCreateInstance(kCLSIDConditionFactory, nullptr,
                                CLSCTX_INPROC_SERVER, kIIDConditionFactory,
                                reinterpret_cast<void**>(factory.Put())))) {
        return false;
    }
    FILETIME time = {static_cast<DWORD>(since), static_cast<DWORD>(since >> 32)};
    PROPVARIANT date;
    PROPVARIANT folderKind;
    InitPropVariantFromFileTime(&time, &date);
    InitPropVariantFromString(L"folder", &folderKind);
    ComPtr<ICondition> modified, created, isFolder, notFolder, either;
    bool ok =
        SUCCEEDED(factory->MakeLeaf(L"System.DateModified",
                                    COP_GREATERTHANOREQUAL, nullptr, &date,
                                    nullptr, nullptr, nullptr, FALSE,
                                    modified.Put())) &&
        SUCCEEDED(factory->MakeLeaf(L"System.DateCreated",
                                    COP_GREATERTHANOREQUAL, nullptr, &date,
                                    nullptr, nullptr, nullptr, FALSE,
                                    created.Put())) &&
        SUCCEEDED(CombineConditions(factory.Get(), CT_OR_CONDITION,
                                    {modified.Get(), created.Get()},
                                    either.Put()));
    // Leave out folders, if Windows can tell them apart here.
    if (ok &&
        SUCCEEDED(factory->MakeLeaf(L"System.Kind", COP_EQUAL, nullptr,
                                    &folderKind, nullptr, nullptr, nullptr,
                                    FALSE, isFolder.Put())) &&
        SUCCEEDED(factory->MakeNot(isFolder.Get(), FALSE, notFolder.Put())) &&
        SUCCEEDED(CombineConditions(factory.Get(), CT_AND_CONDITION,
                                    {either.Get(), notFolder.Get()},
                                    result.Put()))) {
        // Done
    } else if (ok) {
        result = std::move(either);
    }
    PropVariantClear(&date);
    PropVariantClear(&folderKind);
    return ok && result;
}

// True if Windows sees the item as a folder the pane can show. Anything
// else given to the pane is opened, which means a File Explorer window.
bool IsBrowsableFolder(PCIDLIST_ABSOLUTE pidl) {
    ComPtr<IShellItem> item;
    SFGAOF attributes = 0;
    return pidl &&
           SUCCEEDED(SHCreateItemFromIDList(pidl, IID_PPV_ARGS(item.Put()))) &&
           SUCCEEDED(item->GetAttributes(SFGAO_FOLDER, &attributes)) &&
           (attributes & SFGAO_FOLDER);
}

// The same list as a Windows Search link, as "Search all your files" uses:
// files in the user folder changed or created after a date. Windows reads
// some ways of writing the query better than others, so this tries a few and
// keeps the first that Windows opens as a folder.
bool RecentFilesSearchLink(const std::wstring& profile,
                           ULONGLONG since,
                           Pidl& results) {
    FILETIME utc = {static_cast<DWORD>(since), static_cast<DWORD>(since >> 32)};
    SYSTEMTIME systemTime, localTime;
    if (!FileTimeToSystemTime(&utc, &systemTime) ||
        !SystemTimeToTzSpecificLocalTime(nullptr, &systemTime, &localTime)) {
        return false;
    }
    WCHAR iso[32];
    swprintf_s(iso, L"%04u-%02u-%02u", localTime.wYear, localTime.wMonth,
               localTime.wDay);
    WCHAR local[64] = {};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &localTime,
                    nullptr, local, ARRAYSIZE(local), nullptr);
    std::vector<std::wstring> queries = {
        std::wstring(L"datemodified:>=") + iso,
        std::wstring(L"System.DateModified:>=") + iso,
    };
    if (local[0]) {
        queries.push_back(std::wstring(L"datemodified:>=") + local);
        queries.push_back(std::wstring(L"System.DateModified:>=") + local +
                          L" OR System.DateCreated:>=" + local);
    }
    for (const std::wstring& query : queries) {
        std::wstring url = L"search-ms:displayname=" +
                           UrlEncode(L"Recent files") + L"&query=" +
                           UrlEncode(query) + L"&crumb=location:" +
                           UrlEncode(profile);
        Pidl candidate;
        if (SUCCEEDED(SHParseDisplayName(url.c_str(), nullptr, candidate.Put(),
                                         0, nullptr)) &&
            IsBrowsableFolder(candidate.Get())) {
            results = std::move(candidate);
            return true;
        }
    }
    return false;
}

// Once the Recent view has opened: newest first, with details.
void ApplyRecentSort(Pane* pane) {
    if (!pane->sortNewestFirst) {
        return;
    }
    pane->sortNewestFirst = false;
    ComPtr<IFolderView2> folderView;
    if (pane->browser && SUCCEEDED(pane->browser->GetCurrentView(
                             IID_PPV_ARGS(folderView.Put())))) {
        folderView->SetCurrentViewMode(FVM_DETAILS);
        SORTCOLUMN sort = {kKeyDateModified, SORT_DESCENDING};
        folderView->SetSortColumns(&sort, 1);
    }
}

// Turns what was typed in a search box into a search condition, the way File
// Explorer does: words, and things like "size:>10MB" or "date:today".
bool ParseSearch(const std::wstring& query, ComPtr<ICondition>& result) {
    ComPtr<IQueryParserManagerLocal> manager;
    ComPtr<IQueryParserLocal> parser;
    ComPtr<IQuerySolutionLocal> solution;
    ComPtr<ICondition> condition;
    if (SUCCEEDED(CoCreateInstance(kCLSIDQueryParserManager, nullptr,
                                   CLSCTX_INPROC_SERVER, kIIDQueryParserManager,
                                   reinterpret_cast<void**>(manager.Put()))) &&
        SUCCEEDED(manager->CreateLoadedParser(
            L"SystemIndex", GetUserDefaultUILanguage(), kIIDQueryParser,
            reinterpret_cast<void**>(parser.Put()))) &&
        SUCCEEDED(manager->InitializeOptions(FALSE, TRUE, parser.Get())) &&
        SUCCEEDED(parser->Parse(query.c_str(), nullptr, solution.Put())) &&
        solution && SUCCEEDED(solution->GetQuery(condition.Put(), nullptr)) &&
        condition) {
        // Works out dates such as "today".
        constexpr int kDontSplitWords = 0x10;
        SYSTEMTIME now;
        GetLocalTime(&now);
        if (SUCCEEDED(solution->Resolve(condition.Get(), kDontSplitWords, &now,
                                        result.Put())) &&
            result) {
            return true;
        }
    }
    // Look for the text in the names.
    ComPtr<IConditionFactoryLocal> factory;
    if (FAILED(CoCreateInstance(kCLSIDConditionFactory, nullptr,
                                CLSCTX_INPROC_SERVER, kIIDConditionFactory,
                                reinterpret_cast<void**>(factory.Put())))) {
        return false;
    }
    PROPVARIANT text;
    if (FAILED(InitPropVariantFromString(query.c_str(), &text))) {
        return false;
    }
    HRESULT hr = factory->MakeLeaf(L"System.FileName", COP_VALUE_CONTAINS,
                                   nullptr, &text, nullptr, nullptr, nullptr,
                                   FALSE, result.Put());
    PropVariantClear(&text);
    return SUCCEEDED(hr) && result;
}

// Makes the list of search results as a folder that the pane can show.
bool MakeSearchResults(PCIDLIST_ABSOLUTE where,
                       const std::wstring& query,
                       const std::wstring& title,
                       Pidl& results) {
    ComPtr<IShellItem> folder;
    ComPtr<IShellItemArray> scope;
    ComPtr<ICondition> condition;
    ComPtr<ISearchFolderItemFactory> search;
    if (SUCCEEDED(SHCreateItemFromIDList(where, IID_PPV_ARGS(folder.Put()))) &&
        SUCCEEDED(SHCreateShellItemArrayFromShellItem(
            folder.Get(), IID_PPV_ARGS(scope.Put()))) &&
        ParseSearch(query, condition) &&
        SUCCEEDED(CoCreateInstance(CLSID_SearchFolderItemFactory, nullptr,
                                   CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(search.Put())))) {
        search->SetDisplayName(title.c_str());
        search->SetFolderLogicalViewMode(FLVM_DETAILS);
        PROPERTYKEY columns[] = {kKeyItemName, kKeyFolderPath, kKeyDateModified,
                                 kKeySize};
        search->SetVisibleColumns(ARRAYSIZE(columns), columns);
        if (SUCCEEDED(search->SetScope(scope.Get())) &&
            SUCCEEDED(search->SetCondition(condition.Get())) &&
            SUCCEEDED(search->GetIDList(results.Put())) &&
            IsBrowsableFolder(results.Get())) {
            return true;
        }
    }
    // The same as a Windows Search link. Not every PC sees it as a folder.
    std::wstring url =
        L"search-ms:displayname=" + UrlEncode(title) + L"&query=" +
        UrlEncode(query) + L"&crumb=location:" +
        UrlEncode(PidlName(where, SIGDN_DESKTOPABSOLUTEPARSING));
    Pidl link;
    if (SUCCEEDED(SHParseDisplayName(url.c_str(), nullptr, link.Put(), 0,
                                     nullptr)) &&
        IsBrowsableFolder(link.Get())) {
        results = std::move(link);
        return true;
    }
    return false;
}

// Searches a folder and its subfolders and shows the results in the pane.
// Back, or Esc, returns to the folder. The title has to say what was searched
// for: Windows takes results with the same title for the same folder, and
// would keep showing the earlier ones.
void ShowSearchResults(Pane* pane,
                       PCIDLIST_ABSOLUTE where,
                       const std::wstring& query,
                       const std::wstring& title) {
    Pidl results;
    if (!MakeSearchResults(where, query, title, results)) {
        ShowMessage(L"Couldn't search",
                    L"Windows didn't make the list of results. Windows Search "
                    L"may be turned off on this PC. Typing in the search box "
                    L"still filters the open folder.",
                    {{kGlyphClose, L"Close"}});
        return;
    }
    KillTimer(pane->hwnd, kFilterTimer);
    if (pane->filter && pane->filterActive) {
        pane->filter->SetText(L"");
        pane->filterActive = false;
    }
    pane->searchOrigin = SearchOrigin(pane);
    pane->expectSearchResults = true;
    Navigate(pane, results.Get());
    FocusView(pane);
}

// Shows recent files in a pane. Back, or Esc, returns to the folder.
void ShowRecentFiles(Pane* pane) {
    HideSuggestions();
    std::wstring profile = KnownFolderPath(FOLDERID_Profile);
    ComPtr<IShellItem> profileItem;
    ComPtr<IShellItemArray> scope;
    ComPtr<ICondition> condition;
    ComPtr<ISearchFolderItemFactory> search;
    Pidl results;
    ULONGLONG since = NowFileTime() - static_cast<ULONGLONG>(kRecentDays) *
                                          24ULL * 60 * 60 * 10000000ULL;
    bool ok =
        !profile.empty() &&
        SUCCEEDED(SHCreateItemFromParsingName(profile.c_str(), nullptr,
                                              IID_PPV_ARGS(profileItem.Put()))) &&
        SUCCEEDED(SHCreateShellItemArrayFromShellItem(
            profileItem.Get(), IID_PPV_ARGS(scope.Put()))) &&
        MakeRecentCondition(since, condition) &&
        SUCCEEDED(CoCreateInstance(CLSID_SearchFolderItemFactory, nullptr,
                                   CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(search.Put())));
    bool fromFactory = ok;
    if (ok) {
        search->SetDisplayName(L"Recent files");
        search->SetFolderLogicalViewMode(FLVM_DETAILS);
        PROPERTYKEY columns[] = {kKeyItemName, kKeyFolderPath, kKeyDateModified,
                                 kKeySize};
        search->SetVisibleColumns(ARRAYSIZE(columns), columns);
        SORTCOLUMN sort = {kKeyDateModified, SORT_DESCENDING};
        search->SetSortColumns(1, &sort);
        ok = SUCCEEDED(search->SetScope(scope.Get())) &&
             SUCCEEDED(search->SetCondition(condition.Get())) &&
             SUCCEEDED(search->GetIDList(results.Put())) && results;
        fromFactory = ok;
    }
    if (!ok && !profile.empty()) {
        ok = RecentFilesSearchLink(profile, since, results);
    }
    if (ok && !IsBrowsableFolder(results.Get())) {
        ok = !profile.empty() && RecentFilesSearchLink(profile, since, results);
        fromFactory = false;
    }
    // Without Windows Search: Windows' own Recent items folder, the files
    // you opened lately.
    if (!ok) {
        Pidl recent;
        if (SUCCEEDED(SHGetKnownFolderIDList(FOLDERID_Recent, 0, nullptr,
                                             recent.Put())) &&
            IsBrowsableFolder(recent.Get())) {
            results = std::move(recent);
            ok = true;
            fromFactory = false;
        }
    }
    if (!ok) {
        ShowMessage(L"Couldn't show recent files",
                    L"Windows didn't make the list of recent files. Windows "
                    L"Search may be turned off on this PC.",
                    {{kGlyphClose, L"Close"}});
        return;
    }

    KillTimer(pane->hwnd, kFilterTimer);
    if (pane->filter && pane->filterActive) {
        pane->filter->SetText(L"");
        pane->filterActive = false;
    }
    SetSearchTextSilently(pane, L"");
    Pidl origin = (pane->inSearchResults && pane->searchOrigin)
                      ? ClonePidl(pane->searchOrigin.Get())
                      : GetPaneFolder(pane);
    pane->searchOrigin = std::move(origin);
    pane->expectSearchResults = true;
    pane->sortNewestFirst = !fromFactory;
    SetActivePane(pane->index);
    Navigate(pane, results.Get());
    FocusView(pane);
}

// Files you opened recently, newest first, from Windows' Recent items (which
// holds shortcuts to them).
std::vector<std::wstring> RecentlyOpenedFiles(size_t limit) {
    std::vector<std::wstring> files;
    std::wstring folder = KnownFolderPath(FOLDERID_Recent);
    if (folder.empty()) {
        return files;
    }
    std::vector<std::pair<ULONGLONG, std::wstring>> links;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileExW((folder + L"\\*.lnk").c_str(),
                                   FindExInfoBasic, &data, FindExSearchNameMatch,
                                   nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) {
        return files;
    }
    do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            links.push_back({FileTimeValue(data.ftLastWriteTime),
                             folder + L"\\" + data.cFileName});
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    std::sort(links.begin(), links.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });

    std::set<std::wstring> seen;
    for (size_t i = 0; i < links.size() && i < 60 && files.size() < limit; i++) {
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> file;
        WCHAR target[MAX_PATH] = {};
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr,
                                    CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(link.Put()))) ||
            FAILED(link->QueryInterface(IID_PPV_ARGS(file.Put()))) ||
            FAILED(file->Load(links[i].second.c_str(), STGM_READ)) ||
            link->GetPath(target, ARRAYSIZE(target), nullptr, 0) != S_OK ||
            !target[0]) {
            continue;
        }
        std::wstring path = target;
        if (!seen.insert(LowerText(path)).second) {
            continue;
        }
        // Don't wait on network drives, which may be slow or gone.
        bool network = path.rfind(L"\\\\", 0) == 0;
        if (!network && path.size() >= 3 && path[1] == L':') {
            network = GetDriveTypeW(path.substr(0, 3).c_str()) == DRIVE_REMOTE;
        }
        if (!network) {
            DWORD attributes = GetFileAttributesW(path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES ||
                (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
                continue;
            }
        }
        files.push_back(path);
    }
    return files;
}

int FileIconIndex(const std::wstring& path) {
    SHFILEINFOW info = {};
    if (SHGetFileInfoW(path.c_str(), FILE_ATTRIBUTE_NORMAL, &info, sizeof(info),
                       SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX |
                           SHGFI_SMALLICON)) {
        return info.iIcon;
    }
    return -1;
}

// The list under an empty search box. Returns its height.
int RecentSuggestions(Pane* pane) {
    g_suggest.pane = pane;
    g_suggest.rows.clear();
    g_suggest.selected = -1;
    int y = S(6);
    int twoLineHeight = std::max(S(44), 2 * g.textHeight + S(10));
    int oneLineHeight = std::max(S(36), g.textHeight + S(16));

    for (const std::wstring& path : RecentlyOpenedFiles(6)) {
        SuggestRow row;
        row.kind = SuggestRow::RecentFile;
        row.folder = MakeFolderEntry(path, false);
        row.icon = FileIconIndex(path);
        row.top = y;
        row.height = twoLineHeight;
        y += row.height;
        g_suggest.rows.push_back(std::move(row));
    }

    std::wstring current = LowerText(
        PidlName(GetPaneFolder(pane).Get(), SIGDN_FILESYSPATH));
    bool firstFolder = true;
    int folders = 0;
    for (const std::wstring& path : g_recentFolders) {
        if (folders >= 4) {
            break;
        }
        if (LowerText(path) == current) {
            continue;
        }
        if (firstFolder && !g_suggest.rows.empty()) {
            y += S(9);
        }
        SuggestRow row;
        row.kind = SuggestRow::Folder;
        row.folder = MakeFolderEntry(path, false);
        row.lineBefore = firstFolder && !g_suggest.rows.empty();
        firstFolder = false;
        row.top = y;
        row.height = twoLineHeight;
        y += row.height;
        g_suggest.rows.push_back(std::move(row));
        folders++;
    }

    SuggestRow all;
    all.kind = SuggestRow::ShowRecent;
    all.text = L"Show files changed in the past week";
    all.lineBefore = !g_suggest.rows.empty();
    if (all.lineBefore) {
        y += S(9);
    }
    all.top = y;
    all.height = oneLineHeight;
    y += all.height;
    g_suggest.rows.push_back(std::move(all));
    return y + S(6);
}

// Opens the folder a recent file is in, with the file selected.
void ShowRecentFileInPane(Pane* pane, const std::wstring& path) {
    size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring::npos) {
        return;
    }
    std::wstring folder = path.substr(0, slash);
    if (folder.size() == 2) {
        folder += L'\\';  // A drive's top folder: "C:\"
    }
    pane->pendingSelect = {path.substr(slash + 1)};
    pane->pendingSelectFolder = folder;
    pane->pendingSelectUntil = GetTickCount64() + 10000;
    pane->pendingMove = false;
    if (OpenPath(pane, folder.c_str())) {
        FocusView(pane);
    } else {
        pane->pendingSelect.clear();
        MessageBeep(MB_ICONWARNING);
    }
}

////////////////////////////////////////////////////////////////////////////////
// Renaming several items at once
//
// F2 (or Rename on the right-click menu) with several items selected. The
// new names are built from a pattern such as "Trip {n}" or
// "{date} {name}", with an optional find and replace, and shown before
// anything changes. Ctrl+Z in the folder undoes it, as with any rename.

constexpr WCHAR kRenameClass[] = L"DualPaneRename";

enum : int {
    ID_RENAME_PATTERN = 4101,
    ID_RENAME_FIND,
    ID_RENAME_REPLACE,
    ID_RENAME_START,
    ID_RENAME_GO,
    ID_RENAME_CANCEL,
};

struct RenameEntry {
    ComPtr<IShellItem> item;
    std::wstring folder;
    std::wstring name;
    std::wstring base;       // Name without the extension
    std::wstring extension;  // Kept as it is
    ULONGLONG modified = 0;
    std::wstring newName;
    std::wstring problem;
};

struct RenameDialog {
    HWND window = nullptr;
    HWND pattern = nullptr;
    HWND find = nullptr;
    HWND replace = nullptr;
    HWND start = nullptr;
    HWND list = nullptr;
    HWND go = nullptr;
    HWND cancel = nullptr;
    std::vector<RenameEntry> entries;
    std::vector<std::pair<RECT, std::wstring>> labels;
    std::vector<RECT> boxes;
    HFONT headingFont = nullptr;
    std::wstring heading;
    RECT headingRect = {};
    RECT hintRect = {};
    RECT summaryRect = {};
    std::wstring summary;
    bool summaryIsProblem = false;
    int changing = 0;
    int problems = 0;
    bool done = false;
    bool apply = false;
    WCHAR text[1024] = {};
};

std::wstring FormatDateForName(ULONGLONG value) {
    FILETIME utc = {static_cast<DWORD>(value), static_cast<DWORD>(value >> 32)};
    SYSTEMTIME systemTime, localTime;
    if (!value || !FileTimeToSystemTime(&utc, &systemTime) ||
        !SystemTimeToTzSpecificLocalTime(nullptr, &systemTime, &localTime)) {
        return L"";
    }
    WCHAR buffer[32];
    swprintf_s(buffer, L"%04u-%02u-%02u", localTime.wYear, localTime.wMonth,
               localTime.wDay);
    return buffer;
}

// Replaces every `from` in `text`, ignoring case.
std::wstring ReplaceNoCase(const std::wstring& text,
                           const std::wstring& from,
                           const std::wstring& to) {
    if (from.empty()) {
        return text;
    }
    std::wstring lowerText = LowerText(text);
    std::wstring lowerFrom = LowerText(from);
    std::wstring result;
    size_t at = 0;
    for (;;) {
        size_t found = lowerText.find(lowerFrom, at);
        if (found == std::wstring::npos) {
            result += text.substr(at);
            return result;
        }
        result += text.substr(at, found - at) + to;
        at = found + from.size();
    }
}

void UpdateRenamePreview(RenameDialog& dialog) {
    std::wstring pattern = GetWindowString(dialog.pattern);
    std::wstring find = GetWindowString(dialog.find);
    std::wstring replace = GetWindowString(dialog.replace);
    std::wstring startText = GetWindowString(dialog.start);
    int start = startText.empty() ? 1 : _wtoi(startText.c_str());
    int count = static_cast<int>(dialog.entries.size());

    // A plain new name gets a number, as File Explorer does: "Trip (1)".
    std::wstring lowerPattern = LowerText(pattern);
    if (lowerPattern.find(L"{n}") == std::wstring::npos &&
        lowerPattern.find(L"{name}") == std::wstring::npos && count > 1 &&
        !Trimmed(pattern).empty()) {
        pattern = Trimmed(pattern) + L" ({n})";
    }
    int digits = static_cast<int>(
        std::to_wstring(std::max(std::abs(start), std::abs(start + count - 1)))
            .size());

    std::map<std::wstring, int> uses;
    dialog.changing = 0;
    dialog.problems = 0;
    for (int i = 0; i < count; i++) {
        RenameEntry& entry = dialog.entries[i];
        std::wstring number = std::to_wstring(std::abs(start + i));
        number.insert(0, std::max(0, digits - static_cast<int>(number.size())),
                      L'0');
        if (start + i < 0) {
            number.insert(0, 1, L'-');
        }
        std::wstring base = pattern.empty() ? entry.base : pattern;
        base = ReplaceNoCase(base, L"{name}", entry.base);
        base = ReplaceNoCase(base, L"{n}", number);
        base = ReplaceNoCase(base, L"{date}", FormatDateForName(entry.modified));
        base = ReplaceNoCase(base, find, replace);
        // Windows doesn't allow names ending in spaces or dots.
        while (!base.empty() && (base.back() == L' ' || base.back() == L'.')) {
            base.pop_back();
        }
        while (!base.empty() && base.front() == L' ') {
            base.erase(0, 1);
        }
        entry.newName = base + entry.extension;
        entry.problem.clear();
        if (base.empty()) {
            entry.problem = L"The name is empty";
        } else if (entry.newName.find_first_of(L"\\/:*?\"<>|") !=
                   std::wstring::npos) {
            entry.problem = L"Names can't contain \\ / : * ? \" < > |";
        } else if (entry.newName.size() > 250) {
            entry.problem = L"The name is too long";
        }
        uses[LowerText(entry.folder + L"\\" + entry.newName)]++;
        if (entry.newName != entry.name) {
            dialog.changing++;
        }
    }
    for (RenameEntry& entry : dialog.entries) {
        if (!entry.problem.empty() || entry.newName == entry.name) {
            continue;
        }
        if (uses[LowerText(entry.folder + L"\\" + entry.newName)] > 1) {
            entry.problem = L"Same name as another item";
        } else if (_wcsicmp(entry.newName.c_str(), entry.name.c_str()) != 0 &&
                   GetFileAttributesW(
                       (entry.folder + L"\\" + entry.newName).c_str()) !=
                       INVALID_FILE_ATTRIBUTES) {
            entry.problem = L"Something with this name is already there";
        }
    }
    for (const RenameEntry& entry : dialog.entries) {
        if (!entry.problem.empty()) {
            dialog.problems++;
        }
    }

    dialog.summaryIsProblem = dialog.problems > 0;
    if (dialog.problems > 0) {
        dialog.summary = CountText(dialog.problems, L"new name needs",
                                   L"new names need") +
                         L" a change first (shown in red).";
    } else if (dialog.changing == 0) {
        dialog.summary = L"Type a new name above. Nothing changes until you "
                         L"click Rename.";
    } else {
        dialog.summary = CountText(dialog.changing, L"item", L"items") +
                         L" will be renamed. Ctrl+Z in the folder undoes it.";
    }
    EnableWindow(dialog.go, dialog.problems == 0 && dialog.changing > 0);
    ListView_SetItemCountEx(dialog.list, count, LVSICF_NOSCROLL);
    InvalidateRect(dialog.list, nullptr, FALSE);
    InvalidateRect(dialog.window, &dialog.summaryRect, FALSE);
}

LRESULT CALLBACK RenameWndProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                               LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog =
        reinterpret_cast<RenameDialog*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            FillRect(dc, &rc, g.barBrush);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, g.colors.text);
            HGDIOBJ oldFont = SelectObject(dc, dialog->headingFont);
            DrawTextW(dc, dialog->heading.c_str(), -1, &dialog->headingRect,
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
                          DT_NOPREFIX);
            SelectObject(dc, g.textFont);
            for (auto& label : dialog->labels) {
                DrawTextW(dc, label.second.c_str(), -1, &label.first,
                          DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            }
            for (const RECT& box : dialog->boxes) {
                PaintTextBox(dc, box);
            }
            SetTextColor(dc, g.colors.subtle);
            DrawTextW(dc,
                      L"{name} = the current name    {n} = a number    "
                      L"{date} = the date modified. The extension stays.",
                      -1, &dialog->hintRect,
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
                          DT_NOPREFIX);
            SetTextColor(dc, dialog->summaryIsProblem
                                 ? (g.dark ? RGB(255, 153, 164)
                                           : RGB(196, 43, 28))
                                 : g.colors.text);
            DrawTextW(dc, dialog->summary.c_str(), -1, &dialog->summaryRect,
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
                          DT_NOPREFIX);
            SelectObject(dc, oldFont);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, g.colors.text);
            SetBkColor(dc, g.colors.editBackground);
            return reinterpret_cast<LRESULT>(g.editBrush);
        }
        case WM_DRAWITEM:
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        case WM_NOTIFY: {
            auto* header = reinterpret_cast<NMHDR*>(lParam);
            if (header->hwndFrom != dialog->list) {
                break;
            }
            if (header->code == LVN_GETDISPINFOW) {
                auto* info = reinterpret_cast<NMLVDISPINFOW*>(lParam);
                int index = info->item.iItem;
                if (!(info->item.mask & LVIF_TEXT) || index < 0 ||
                    index >= static_cast<int>(dialog->entries.size())) {
                    return 0;
                }
                const RenameEntry& entry = dialog->entries[index];
                std::wstring text;
                if (info->item.iSubItem == 0) {
                    text = entry.name;
                } else {
                    text = entry.newName;
                    if (!entry.problem.empty()) {
                        text += L"   (" + entry.problem + L")";
                    } else if (entry.newName == entry.name) {
                        text += L"   (no change)";
                    }
                }
                lstrcpynW(dialog->text, text.c_str(), ARRAYSIZE(dialog->text));
                info->item.pszText = dialog->text;
                return 0;
            }
            if (header->code == NM_CUSTOMDRAW) {
                auto* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(lParam);
                if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) {
                    return CDRF_NOTIFYITEMDRAW;
                }
                if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                    size_t index = draw->nmcd.dwItemSpec;
                    if (index < dialog->entries.size() &&
                        !dialog->entries[index].problem.empty()) {
                        draw->clrText =
                            g.dark ? RGB(255, 153, 164) : RGB(196, 43, 28);
                    } else if (index < dialog->entries.size() &&
                               dialog->entries[index].newName ==
                                   dialog->entries[index].name) {
                        draw->clrText = g.colors.subtle;
                    } else {
                        draw->clrText = g.colors.text;
                    }
                    return CDRF_DODEFAULT;
                }
            }
            break;
        }
        case WM_COMMAND:
            if (HIWORD(wParam) == EN_CHANGE) {
                UpdateRenamePreview(*dialog);
                return 0;
            }
            if (HIWORD(wParam) == BN_CLICKED) {
                if (LOWORD(wParam) == ID_RENAME_GO) {
                    dialog->apply = true;
                    dialog->done = true;
                } else if (LOWORD(wParam) == ID_RENAME_CANCEL) {
                    dialog->done = true;
                }
                return 0;
            }
            break;
        case WM_CLOSE:
            dialog->done = true;
            return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// Returns false if the selection can't be renamed this way (fewer than two
// items, or items that aren't files on a disk), so F2 does its usual thing.
bool ShowBatchRename(Pane* pane) {
    ComPtr<IShellView> view;
    ComPtr<IShellItemArray> items;
    DWORD count = 0;
    if (!pane || !pane->browser ||
        FAILED(pane->browser->GetCurrentView(IID_PPV_ARGS(view.Put()))) ||
        FAILED(view->GetItemObject(SVGIO_SELECTION | SVGIO_FLAG_VIEWORDER,
                                   IID_PPV_ARGS(items.Put()))) ||
        !items || FAILED(items->GetCount(&count)) || count < 2) {
        return false;
    }

    RenameDialog dialog;
    for (DWORD i = 0; i < count; i++) {
        RenameEntry entry;
        PWSTR path = nullptr;
        if (FAILED(items->GetItemAt(i, entry.item.Put())) ||
            FAILED(entry.item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            return false;
        }
        std::wstring fullPath = path;
        CoTaskMemFree(path);
        size_t slash = fullPath.find_last_of(L'\\');
        if (slash == std::wstring::npos || slash + 1 >= fullPath.size()) {
            return false;  // A drive, not something with a name to change
        }
        entry.folder = fullPath.substr(0, slash);
        entry.name = fullPath.substr(slash + 1);
        SFGAOF attributes = 0;
        entry.item->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM, &attributes);
        bool folder = (attributes & SFGAO_FOLDER) && !(attributes & SFGAO_STREAM);
        PCWSTR extension = PathFindExtensionW(entry.name.c_str());
        if (!folder && *extension && extension != entry.name.c_str()) {
            entry.extension = extension;
        }
        entry.base =
            entry.name.substr(0, entry.name.size() - entry.extension.size());
        WIN32_FILE_ATTRIBUTE_DATA data = {};
        if (GetFileAttributesExW(fullPath.c_str(), GetFileExInfoStandard,
                                 &data)) {
            entry.modified = FileTimeValue(data.ftLastWriteTime);
        }
        dialog.entries.push_back(std::move(entry));
    }

    LOGFONTW headingFont = {};
    GetObjectW(g.textFont, sizeof(headingFont), &headingFont);
    headingFont.lfHeight = headingFont.lfHeight * 4 / 3;
    headingFont.lfWeight = FW_SEMIBOLD;
    dialog.headingFont = CreateFontIndirectW(&headingFont);
    dialog.heading = L"Rename " + CountText(static_cast<int>(count), L"item",
                                            L"items");

    int margin = S(24);
    int width = S(680);
    int inner = width - 2 * margin;
    int labelWidth = S(120);
    int boxHeight = S(34);
    int y = margin;
    dialog.headingRect = {margin, y, width - margin, y + S(32)};
    y += S(44);
    auto addRow = [&](PCWSTR label, int boxWidth) {
        dialog.labels.push_back(
            {{margin, y, margin + labelWidth, y + boxHeight}, label});
        RECT box = {margin + labelWidth, y, margin + labelWidth + boxWidth,
                    y + boxHeight};
        dialog.boxes.push_back(box);
        y += boxHeight + S(10);
        return box;
    };
    RECT patternBox = addRow(L"New name", inner - labelWidth);
    dialog.hintRect = {margin + labelWidth, y - S(8), width - margin,
                       y + S(16)};
    y += S(22);
    RECT findBox = addRow(L"Find", inner - labelWidth);
    RECT replaceBox = addRow(L"Replace with", inner - labelWidth);
    RECT startBox = addRow(L"Numbers from", S(90));
    y += S(4);
    int listTop = y;
    int listHeight = S(220);
    y += listHeight + S(10);
    dialog.summaryRect = {margin, y, width - margin, y + S(24)};
    y += S(36);
    int buttonsTop = y;
    y += boxHeight + margin;

    RECT frame = {0, 0, width, y};
    AdjustWindowRectExForDpi(&frame, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE,
                             WS_EX_DLGMODALFRAME, g.dpi);
    int frameWidth = frame.right - frame.left;
    int frameHeight = frame.bottom - frame.top;
    RECT owner;
    GetWindowRect(g.main, &owner);
    int x = owner.left + (owner.right - owner.left - frameWidth) / 2;
    int top = owner.top + (owner.bottom - owner.top - frameHeight) / 3;
    dialog.window = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kRenameClass,
        L"Rename items", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
        x, std::max(static_cast<int>(owner.top), top), frameWidth, frameHeight,
        g.main, nullptr, g.instance, &dialog);
    if (!dialog.window) {
        DeleteObject(dialog.headingFont);
        return false;
    }
    StyleDialogWindow(dialog.window, false);

    dialog.pattern = CreateTextBox(dialog.window, ID_RENAME_PATTERN,
                                   L"For example: Trip {n}  or  {date} {name}");
    dialog.find = CreateTextBox(dialog.window, ID_RENAME_FIND,
                                L"Text to change in every name (optional)");
    dialog.replace = CreateTextBox(dialog.window, ID_RENAME_REPLACE,
                                   L"What to put in its place");
    dialog.start = CreateTextBox(dialog.window, ID_RENAME_START, nullptr);
    SetWindowTextW(dialog.pattern, L"{name}");
    SetWindowTextW(dialog.start, L"1");
    PlaceTextBox(dialog.pattern, patternBox);
    PlaceTextBox(dialog.find, findBox);
    PlaceTextBox(dialog.replace, replaceBox);
    PlaceTextBox(dialog.start, startBox);

    dialog.list = CreateWindowExW(
        0, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_OWNERDATA |
            LVS_NOSORTHEADER | LVS_SINGLESEL,
        margin, listTop, inner, listHeight, dialog.window, nullptr, g.instance,
        nullptr);
    ListView_SetExtendedListViewStyle(
        dialog.list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SendMessageW(dialog.list, WM_SETFONT, reinterpret_cast<WPARAM>(g.textFont),
                 FALSE);
    StyleList(dialog.list);
    PCWSTR columnNames[] = {L"Current name", L"New name"};
    int columnWidths[] = {inner * 2 / 5, inner - inner * 2 / 5 - S(24)};
    for (int i = 0; i < 2; i++) {
        LVCOLUMNW column = {};
        column.mask = LVCF_TEXT | LVCF_WIDTH;
        column.pszText = const_cast<PWSTR>(columnNames[i]);
        column.cx = columnWidths[i];
        ListView_InsertColumn(dialog.list, i, &column);
    }

    dialog.cancel = CreateButton(dialog.window, ID_RENAME_CANCEL, 0xE711,
                                 L"Cancel", nullptr);
    dialog.go = CreateButton(dialog.window, ID_RENAME_GO, kGlyphRename,
                             L"Rename", nullptr);
    SetPropW(dialog.go, L"primary", reinterpret_cast<HANDLE>(1));
    int cancelWidth = std::max(LabelButtonWidth(dialog.cancel), S(90));
    int goWidth = std::max(LabelButtonWidth(dialog.go), S(90));
    SetWindowPos(dialog.cancel, nullptr, width - margin - cancelWidth,
                 buttonsTop, cancelWidth, boxHeight,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(dialog.go, nullptr, width - margin - cancelWidth - S(8) - goWidth,
                 buttonsTop, goWidth, boxHeight, SWP_NOZORDER | SWP_NOACTIVATE);
    for (HWND button : {dialog.go, dialog.cancel}) {
        SetWindowLongPtrW(button, GWL_STYLE,
                          GetWindowLongPtrW(button, GWL_STYLE) | WS_TABSTOP);
    }
    // Tab order: the boxes, then Rename, then Cancel.
    SetWindowPos(dialog.go, dialog.start, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(dialog.cancel, dialog.go, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    UpdateRenamePreview(dialog);
    EnableWindow(g.main, FALSE);
    ShowWindow(dialog.window, SW_SHOW);
    SetFocus(dialog.pattern);
    SendMessageW(dialog.pattern, EM_SETSEL, 0, -1);

    MSG msg = {};
    bool quit = false;
    while (!dialog.done) {
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {
            quit = true;
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            dialog.done = true;
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            IsChild(dialog.window, msg.hwnd)) {
            if (msg.hwnd == dialog.cancel) {
                dialog.done = true;
            } else if (IsWindowEnabled(dialog.go)) {
                dialog.apply = true;
                dialog.done = true;
            } else {
                MessageBeep(MB_ICONINFORMATION);
            }
            continue;
        }
        if (IsDialogMessageW(dialog.window, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    EnableWindow(g.main, TRUE);
    DestroyWindow(dialog.window);
    DeleteObject(dialog.headingFont);
    SetActiveWindow(g.main);
    if (quit) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        return true;
    }

    if (dialog.apply && dialog.problems == 0) {
        ComPtr<IFileOperation> operation;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr,
                                       CLSCTX_ALL,
                                       IID_PPV_ARGS(operation.Put())))) {
            operation->SetOwnerWindow(g.main);
            operation->SetOperationFlags(FOF_ALLOWUNDO | FOF_NOCONFIRMMKDIR |
                                         kFofxAddUndoRecord);
            int queued = 0;
            std::vector<std::wstring> sources;
            for (const RenameEntry& entry : dialog.entries) {
                if (entry.newName != entry.name &&
                    SUCCEEDED(operation->RenameItem(
                        entry.item.Get(), entry.newName.c_str(), nullptr))) {
                    queued++;
                    sources.push_back(FileSystemPath(entry.item.Get()));
                }
            }
            if (queued > 0) {
                {
                    PreviewPause pause;  // It can't rename a previewed file
                    operation->PerformOperations();
                }
                OfferWhatsUsing(sources, nullptr);
            }
        }
    }
    FocusView(pane);
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// Converting files
//
// Right-click files and choose "Convert to". Pictures are converted with
// Windows' own picture codecs; sound and video with FFmpeg (shipped next to
// DualPane, or downloaded the first time it's needed); Word, Excel and
// PowerPoint files are saved in the new format by the Office apps
// themselves, out of sight. The copies go to the other pane's folder or the
// same folder, and the originals aren't changed. Files are converted one at
// a time on a background thread, with a small panel showing progress.

enum class ConvertKind { Picture, Video, Sound, Word, Excel, PowerPoint, None };

struct ConvertTarget {
    ConvertKind kind;
    PCWSTR extension;  // Without the dot
    PCWSTR label;
};

const ConvertTarget kConvertTargets[] = {
    {ConvertKind::Picture, L"jpg", L"JPG"},
    {ConvertKind::Picture, L"png", L"PNG"},
    {ConvertKind::Picture, L"webp", L"WebP"},
    {ConvertKind::Picture, L"heic", L"HEIC"},
    {ConvertKind::Picture, L"gif", L"GIF"},
    {ConvertKind::Picture, L"bmp", L"BMP"},
    {ConvertKind::Picture, L"tif", L"TIFF"},
    {ConvertKind::Video, L"mp4", L"MP4 video"},
    {ConvertKind::Video, L"mkv", L"MKV video"},
    {ConvertKind::Video, L"webm", L"WebM video"},
    {ConvertKind::Video, L"mov", L"MOV video"},
    {ConvertKind::Video, L"gif", L"GIF animation"},
    {ConvertKind::Video, L"mp3", L"MP3 (sound only)"},
    {ConvertKind::Video, L"m4a", L"M4A (sound only)"},
    {ConvertKind::Video, L"wav", L"WAV (sound only)"},
    {ConvertKind::Sound, L"mp3", L"MP3"},
    {ConvertKind::Sound, L"m4a", L"M4A"},
    {ConvertKind::Sound, L"wav", L"WAV"},
    {ConvertKind::Sound, L"flac", L"FLAC"},
    {ConvertKind::Sound, L"ogg", L"OGG"},
    {ConvertKind::Sound, L"wma", L"WMA"},
    {ConvertKind::Word, L"pdf", L"PDF"},
    {ConvertKind::Word, L"docx", L"Word document (DOCX)"},
    {ConvertKind::Word, L"doc", L"Word 97-2003 (DOC)"},
    {ConvertKind::Word, L"rtf", L"Rich Text (RTF)"},
    {ConvertKind::Word, L"odt", L"OpenDocument (ODT)"},
    {ConvertKind::Word, L"txt", L"Plain text (TXT)"},
    {ConvertKind::Excel, L"pdf", L"PDF"},
    {ConvertKind::Excel, L"xlsx", L"Excel workbook (XLSX)"},
    {ConvertKind::Excel, L"xls", L"Excel 97-2003 (XLS)"},
    {ConvertKind::Excel, L"csv", L"CSV (one sheet)"},
    {ConvertKind::Excel, L"ods", L"OpenDocument (ODS)"},
    {ConvertKind::PowerPoint, L"pdf", L"PDF"},
    {ConvertKind::PowerPoint, L"pptx", L"PowerPoint (PPTX)"},
    {ConvertKind::PowerPoint, L"ppt", L"PowerPoint 97-2003 (PPT)"},
    {ConvertKind::PowerPoint, L"odp", L"OpenDocument (ODP)"},
};

constexpr WCHAR kGlyphConvert = 0xE8AB;
constexpr WCHAR kGlyphVideo = 0xE714;
constexpr WCHAR kGlyphSound = 0xE8D6;
constexpr WCHAR kGlyphDocument = 0xE8A5;

constexpr UINT kConvertChanged = WM_APP + 40;
constexpr UINT kConvertFinished = WM_APP + 41;

const int kPictureSizes[] = {0, 3840, 1920, 1280, 800};  // Longest side
const int kVideoSizes[] = {0, 1080, 720, 480};           // Shorter side
PCWSTR const kQualityNames[] = {L"Best", L"Balanced", L"Smaller files"};

// HEIF's container, which mingw's headers may not have.
const GUID kContainerFormatHeif = {
    0xe1e62521, 0x6787, 0x405b, {0xa3, 0x39, 0x50, 0x07, 0x15, 0xb5, 0x76, 0x3f}};

struct ConvertOptions {
    bool loaded = false;
    bool toOtherPane = true;
    int pictureSize = 0;  // Index into kPictureSizes
    int videoSize = 0;    // Index into kVideoSizes
    int quality = 1;      // Index into kQualityNames
} g_convertOptions;

void LoadConvertOptions() {
    if (g_convertOptions.loaded) {
        return;
    }
    g_convertOptions.loaded = true;
    g_convertOptions.toOtherPane = ReadIniInt(L"ConvertToOtherPane", 1) != 0;
    g_convertOptions.pictureSize =
        std::clamp(ReadIniInt(L"ConvertPictureSize", 0), 0,
                   static_cast<int>(ARRAYSIZE(kPictureSizes)) - 1);
    g_convertOptions.videoSize =
        std::clamp(ReadIniInt(L"ConvertVideoSize", 0), 0,
                   static_cast<int>(ARRAYSIZE(kVideoSizes)) - 1);
    g_convertOptions.quality = std::clamp(ReadIniInt(L"ConvertQuality", 1), 0, 2);
}

void SaveConvertOptions() {
    WriteIniInt(L"ConvertToOtherPane", g_convertOptions.toOtherPane ? 1 : 0);
    WriteIniInt(L"ConvertPictureSize", g_convertOptions.pictureSize);
    WriteIniInt(L"ConvertVideoSize", g_convertOptions.videoSize);
    WriteIniInt(L"ConvertQuality", g_convertOptions.quality);
}

ConvertKind ConvertKindOf(const std::wstring& path) {
    std::wstring ext = LowerText(PathFindExtensionW(path.c_str()));
    static const std::map<std::wstring, ConvertKind> kinds = {
        {L".jpg", ConvertKind::Picture},  {L".jpeg", ConvertKind::Picture},
        {L".jpe", ConvertKind::Picture},  {L".jfif", ConvertKind::Picture},
        {L".png", ConvertKind::Picture},  {L".bmp", ConvertKind::Picture},
        {L".dib", ConvertKind::Picture},  {L".gif", ConvertKind::Picture},
        {L".tif", ConvertKind::Picture},  {L".tiff", ConvertKind::Picture},
        {L".heic", ConvertKind::Picture}, {L".heif", ConvertKind::Picture},
        {L".hif", ConvertKind::Picture},  {L".webp", ConvertKind::Picture},
        {L".avif", ConvertKind::Picture}, {L".jxr", ConvertKind::Picture},
        {L".wdp", ConvertKind::Picture},  {L".ico", ConvertKind::Picture},
        {L".dds", ConvertKind::Picture},  {L".tga", ConvertKind::Picture},
        {L".mp4", ConvertKind::Video},    {L".m4v", ConvertKind::Video},
        {L".mov", ConvertKind::Video},    {L".mkv", ConvertKind::Video},
        {L".webm", ConvertKind::Video},   {L".avi", ConvertKind::Video},
        {L".wmv", ConvertKind::Video},    {L".flv", ConvertKind::Video},
        {L".mpg", ConvertKind::Video},    {L".mpeg", ConvertKind::Video},
        {L".m2v", ConvertKind::Video},    {L".ts", ConvertKind::Video},
        {L".mts", ConvertKind::Video},    {L".m2ts", ConvertKind::Video},
        {L".3gp", ConvertKind::Video},    {L".3g2", ConvertKind::Video},
        {L".ogv", ConvertKind::Video},    {L".vob", ConvertKind::Video},
        {L".asf", ConvertKind::Video},    {L".divx", ConvertKind::Video},
        {L".mp3", ConvertKind::Sound},    {L".m4a", ConvertKind::Sound},
        {L".aac", ConvertKind::Sound},    {L".wav", ConvertKind::Sound},
        {L".flac", ConvertKind::Sound},   {L".ogg", ConvertKind::Sound},
        {L".oga", ConvertKind::Sound},    {L".opus", ConvertKind::Sound},
        {L".wma", ConvertKind::Sound},    {L".aif", ConvertKind::Sound},
        {L".aiff", ConvertKind::Sound},   {L".amr", ConvertKind::Sound},
        {L".ac3", ConvertKind::Sound},    {L".mka", ConvertKind::Sound},
        {L".doc", ConvertKind::Word},     {L".docx", ConvertKind::Word},
        {L".docm", ConvertKind::Word},    {L".dot", ConvertKind::Word},
        {L".dotx", ConvertKind::Word},    {L".rtf", ConvertKind::Word},
        {L".odt", ConvertKind::Word},     {L".wpd", ConvertKind::Word},
        {L".xls", ConvertKind::Excel},    {L".xlsx", ConvertKind::Excel},
        {L".xlsm", ConvertKind::Excel},   {L".xlsb", ConvertKind::Excel},
        {L".csv", ConvertKind::Excel},    {L".ods", ConvertKind::Excel},
        {L".ppt", ConvertKind::PowerPoint},  {L".pptx", ConvertKind::PowerPoint},
        {L".pptm", ConvertKind::PowerPoint}, {L".pps", ConvertKind::PowerPoint},
        {L".ppsx", ConvertKind::PowerPoint}, {L".odp", ConvertKind::PowerPoint},
    };
    auto found = kinds.find(ext);
    return found == kinds.end() ? ConvertKind::None : found->second;
}

PCWSTR OfficeProgId(ConvertKind kind) {
    switch (kind) {
        case ConvertKind::Word:
            return L"Word.Application";
        case ConvertKind::Excel:
            return L"Excel.Application";
        case ConvertKind::PowerPoint:
            return L"PowerPoint.Application";
        default:
            return nullptr;
    }
}

bool IsOfficeKind(ConvertKind kind) {
    return OfficeProgId(kind) != nullptr;
}

// Whether the Office app is installed (asked once).
bool OfficeAppInstalled(ConvertKind kind) {
    static int known[3] = {-1, -1, -1};
    int index = static_cast<int>(kind) - static_cast<int>(ConvertKind::Word);
    if (index < 0 || index > 2) {
        return false;
    }
    if (known[index] < 0) {
        CLSID clsid;
        known[index] = SUCCEEDED(CLSIDFromProgID(OfficeProgId(kind), &clsid));
    }
    return known[index] == 1;
}

// Whether Windows can save HEIC pictures (it needs the HEIF Image
// Extensions from the Microsoft Store).
bool CanSaveHeic() {
    static int known = -1;
    if (known < 0) {
        known = 0;
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICBitmapEncoder> encoder;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                       CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(factory.Put()))) &&
            SUCCEEDED(factory->CreateEncoder(kContainerFormatHeif, nullptr,
                                             encoder.Put()))) {
            known = 1;
        }
    }
    return known == 1;
}

bool IsSoundExtension(const std::wstring& ext) {
    return ext == L"mp3" || ext == L"m4a" || ext == L"wav" || ext == L"flac" ||
           ext == L"ogg" || ext == L"wma";
}

// Where FFmpeg is: next to DualPane, in DualPane's folder in AppData, or
// anywhere on the PATH. Empty if it isn't anywhere.
std::wstring FindFfmpeg() {
    std::wstring exe = ExePath();
    std::wstring folder = exe.substr(0, exe.find_last_of(L'\\'));
    std::vector<std::wstring> places = {
        folder + L"\\ffmpeg.exe",
        folder + L"\\ffmpeg\\ffmpeg.exe",
        folder + L"\\ffmpeg\\bin\\ffmpeg.exe",
    };
    std::wstring appData = KnownFolderPath(FOLDERID_LocalAppData);
    if (!appData.empty()) {
        places.push_back(appData + L"\\DualPane\\ffmpeg.exe");
    }
    for (const std::wstring& place : places) {
        DWORD attributes = GetFileAttributesW(place.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES &&
            !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            return place;
        }
    }
    WCHAR found[MAX_PATH] = {};
    if (SearchPathW(nullptr, L"ffmpeg.exe", nullptr, ARRAYSIZE(found), found,
                    nullptr)) {
        return found;
    }
    return L"";
}

////////////////////////////////////////////////////////////////////////////////
// Getting FFmpeg: DualPane's releases carry ffmpeg.exe as well as
// DualPane.exe, so it comes from the same place, checked the same way.

struct FfmpegDownload {
    std::atomic<bool> cancel{false};
    std::wstring error;
};

void RunFfmpegDownload(FfmpegDownload& download,
                       const std::wstring& target,
                       HWND progressWindow) {
    std::string body;
    if (!HttpGet(kLatestReleaseApi,
                 L"Accept: application/vnd.github+json\r\n"
                 L"X-GitHub-Api-Version: 2022-11-28",
                 4 * 1024 * 1024, 0, &download.cancel, nullptr, body,
                 download.error)) {
        return;
    }
    update::ReleaseInfo release;
    if (!update::ParseLatestRelease(body, release) ||
        release.ffmpegUrl.empty() || release.ffmpegSha256.empty()) {
        download.error = L"DualPane's latest release on GitHub doesn't "
                         L"include FFmpeg.";
        return;
    }
    std::string data;
    if (!HttpGet(Widen(release.ffmpegUrl), L"Accept: application/octet-stream",
                 512 * 1024 * 1024, release.ffmpegSize, &download.cancel,
                 progressWindow, data, download.error)) {
        return;
    }
    if (release.ffmpegSize > 0 &&
        static_cast<int64_t>(data.size()) != release.ffmpegSize) {
        download.error = L"The download was incomplete. Try again.";
        return;
    }
    if (Sha256Hex(data) != release.ffmpegSha256) {
        download.error = L"The downloaded file doesn't match the checksum "
                         L"GitHub lists for it, so DualPane didn't use it.";
        return;
    }
    if (data.size() < 2 || data[0] != 'M' || data[1] != 'Z') {
        download.error = L"The downloaded file isn't a Windows program.";
        return;
    }
    if (download.cancel) {
        return;
    }
    std::wstring partial = target + L".download";
    HANDLE file = CreateFileW(partial.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        download.error = L"DualPane couldn't save FFmpeg.";
        return;
    }
    DWORD written = 0;
    bool ok = WriteFile(file, data.data(), static_cast<DWORD>(data.size()),
                        &written, nullptr) &&
              written == data.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok || !MoveFileExW(partial.c_str(), target.c_str(),
                            MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(partial.c_str());
        download.error = L"DualPane couldn't save FFmpeg. Is the drive full?";
    }
}

// Offers to download FFmpeg. Returns its path, or empty if it wasn't got.
std::wstring GetFfmpeg() {
    std::wstring found = FindFfmpeg();
    if (!found.empty()) {
        return found;
    }
    if (ShowMessage(L"Get FFmpeg for sound and video",
                    L"DualPane converts sound and video with FFmpeg, a free "
                    L"converter that handles almost every format, WebM "
                    L"included. It isn't next to DualPane yet. Download it "
                    L"from DualPane's page on GitHub? It's a large download "
                    L"(over 100 MB), saved next to DualPane, and only needed "
                    L"once.",
                    {{kGlyphDownload, L"Download FFmpeg"},
                     {kGlyphClose, L"Not now"}}) != 0) {
        return L"";
    }
    std::wstring exe = ExePath();
    std::wstring target =
        exe.substr(0, exe.find_last_of(L'\\')) + L"\\ffmpeg.exe";
    if (!CanWriteFile(target + L".download")) {
        std::wstring appData = KnownFolderPath(FOLDERID_LocalAppData);
        if (appData.empty()) {
            return L"";
        }
        CreateDirectoryW((appData + L"\\DualPane").c_str(), nullptr);
        target = appData + L"\\DualPane\\ffmpeg.exe";
    }

    auto download = std::make_shared<FfmpegDownload>();
    MessageDialog progress;
    progress.heading = L"Downloading FFmpeg";
    progress.progressBody = L"Downloading from GitHub and checking it...";
    progress.body = progress.progressBody;
    progress.buttons = {{kGlyphClose, L"Cancel"}};
    progress.start = [download, target](HWND window) {
        std::thread([download, target, window]() {
            RunFfmpegDownload(*download, target, window);
            PostMessageW(window, kDialogFinish, kDialogFinished, 0);
        }).detach();
    };
    if (ShowMessageDialog(progress) != kDialogFinished) {
        download->cancel = true;
        return L"";
    }
    if (!download->error.empty()) {
        ShowMessage(L"FFmpeg wasn't downloaded", download->error,
                    {{kGlyphClose, L"Close"}});
        return L"";
    }
    return FindFfmpeg();
}

////////////////////////////////////////////////////////////////////////////////
// The work list, shared by the window and the converting thread.

struct TrimWork {
    trim::Edit edit;
    trim::Info info;
    double rate = 0;  // The original's bits per second
};

struct ConvertJob {
    ConvertKind kind = ConvertKind::None;
    std::wstring input;
    std::wstring extension;  // Of the new file, without the dot
    std::wstring folder;     // Where the new file goes
    std::wstring ffmpeg;
    ConvertOptions options;
    std::wstring suffix;                   // Added to the name
    std::shared_ptr<const TrimWork> trim;  // Set to trim a video or shrink it
    std::shared_ptr<const join::Plan> join;  // Set to join videos
    int resize = 0;  // Set to make a picture smaller: its new longest side
};

struct ConvertState {
    std::mutex mutex;
    std::deque<ConvertJob> jobs;
    bool running = false;
    std::atomic<bool> cancel{false};
    HANDLE process = nullptr;  // FFmpeg, while it runs
    // What the panel shows.
    int total = 0;
    int done = 0;
    int percent = -1;
    int64_t position = -1;   // How far into the current file FFmpeg is (µs)
    int64_t duration = -1;   // Its length (µs), if known
    ULONGLONG batchStart = 0;  // GetTickCount64 when the work list started
    std::wstring current;
    PCWSTR doing = L"";  // The panel's title
    std::vector<std::wstring> failures;
    std::vector<std::wstring> outputs;
    bool cancelled = false;
} g_convert;

HWND g_convertPanel = nullptr;
HWND g_convertCancel = nullptr;
constexpr WCHAR kConvertPanelClass[] = L"DualPaneConvert";

void PostConvertChanged() {
    if (g.main) {
        PostMessageW(g.main, kConvertChanged, 0, 0);
    }
}

// The new file's name: the old name with the new extension, and (2), (3)...
// if that's taken.
std::wstring ConvertOutputPath(const std::wstring& input,
                               const std::wstring& folder,
                               const std::wstring& extension,
                               const std::wstring& suffix) {
    std::wstring name = input.substr(input.find_last_of(L'\\') + 1);
    size_t dot = name.find_last_of(L'.');
    std::wstring base = dot == std::wstring::npos ? name : name.substr(0, dot);
    base += suffix;
    std::wstring prefix = folder;
    if (prefix.empty() || prefix.back() != L'\\') {
        prefix += L'\\';
    }
    std::wstring path = prefix + base + L"." + extension;
    for (int n = 2; GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
         n++) {
        path = prefix + base + L" (" + std::to_wstring(n) + L")." + extension;
    }
    return path;
}

////////////////////////////////////////////////////////////////////////////////
// Pictures, with Windows' picture codecs (WIC)

const GUID* PictureContainer(const std::wstring& extension) {
    if (extension == L"jpg") return &GUID_ContainerFormatJpeg;
    if (extension == L"png") return &GUID_ContainerFormatPng;
    if (extension == L"gif") return &GUID_ContainerFormatGif;
    if (extension == L"bmp") return &GUID_ContainerFormatBmp;
    if (extension == L"tif") return &GUID_ContainerFormatTiff;
    if (extension == L"heic") return &kContainerFormatHeif;
    return nullptr;
}

enum class PictureResult { Done, CantRead, Failed };

// Which way is up, as noted in the picture: 1 if it's as it should be.
int PictureOrientation(IWICBitmapFrameDecode* frame) {
    int orientation = 1;
    ComPtr<IWICMetadataQueryReader> metadata;
    if (SUCCEEDED(frame->GetMetadataQueryReader(metadata.Put()))) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(metadata->GetMetadataByName(L"System.Photo.Orientation",
                                                  &value)) &&
            value.vt == VT_UI2) {
            orientation = value.uiVal;
        }
        PropVariantClear(&value);
    }
    return orientation;
}

// Turns a picture with this orientation the right way up.
void TurnUpright(IWICImagingFactory* factory,
                 int orientation,
                 ComPtr<IWICBitmap>& bitmap) {
    WICBitmapTransformOptions transform = WICBitmapTransformRotate0;
    switch (orientation) {
        case 2: transform = WICBitmapTransformFlipHorizontal; break;
        case 3: transform = WICBitmapTransformRotate180; break;
        case 4: transform = WICBitmapTransformFlipVertical; break;
        case 5:
            transform = static_cast<WICBitmapTransformOptions>(
                WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
            break;
        case 6: transform = WICBitmapTransformRotate90; break;
        case 7:
            transform = static_cast<WICBitmapTransformOptions>(
                WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
            break;
        case 8: transform = WICBitmapTransformRotate270; break;
    }
    if (transform != WICBitmapTransformRotate0) {
        ComPtr<IWICBitmapFlipRotator> rotator;
        ComPtr<IWICBitmap> turned;
        if (SUCCEEDED(factory->CreateBitmapFlipRotator(rotator.Put())) &&
            SUCCEEDED(rotator->Initialize(bitmap.Get(), transform)) &&
            SUCCEEDED(factory->CreateBitmapFromSource(
                rotator.Get(), WICBitmapCacheOnLoad, turned.Put()))) {
            bitmap = std::move(turned);
        }
    }
}

// When a photo was taken, as its camera wrote it ("2024:05:01 12:30:00"), or
// empty.
std::wstring PictureTaken(IWICBitmapFrameDecode* frame) {
    std::wstring taken;
    ComPtr<IWICMetadataQueryReader> metadata;
    if (SUCCEEDED(frame->GetMetadataQueryReader(metadata.Put()))) {
        for (PCWSTR name : {L"/app1/ifd/exif/{ushort=36867}",
                            L"/ifd/exif/{ushort=36867}"}) {
            PROPVARIANT value;
            PropVariantInit(&value);
            if (taken.empty() &&
                SUCCEEDED(metadata->GetMetadataByName(name, &value)) &&
                value.vt == VT_LPSTR && value.pszVal) {
                taken = Widen(value.pszVal);
            }
            PropVariantClear(&value);
        }
    }
    return taken;
}

// The longest side in pixels, or a lot if Windows can't read it.
int PictureSide(IWICImagingFactory* factory, const std::wstring& path) {
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width = 0, height = 0;
    if (FAILED(factory->CreateDecoderFromFilename(
            path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
            decoder.Put())) ||
        FAILED(decoder->GetFrame(0, frame.Put())) ||
        FAILED(frame->GetSize(&width, &height))) {
        return INT_MAX;
    }
    return static_cast<int>(std::max(width, height));
}

// Reads the first frame, turned the right way up (phones save pictures
// sideways with a note saying which way is up) and made smaller if asked.
// Pixels are 32-bit BGRA.
PictureResult ReadPicture(IWICImagingFactory* factory,
                          const std::wstring& input,
                          int maxSide,
                          ComPtr<IWICBitmap>& result,
                          std::wstring* taken = nullptr) {
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(factory->CreateDecoderFromFilename(
            input.c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, decoder.Put())) ||
        FAILED(decoder->GetFrame(0, frame.Put()))) {
        return PictureResult::CantRead;
    }
    int orientation = PictureOrientation(frame.Get());
    if (taken) {
        *taken = PictureTaken(frame.Get());
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(converter.Put())) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom))) {
        return PictureResult::CantRead;
    }
    ComPtr<IWICBitmapSource> source;
    converter->QueryInterface(IID_PPV_ARGS(source.Put()));

    UINT width = 0, height = 0;
    source->GetSize(&width, &height);
    if (!width || !height) {
        return PictureResult::CantRead;
    }
    UINT longest = std::max(width, height);
    if (maxSide > 0 && longest > static_cast<UINT>(maxSide)) {
        UINT newWidth = std::max<UINT>(1, static_cast<UINT>(
            static_cast<double>(width) * maxSide / longest + 0.5));
        UINT newHeight = std::max<UINT>(1, static_cast<UINT>(
            static_cast<double>(height) * maxSide / longest + 0.5));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(factory->CreateBitmapScaler(scaler.Put())) &&
            SUCCEEDED(scaler->Initialize(source.Get(), newWidth, newHeight,
                                         WICBitmapInterpolationModeFant))) {
            source.Reset();
            scaler->QueryInterface(IID_PPV_ARGS(source.Put()));
        }
    }

    ComPtr<IWICBitmap> bitmap;
    if (FAILED(factory->CreateBitmapFromSource(source.Get(), WICBitmapCacheOnLoad,
                                               bitmap.Put()))) {
        return PictureResult::Failed;
    }
    TurnUpright(factory, orientation, bitmap);
    result = std::move(bitmap);
    return PictureResult::Done;
}

PictureResult WritePicture(IWICImagingFactory* factory,
                           IWICBitmap* bitmap,
                           const std::wstring& output,
                           const std::wstring& extension,
                           int quality,
                           std::wstring& error,
                           const std::wstring& taken = L"") {
    const GUID* container = PictureContainer(extension);
    if (!container) {
        error = L"DualPane can't save this kind of picture.";
        return PictureResult::Failed;
    }
    UINT width = 0, height = 0;
    bitmap->GetSize(&width, &height);
    bool keepsTransparency =
        extension == L"png" || extension == L"tif" || extension == L"gif";

    // Formats without transparency get a white background, as in Paint.
    ComPtr<IWICBitmapSource> source;
    ComPtr<IWICPalette> palette;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (!keepsTransparency) {
        WICRect all = {0, 0, static_cast<INT>(width), static_cast<INT>(height)};
        ComPtr<IWICBitmapLock> lock;
        if (SUCCEEDED(bitmap->Lock(&all, WICBitmapLockWrite, lock.Put()))) {
            UINT size = 0, stride = 0;
            BYTE* pixels = nullptr;
            lock->GetStride(&stride);
            if (SUCCEEDED(lock->GetDataPointer(&size, &pixels)) && pixels) {
                for (UINT y = 0; y < height; y++) {
                    BYTE* p = pixels + static_cast<size_t>(y) * stride;
                    for (UINT x = 0; x < width; x++, p += 4) {
                        UINT a = p[3];
                        if (a != 255) {
                            for (int c = 0; c < 3; c++) {
                                p[c] = static_cast<BYTE>(
                                    (p[c] * a + 255 * (255 - a) + 127) / 255);
                            }
                            p[3] = 255;
                        }
                    }
                }
            }
        }
        lock.Reset();
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(factory->CreateFormatConverter(converter.Put())) ||
            FAILED(converter->Initialize(bitmap, GUID_WICPixelFormat24bppBGR,
                                         WICBitmapDitherTypeNone, nullptr, 0,
                                         WICBitmapPaletteTypeCustom))) {
            error = L"Windows couldn't prepare the picture.";
            return PictureResult::Failed;
        }
        converter->QueryInterface(IID_PPV_ARGS(source.Put()));
        format = GUID_WICPixelFormat24bppBGR;
    } else if (extension == L"gif") {
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(factory->CreatePalette(palette.Put())) ||
            FAILED(palette->InitializeFromBitmap(bitmap, 256, TRUE)) ||
            FAILED(factory->CreateFormatConverter(converter.Put())) ||
            FAILED(converter->Initialize(
                bitmap, GUID_WICPixelFormat8bppIndexed,
                WICBitmapDitherTypeErrorDiffusion, palette.Get(), 0,
                WICBitmapPaletteTypeCustom))) {
            error = L"Windows couldn't prepare the picture.";
            return PictureResult::Failed;
        }
        converter->QueryInterface(IID_PPV_ARGS(source.Put()));
        format = GUID_WICPixelFormat8bppIndexed;
    } else {
        bitmap->QueryInterface(IID_PPV_ARGS(source.Put()));
    }

    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(*container, nullptr, encoder.Put()))) {
        error = extension == L"heic"
                    ? L"Windows can't save HEIC pictures yet. Install \"HEIF "
                      L"Image Extensions\" from the Microsoft Store."
                    : L"Windows can't save this kind of picture.";
        return PictureResult::Failed;
    }
    bool ok = false;
    {
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> properties;
        if (SUCCEEDED(factory->CreateStream(stream.Put())) &&
            SUCCEEDED(stream->InitializeFromFilename(output.c_str(),
                                                     GENERIC_WRITE)) &&
            SUCCEEDED(encoder->Initialize(stream.Get(),
                                          WICBitmapEncoderNoCache)) &&
            SUCCEEDED(encoder->CreateNewFrame(frame.Put(), properties.Put()))) {
            if (properties && (extension == L"jpg" || extension == L"heic")) {
                const float kQualities[] = {0.95f, 0.88f, 0.75f};
                PROPBAG2 option = {};
                option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
                VARIANT value;
                VariantInit(&value);
                value.vt = VT_R4;
                value.fltVal = kQualities[std::clamp(quality, 0, 2)];
                properties->Write(1, &option, &value);
            }
            WICPixelFormatGUID wanted = format;
            ok = SUCCEEDED(frame->Initialize(properties.Get())) &&
                 SUCCEEDED(frame->SetSize(width, height)) &&
                 SUCCEEDED(frame->SetPixelFormat(&wanted));
            if (ok && palette) {
                frame->SetPalette(palette.Get());
            }
            ComPtr<IWICMetadataQueryWriter> metadata;
            if (ok && !taken.empty() && extension == L"jpg" &&
                SUCCEEDED(frame->GetMetadataQueryWriter(metadata.Put()))) {
                std::string text = Narrow(taken);
                PROPVARIANT value;
                PropVariantInit(&value);
                value.vt = VT_LPSTR;
                value.pszVal = text.data();
                metadata->SetMetadataByName(L"/app1/ifd/exif/{ushort=36867}",
                                            &value);
            }
            ok = ok && SUCCEEDED(frame->SetResolution(96, 96)) &&
                 SUCCEEDED(frame->WriteSource(source.Get(), nullptr)) &&
                 SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
        }
    }
    if (!ok) {
        DeleteFileW(output.c_str());
        error = L"Windows couldn't save the picture.";
        return PictureResult::Failed;
    }
    return PictureResult::Done;
}

////////////////////////////////////////////////////////////////////////////////
// Sound and video, with FFmpeg

HANDLE ConvertJobObject() {
    // FFmpeg stops if DualPane closes.
    static HANDLE job = []() {
        HANDLE created = CreateJobObjectW(nullptr, nullptr);
        if (created) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
            limits.BasicLimitInformation.LimitFlags =
                JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(created, JobObjectExtendedLimitInformation,
                                    &limits, sizeof(limits));
        }
        return created;
    }();
    return job;
}

std::wstring QuoteArgument(const std::wstring& argument) {
    if (!argument.empty() &&
        argument.find_first_of(L" \t\"") == std::wstring::npos) {
        return argument;
    }
    std::wstring quoted = L"\"";
    size_t backslashes = 0;
    for (WCHAR c : argument) {
        if (c == L'\\') {
            backslashes++;
            continue;
        }
        if (c == L'"') {
            quoted.append(backslashes * 2 + 1, L'\\');
        } else {
            quoted.append(backslashes, L'\\');
        }
        backslashes = 0;
        quoted += c;
    }
    quoted.append(backslashes * 2, L'\\');
    quoted += L'"';
    return quoted;
}

// "00:01:02.50" in microseconds, or -1.
int64_t ParseClock(const std::string& text) {
    int hours = 0, minutes = 0;
    double seconds = 0;
    if (sscanf(text.c_str(), "%d:%d:%lf", &hours, &minutes, &seconds) != 3) {
        return -1;
    }
    return static_cast<int64_t>(
        ((hours * 60.0 + minutes) * 60.0 + seconds) * 1000000.0);
}

// Programs started at the same time would get each other's pipes too, and keep
// them open. So they're started one at a time.
std::mutex g_startMutex;

// Runs FFmpeg for its answer, apart from the work list.
class ToolRun {
   public:
    // `output` gets what it writes, with its messages if `messages` is set.
    // `more` is called with each new piece. False if it failed.
    bool Run(const std::wstring& program,
             const std::vector<std::wstring>& arguments,
             bool messages,
             std::string& output,
             const std::function<void(const std::string&)>& more = {}) {
        std::wstring commandLine = QuoteArgument(program);
        for (const std::wstring& argument : arguments) {
            commandLine += L" " + QuoteArgument(argument);
        }
        std::vector<WCHAR> buffer(commandLine.begin(), commandLine.end());
        buffer.push_back(0);
        HANDLE readEnd = nullptr;
        PROCESS_INFORMATION info = {};
        {
            std::lock_guard<std::mutex> start(g_startMutex);
            SECURITY_ATTRIBUTES inherit = {sizeof(inherit), nullptr, TRUE};
            HANDLE writeEnd = nullptr;
            if (!CreatePipe(&readEnd, &writeEnd, &inherit, 1024 * 1024)) {
                return false;
            }
            SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
            HANDLE nowhere = CreateFileW(L"NUL", GENERIC_WRITE,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE,
                                         &inherit, OPEN_EXISTING, 0, nullptr);
            STARTUPINFOW startup = {sizeof(startup)};
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdOutput = writeEnd;
            startup.hStdError = messages ? writeEnd : nowhere;
            BOOL started = CreateProcessW(
                nullptr, buffer.data(), nullptr, nullptr, TRUE,
                CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &startup,
                &info);
            CloseHandle(writeEnd);
            if (nowhere != INVALID_HANDLE_VALUE) {
                CloseHandle(nowhere);
            }
            if (!started) {
                CloseHandle(readEnd);
                return false;
            }
        }
        if (HANDLE job = ConvertJobObject()) {
            AssignProcessToJobObject(job, info.hProcess);
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            process_ = info.hProcess;
            if (stopped_) {
                TerminateProcess(process_, 1);
            }
        }
        ResumeThread(info.hThread);
        CloseHandle(info.hThread);
        std::vector<char> chunk(64 * 1024);
        DWORD read = 0;
        while (ReadFile(readEnd, chunk.data(), static_cast<DWORD>(chunk.size()),
                        &read, nullptr) &&
               read) {
            output.append(chunk.data(), read);
            if (more) {
                more(std::string(chunk.data(), read));
            }
        }
        CloseHandle(readEnd);
        WaitForSingleObject(info.hProcess, INFINITE);
        DWORD exitCode = 1;
        GetExitCodeProcess(info.hProcess, &exitCode);
        std::lock_guard<std::mutex> lock(mutex_);
        process_ = nullptr;
        CloseHandle(info.hProcess);
        return exitCode == 0 && !stopped_;
    }

    // For good
    void Stop() {
        std::lock_guard<std::mutex> lock(mutex_);
        stopped_ = true;
        if (process_) {
            TerminateProcess(process_, 1);
        }
    }

   private:
    std::mutex mutex_;
    HANDLE process_ = nullptr;
    bool stopped_ = false;
};

// Where a cut at this time can start without saving the video again: a bit
// earlier, usually. -1 if FFmpeg can't tell.
double FindKeyTime(ToolRun& tool,
                   const std::wstring& ffmpeg,
                   const std::wstring& video,
                   double at) {
    std::string output;
    return tool.Run(ffmpeg, trim::KeyArguments(video, at), false, output)
               ? trim::ReadKeyTime(output, at)
               : -1;
}

// Runs FFmpeg and follows its progress. Returns an error, or empty.
// duration is the file's length if already known; report says whether to
// show progress in the panel. lastTime gets how far FFmpeg got, and
// foundDuration the length FFmpeg reported. If this is one of several steps,
// from and share say which part of the progress it is.
std::wstring RunFfmpeg(const std::wstring& ffmpeg,
                       const std::vector<std::wstring>& arguments,
                       int64_t duration = -1,
                       bool report = true,
                       int64_t* lastTime = nullptr,
                       int64_t* foundDuration = nullptr,
                       double from = 0,
                       double share = 1) {
    std::wstring commandLine = QuoteArgument(ffmpeg);
    for (const std::wstring& argument : arguments) {
        commandLine += L" " + QuoteArgument(argument);
    }
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), nullptr, TRUE};
    HANDLE readEnd = nullptr, writeEnd = nullptr;
    std::unique_lock<std::mutex> start(g_startMutex);
    if (!CreatePipe(&readEnd, &writeEnd, &inherit, 0)) {
        return L"DualPane couldn't start FFmpeg.";
    }
    SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup = {sizeof(startup)};
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = writeEnd;
    startup.hStdError = writeEnd;
    PROCESS_INFORMATION info = {};
    std::vector<WCHAR> buffer(commandLine.begin(), commandLine.end());
    buffer.push_back(0);
    BOOL started = CreateProcessW(
        nullptr, buffer.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS,
        nullptr, nullptr, &startup, &info);
    CloseHandle(writeEnd);
    start.unlock();
    if (!started) {
        CloseHandle(readEnd);
        return L"DualPane couldn't start FFmpeg (" + ffmpeg + L").";
    }
    if (HANDLE job = ConvertJobObject()) {
        AssignProcessToJobObject(job, info.hProcess);
    }
    {
        std::lock_guard<std::mutex> lock(g_convert.mutex);
        g_convert.process = info.hProcess;
        if (g_convert.cancel) {
            TerminateProcess(info.hProcess, 1);
        }
    }
    ResumeThread(info.hThread);
    CloseHandle(info.hThread);

    int lastPercent = -1;
    bool durationKnown = duration > 0;
    std::string pending;
    std::deque<std::string> messages;  // FFmpeg's last few words, for errors
    char chunk[4096];
    DWORD read = 0;
    while (ReadFile(readEnd, chunk, sizeof(chunk), &read, nullptr) && read) {
        pending.append(chunk, read);
        size_t end;
        while ((end = pending.find_first_of("\r\n")) != std::string::npos) {
            std::string line = pending.substr(0, end);
            pending.erase(0, end + 1);
            size_t start = line.find_first_not_of(' ');
            if (start == std::string::npos) {
                continue;
            }
            line.erase(0, start);
            if (line.rfind("Duration: ", 0) == 0) {
                int64_t found = ParseClock(line.substr(10));
                if (foundDuration && *foundDuration <= 0) {
                    *foundDuration = found;
                }
                if (!durationKnown && found > 0) {
                    duration = found;
                    durationKnown = true;
                }
            } else if (line.rfind("out_time_us=", 0) == 0 ||
                       line.rfind("out_time_ms=", 0) == 0) {
                long long done = atoll(line.c_str() + 12);
                if (done >= 0 && lastTime) {
                    *lastTime = done;
                }
                if (done >= 0 && report) {
                    if (duration > 0) {
                        done = static_cast<long long>(
                            from * duration +
                            share * std::min<long long>(done, duration));
                    }
                    int percent = duration > 0
                                      ? static_cast<int>(std::min<long long>(
                                            99, done * 100 / duration))
                                      : -1;
                    {
                        std::lock_guard<std::mutex> lock(g_convert.mutex);
                        g_convert.percent = percent;
                        g_convert.position = done;
                        g_convert.duration = duration > 0 ? duration : -1;
                    }
                    if (percent != lastPercent || duration <= 0) {
                        lastPercent = percent;
                        PostConvertChanged();
                    }
                }
            } else if (line.find('=') == std::string::npos ||
                       line.find(' ') < line.find('=')) {
                messages.push_back(line);
                if (messages.size() > 3) {
                    messages.pop_front();
                }
            }
        }
    }
    CloseHandle(readEnd);
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(info.hProcess, &exitCode);
    {
        std::lock_guard<std::mutex> lock(g_convert.mutex);
        g_convert.process = nullptr;
    }
    CloseHandle(info.hProcess);
    if (g_convert.cancel) {
        return L"Cancelled.";
    }
    if (exitCode != 0) {
        // The last thing FFmpeg said, other than that it failed.
        std::wstring detail;
        for (auto it = messages.rbegin(); it != messages.rend(); ++it) {
            if (it->rfind("Conversion failed", 0) != 0) {
                detail = Widen(*it);
                break;
            }
        }
        return detail.empty() ? L"FFmpeg couldn't convert it."
                              : L"FFmpeg couldn't convert it: " + detail;
    }
    return L"";
}

// The length of a sound or video file, in µs, or -1. Some files (screen
// recordings saved as WebM, for one) don't say how long they are; then
// FFmpeg reads the whole file quickly, without converting, to find out.
int64_t MediaDuration(const std::wstring& ffmpeg, const std::wstring& input) {
    int64_t duration = -1;
    RunFfmpeg(ffmpeg, {L"-hide_banner", L"-nostdin", L"-i", input}, -1, false,
              nullptr, &duration);
    if (duration > 0 || g_convert.cancel) {
        return duration;
    }
    int64_t end = -1;
    RunFfmpeg(ffmpeg,
              {L"-hide_banner", L"-nostdin", L"-i", input, L"-map", L"0",
               L"-c", L"copy", L"-f", L"null", L"-progress", L"pipe:1",
               L"-nostats", L"-"},
              -1, false, &end);
    return end > 0 ? end : -1;
}

// Saves part of a video, or a smaller copy. Returns an error, or empty.
// Writes a small file for FFmpeg.
bool WriteTextFile(const std::wstring& path, const std::wstring& content) {
    std::string text = Narrow(content);
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    bool ok = WriteFile(file, text.data(), static_cast<DWORD>(text.size()),
                        &written, nullptr) &&
              written == text.size();
    CloseHandle(file);
    return ok;
}

// Saves the pieces that are kept without changing them, and joins them.
std::wstring CutOutQuickly(const ConvertJob& job,
                           const trim::Edit& edit,
                           const std::wstring& output) {
    const trim::Info& info = job.trim->info;
    ToolRun tool;
    std::vector<double> keys;
    for (const trim::Range& piece : edit.Pieces()) {
        keys.push_back(piece.from > 0 ? FindKeyTime(tool, job.ffmpeg, job.input,
                                                    piece.from)
                                      : 0);
        if (g_convert.cancel) {
            return L"Cancelled.";
        }
    }
    std::vector<trim::Range> pieces = trim::QuickPieces(edit, keys);
    if (pieces.empty()) {
        return L"It can't be cut there in the same quality. Choose Exact cut.";
    }

    WCHAR folder[MAX_PATH] = {};
    GetTempPathW(ARRAYSIZE(folder), folder);
    std::wstring base = std::wstring(folder) + L"DualPane-" +
                        std::to_wstring(GetCurrentProcessId()) + L"-cut";
    std::wstring list = base + L".txt";
    std::wstring extension = L"." + trim::Extension(job.input);
    std::vector<std::wstring> parts;
    join::Plan plan;
    plan.sound = edit.sound;
    join::Clip clip;
    clip.path = job.input;  // Which has the date and such
    clip.info = info;
    clip.info.rotation =
        std::fmod(info.rotation + 720 - 90 * edit.turn.quarters, 360);
    double seconds = 0.001;
    for (const trim::Range& piece : pieces) {
        seconds += piece.Seconds();
    }
    int64_t length = static_cast<int64_t>(seconds * 1e6);
    double done = 0;
    std::wstring error;
    for (const trim::Range& range : pieces) {
        trim::Edit piece = edit;
        piece.cuts.clear();
        piece.start = range.from;
        piece.end = range.to;
        if (range.from > 0) {
            // Check that it starts there, as some formats go back further.
            double again = FindKeyTime(tool, job.ffmpeg, job.input,
                                       range.from + trim::Edit::kNudge);
            if (std::fabs(again - range.from) > 0.02) {
                piece.nudge = trim::Edit::kLargeNudge;
            }
        }
        parts.push_back(base + std::to_wstring(parts.size() + 1) + extension);
        plan.clips.push_back(clip);
        error = RunFfmpeg(job.ffmpeg,
                          trim::Arguments(job.input, parts.back(), piece, info),
                          length, true, nullptr, nullptr, done / seconds * 0.5,
                          0.5);
        done += range.Seconds();
        if (!error.empty()) {
            break;
        }
    }
    if (error.empty() && !WriteTextFile(list, join::ListText(parts))) {
        error = L"There's no room for temporary files.";
    }
    if (error.empty()) {
        error = RunFfmpeg(job.ffmpeg, join::JoinArguments(plan, list, output),
                          length, true, nullptr, nullptr, 0.5, 0.5);
    }
    for (const std::wstring& part : parts) {
        DeleteFileW(part.c_str());
    }
    DeleteFileW(list.c_str());
    return error;
}

std::wstring TrimVideo(const ConvertJob& job, const std::wstring& output) {
    trim::Edit edit = trim::Simpler(job.trim->edit);
    const trim::Info& info = job.trim->info;
    if (edit.mode == trim::Mode::Copy && !edit.cuts.empty()) {
        return CutOutQuickly(job, edit, output);
    }
    if (edit.mode == trim::Mode::Copy && edit.start > 0) {
        ToolRun tool;
        double key = FindKeyTime(tool, job.ffmpeg, job.input, edit.start);
        if (key < 0 || key >= edit.end) {
            return L"It can't be cut there in the same quality. Choose Exact "
                   L"cut.";
        }
        if (key < 0.05 && edit.end > info.seconds - 0.05 &&
            (edit.sound || !info.sound) && !edit.ChangesPicture() &&
            !edit.ChangesSound()) {
            return L"A quick cut can't start there: nothing would be cut off. "
                   L"Choose Exact cut.";
        }
        edit.start = key;
        // Check that it starts there, as some formats go back further.
        double again = FindKeyTime(tool, job.ffmpeg, job.input,
                                   key + trim::Edit::kNudge);
        if (key > 0 && std::fabs(again - key) > 0.02) {
            edit.nudge = trim::Edit::kLargeNudge;
        }
    }
    int64_t length = static_cast<int64_t>(edit.SavedSeconds() * 1e6);
    if (edit.mode != trim::Mode::Fit) {
        return RunFfmpeg(job.ffmpeg,
                         trim::Arguments(job.input, output, edit, info),
                         length);
    }

    WCHAR folder[MAX_PATH] = {};
    GetTempPathW(ARRAYSIZE(folder), folder);
    std::wstring log = std::wstring(folder) + L"DualPane-" +
                       std::to_wstring(GetCurrentProcessId()) + L"-passes";
    std::wstring error;
    bool fits = false;
    for (double smaller : {1.0, 0.88, 0.7}) {
        trim::Plan plan = trim::PlanFit(edit, info, job.trim->rate, smaller);
        error = RunFfmpeg(
            job.ffmpeg,
            trim::Arguments(job.input, output, edit, info, 1, plan, log),
            length, true, nullptr, nullptr, 0, 0.4);
        if (error.empty()) {
            error = RunFfmpeg(
                job.ffmpeg,
                trim::Arguments(job.input, output, edit, info, 2, plan, log),
                length, true, nullptr, nullptr, 0.4, 0.6);
        }
        WIN32_FILE_ATTRIBUTE_DATA data = {};
        fits = error.empty() &&
               GetFileAttributesExW(output.c_str(), GetFileExInfoStandard,
                                    &data) &&
               data.nFileSizeHigh == 0 && data.nFileSizeLow <= edit.bytes;
        if (fits || !error.empty()) {
            break;
        }
    }
    for (PCWSTR end : {L"-0.log", L"-0.log.mbtree", L"-0.log.temp",
                       L"-0.log.mbtree.temp"}) {
        DeleteFileW((log + end).c_str());
    }
    return !error.empty() ? error
           : fits         ? L""
                          : L"It couldn't be made small enough. Pick a shorter "
                            L"part or a larger size.";
}

std::wstring FileNameOf(const std::wstring& path);
uint64_t FileSizeOf(const std::wstring& path);

// Puts several videos one after another in a new file.
std::wstring JoinClips(const ConvertJob& job, const std::wstring& output) {
    const join::Plan& plan = *job.join;
    WCHAR folder[MAX_PATH] = {};
    GetTempPathW(ARRAYSIZE(folder), folder);
    std::wstring base = std::wstring(folder) + L"DualPane-" +
                        std::to_wstring(GetCurrentProcessId()) + L"-join";
    std::wstring list = base + L".txt";
    std::wstring log = base + L"-passes";
    std::vector<std::wstring> parts;
    if (plan.mode == trim::Mode::Copy) {
        for (const join::Clip& clip : plan.clips) {
            parts.push_back(clip.path);
        }
    } else {
        for (size_t i = 0; i < plan.clips.size(); i++) {
            parts.push_back(base + std::to_wstring(i + 1) + L".mov");
        }
    }
    double total = std::max(0.001, plan.Seconds());
    int64_t length = static_cast<int64_t>(total * 1e6);
    // Saving the clips again takes nearly all of the time.
    double kParts = plan.mode == trim::Mode::Copy ? 0 : 0.97;
    auto attempt = [&](const trim::Plan& fit) -> std::wstring {
        double before = 0;
        for (size_t i = 0; kParts > 0 && i < plan.clips.size(); i++) {
            double from = before / total * kParts;
            double seconds = plan.clips[i].info.seconds;
            before += seconds;
            std::wstring error;
            if (plan.mode == trim::Mode::Fit) {
                error = RunFfmpeg(
                    job.ffmpeg,
                    join::PartArguments(plan, i, parts[i], 1, fit, log), length,
                    true, nullptr, nullptr, from, 0.4 * kParts);
                from += 0.4 * seconds / total * kParts;
            }
            if (error.empty()) {
                bool fits = plan.mode == trim::Mode::Fit;
                error = RunFfmpeg(
                    job.ffmpeg,
                    join::PartArguments(plan, i, parts[i], fits ? 2 : 0, fit,
                                        log),
                    length, true, nullptr, nullptr, from,
                    fits ? 0.6 * kParts : kParts);
            }
            if (!error.empty()) {
                return FileNameOf(plan.clips[i].path) + L": " + error;
            }
        }
        return RunFfmpeg(job.ffmpeg,
                         join::JoinArguments(plan, list, output, fit), length,
                         true, nullptr, nullptr, kParts, 1 - kParts);
    };

    std::wstring error;
    if (!WriteTextFile(list, join::ListText(parts))) {
        error = L"There's no room for temporary files.";
    } else if (plan.mode != trim::Mode::Fit) {
        error = attempt({});
    } else {
        bool fits = false;
        for (double smaller : {1.0, 0.88, 0.7}) {
            error = attempt(join::PlanFit(plan, smaller));
            fits = error.empty() && FileSizeOf(output) <= plan.bytes;
            if (fits || !error.empty()) {
                break;
            }
        }
        if (error.empty() && !fits) {
            error = L"They couldn't be made small enough. Leave some out or "
                    L"pick a larger size.";
        }
    }
    if (kParts > 0) {  // Never the clips themselves
        for (const std::wstring& part : parts) {
            DeleteFileW(part.c_str());
        }
    }
    DeleteFileW(list.c_str());
    for (PCWSTR end : {L"-0.log", L"-0.log.mbtree", L"-0.log.temp",
                       L"-0.log.mbtree.temp"}) {
        DeleteFileW((log + end).c_str());
    }
    return error;
}

// FFmpeg's instructions for a sound or video file.
std::vector<std::wstring> MediaArguments(const ConvertJob& job,
                                         const std::wstring& output) {
    int quality = std::clamp(job.options.quality, 0, 2);
    const PCWSTR kAudioBitrates[] = {L"256k", L"192k", L"128k"};
    std::vector<std::wstring> a = {L"-hide_banner", L"-nostdin", L"-y",
                                   L"-i", job.input};
    const std::wstring& ext = job.extension;
    if (IsSoundExtension(ext)) {
        a.insert(a.end(), {L"-map", L"0:a:0", L"-map_metadata", L"0"});
        if (ext == L"mp3") {
            const PCWSTR kLevels[] = {L"0", L"2", L"5"};
            a.insert(a.end(), {L"-c:a", L"libmp3lame", L"-q:a", kLevels[quality]});
        } else if (ext == L"m4a") {
            a.insert(a.end(), {L"-c:a", L"aac", L"-b:a", kAudioBitrates[quality],
                               L"-movflags", L"+faststart"});
        } else if (ext == L"wav") {
            a.insert(a.end(), {L"-c:a", L"pcm_s16le"});
        } else if (ext == L"flac") {
            a.insert(a.end(), {L"-c:a", L"flac"});
        } else if (ext == L"ogg") {
            const PCWSTR kLevels[] = {L"8", L"6", L"4"};
            a.insert(a.end(), {L"-c:a", L"libvorbis", L"-q:a", kLevels[quality]});
        } else if (ext == L"wma") {
            a.insert(a.end(), {L"-c:a", L"wmav2", L"-b:a", kAudioBitrates[quality]});
        }
    } else if (ext == L"gif") {
        // An animation: fewer frames, at most 480 pixels wide (or the size
        // picked), with its own 256 colors.
        int height = kVideoSizes[std::clamp(job.options.videoSize, 0, 3)];
        int width = height ? height * 4 / 3 : 480;
        a.insert(a.end(),
                 {L"-an", L"-vf",
                  L"fps=12,scale='min(" + std::to_wstring(width) +
                      L",iw)':-1:flags=lanczos,split[a][b];[a]palettegen[p];"
                      L"[b][p]paletteuse",
                  L"-loop", L"0"});
    } else {
        // Video: the shorter side at most the size picked, and always even
        // (which the H.264 encoder needs).
        int size = kVideoSizes[std::clamp(job.options.videoSize, 0, 3)];
        std::wstring scale;
        if (size == 0) {
            scale = L"scale=trunc(iw/2)*2:trunc(ih/2)*2";
        } else {
            std::wstring s = std::to_wstring(size);
            scale = L"scale='if(gt(iw,ih),-2,trunc(min(" + s +
                    L",iw)/2)*2)':'if(gt(iw,ih),trunc(min(" + s +
                    L",ih)/2)*2,-2)'";
        }
        a.insert(a.end(), {L"-map", L"0:v:0", L"-map", L"0:a:0?",
                           L"-map_metadata", L"0", L"-vf", scale});
        if (ext == L"webm") {
            const PCWSTR kCrf[] = {L"28", L"32", L"38"};
            a.insert(a.end(), {L"-c:v", L"libvpx-vp9", L"-crf", kCrf[quality],
                               L"-b:v", L"0", L"-row-mt", L"1", L"-deadline",
                               L"good", L"-cpu-used", L"3", L"-pix_fmt",
                               L"yuv420p", L"-c:a", L"libopus", L"-b:a",
                               kAudioBitrates[quality]});
        } else {
            const PCWSTR kCrf[] = {L"18", L"21", L"26"};
            a.insert(a.end(), {L"-c:v", L"libx264", L"-preset", L"medium",
                               L"-crf", kCrf[quality], L"-pix_fmt", L"yuv420p",
                               L"-c:a", L"aac", L"-b:a",
                               kAudioBitrates[quality]});
            if (ext == L"mp4" || ext == L"mov") {
                a.insert(a.end(), {L"-movflags", L"+faststart"});
            }
        }
    }
    a.insert(a.end(), {L"-progress", L"pipe:1", L"-nostats", output});
    return a;
}

////////////////////////////////////////////////////////////////////////////////
// Word, Excel and PowerPoint, through their automation interface

// Office is sometimes busy for a moment and turns calls away; this asks COM
// to try again rather than fail.
class RetryMessageFilter : public IMessageFilter {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** object) override {
        if (riid == IID_IUnknown || riid == IID_IMessageFilter) {
            *object = static_cast<IMessageFilter*>(this);
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP_(DWORD) HandleInComingCall(DWORD, HTASK, DWORD,
                                            LPINTERFACEINFO) override {
        return SERVERCALL_ISHANDLED;
    }
    STDMETHODIMP_(DWORD) RetryRejectedCall(HTASK, DWORD elapsed,
                                           DWORD type) override {
        return type == SERVERCALL_RETRYLATER && elapsed < 60000 ? 250 : -1;
    }
    STDMETHODIMP_(DWORD) MessagePending(HTASK, DWORD, DWORD) override {
        return PENDINGMSG_WAITDEFPROCESS;
    }
};

VARIANT VariantText(const std::wstring& text) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_BSTR;
    v.bstrVal = SysAllocString(text.c_str());
    return v;
}

VARIANT VariantInt(int value) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = value;
    return v;
}

VARIANT VariantBool(bool value) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_BOOL;
    v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    return v;
}

VARIANT VariantMissing() {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_ERROR;
    v.scode = DISP_E_PARAMNOTFOUND;
    return v;
}

// Calls a method or property by name. Arguments are given in order (and
// cleared). Fills error with Office's own explanation, if it gave one.
HRESULT DispatchCall(IDispatch* object,
                     PCWSTR name,
                     WORD flags,
                     std::vector<VARIANT> arguments,
                     VARIANT* result,
                     std::wstring* error = nullptr) {
    DISPID id = 0;
    LPOLESTR names[] = {const_cast<LPOLESTR>(name)};
    HRESULT hr = object->GetIDsOfNames(IID_NULL, names, 1,
                                       LOCALE_USER_DEFAULT, &id);
    if (SUCCEEDED(hr)) {
        std::reverse(arguments.begin(), arguments.end());
        DISPPARAMS params = {};
        params.cArgs = static_cast<UINT>(arguments.size());
        params.rgvarg = arguments.empty() ? nullptr : arguments.data();
        DISPID put = DISPID_PROPERTYPUT;
        if (flags & DISPATCH_PROPERTYPUT) {
            params.cNamedArgs = 1;
            params.rgdispidNamedArgs = &put;
        }
        EXCEPINFO exception = {};
        hr = object->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, flags, &params,
                            result, &exception, nullptr);
        if (hr == DISP_E_EXCEPTION && error && exception.bstrDescription) {
            *error = exception.bstrDescription;
        }
        SysFreeString(exception.bstrSource);
        SysFreeString(exception.bstrDescription);
        SysFreeString(exception.bstrHelpFile);
    }
    for (VARIANT& argument : arguments) {
        VariantClear(&argument);
    }
    return hr;
}

ComPtr<IDispatch> DispatchObject(IDispatch* object,
                                 PCWSTR name,
                                 std::vector<VARIANT> arguments = {},
                                 std::wstring* error = nullptr) {
    VARIANT result;
    VariantInit(&result);
    ComPtr<IDispatch> found;
    WORD flags = arguments.empty() ? DISPATCH_PROPERTYGET
                                   : DISPATCH_METHOD | DISPATCH_PROPERTYGET;
    if (SUCCEEDED(DispatchCall(object, name, flags, std::move(arguments),
                               &result, error)) &&
        result.vt == VT_DISPATCH && result.pdispVal) {
        result.pdispVal->QueryInterface(IID_PPV_ARGS(found.Put()));
    }
    VariantClear(&result);
    return found;
}

void DispatchPut(IDispatch* object, PCWSTR name, VARIANT value) {
    DispatchCall(object, name, DISPATCH_PROPERTYPUT, {value}, nullptr);
}

// The Office apps used while converting, started when first needed and
// closed when the work list is done.
struct OfficeApps {
    ComPtr<IDispatch> word;
    ComPtr<IDispatch> excel;
    ComPtr<IDispatch> powerPoint;
    bool powerPointWasOpen = false;

    IDispatch* Get(ConvertKind kind, std::wstring& error) {
        ComPtr<IDispatch>& app = kind == ConvertKind::Word    ? word
                                 : kind == ConvertKind::Excel ? excel
                                                              : powerPoint;
        if (app) {
            return app.Get();
        }
        CLSID clsid;
        if (FAILED(CLSIDFromProgID(OfficeProgId(kind), &clsid))) {
            error = L"The Office app for this file isn't installed.";
            return nullptr;
        }
        if (kind == ConvertKind::PowerPoint) {
            // PowerPoint runs once for everyone, so if it's open already,
            // DualPane borrows it and leaves it open afterwards.
            ComPtr<IUnknown> running;
            powerPointWasOpen =
                SUCCEEDED(GetActiveObject(clsid, nullptr, running.Put())) &&
                running;
        }
        if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER,
                                    IID_PPV_ARGS(app.Put())))) {
            error = L"The Office app didn't start.";
            return nullptr;
        }
        const int kForceDisableMacros = 3;  // msoAutomationSecurityForceDisable
        if (kind == ConvertKind::Word) {
            DispatchPut(app.Get(), L"Visible", VariantBool(false));
            DispatchPut(app.Get(), L"DisplayAlerts", VariantInt(0));
            DispatchPut(app.Get(), L"AutomationSecurity",
                        VariantInt(kForceDisableMacros));
        } else if (kind == ConvertKind::Excel) {
            DispatchPut(app.Get(), L"Visible", VariantBool(false));
            DispatchPut(app.Get(), L"DisplayAlerts", VariantBool(false));
            DispatchPut(app.Get(), L"AskToUpdateLinks", VariantBool(false));
            DispatchPut(app.Get(), L"ScreenUpdating", VariantBool(false));
            DispatchPut(app.Get(), L"AutomationSecurity",
                        VariantInt(kForceDisableMacros));
        } else if (!powerPointWasOpen) {
            DispatchPut(app.Get(), L"DisplayAlerts", VariantInt(1));
            DispatchPut(app.Get(), L"AutomationSecurity",
                        VariantInt(kForceDisableMacros));
        }
        return app.Get();
    }

    void Close() {
        if (word) {
            DispatchCall(word.Get(), L"Quit", DISPATCH_METHOD, {VariantInt(0)},
                         nullptr);
            word.Reset();
        }
        if (excel) {
            DispatchCall(excel.Get(), L"Quit", DISPATCH_METHOD, {}, nullptr);
            excel.Reset();
        }
        if (powerPoint) {
            if (!powerPointWasOpen) {
                DispatchCall(powerPoint.Get(), L"Quit", DISPATCH_METHOD, {},
                             nullptr);
            }
            powerPoint.Reset();
        }
    }
};

// A made-up password: Office ignores it for ordinary files, and for files
// that need a password it fails instead of asking (no one would see it ask).
constexpr WCHAR kNoPassword[] = L"DualPane-no-password";

std::wstring ConvertOffice(OfficeApps& apps,
                           const ConvertJob& job,
                           const std::wstring& output) {
    std::wstring error;
    IDispatch* app = apps.Get(job.kind, error);
    if (!app) {
        return error;
    }
    const std::wstring& ext = job.extension;
    std::wstring openError;
    if (job.kind == ConvertKind::Word) {
        ComPtr<IDispatch> documents = DispatchObject(app, L"Documents");
        ComPtr<IDispatch> document;
        if (documents) {
            document = DispatchObject(
                documents.Get(), L"Open",
                {VariantText(job.input), VariantBool(false), VariantBool(true),
                 VariantBool(false), VariantText(kNoPassword), VariantMissing(),
                 VariantMissing(), VariantMissing(), VariantMissing(),
                 VariantMissing(), VariantMissing(), VariantBool(false)},
                &openError);
        }
        if (!document) {
            return L"Word couldn't open it." +
                   (openError.empty() ? L"" : L" " + openError);
        }
        // WdSaveFormat
        int format = ext == L"pdf"    ? 17
                     : ext == L"docx" ? 16
                     : ext == L"doc"  ? 0
                     : ext == L"rtf"  ? 6
                     : ext == L"odt"  ? 23
                                      : 2;  // Text
        std::vector<VARIANT> args = {VariantText(output), VariantInt(format),
                                     VariantMissing(), VariantMissing(),
                                     VariantBool(false)};
        if (ext == L"txt") {
            for (int i = 0; i < 6; i++) {
                args.push_back(VariantMissing());
            }
            args.push_back(VariantInt(65001));  // UTF-8
        }
        HRESULT hr = DispatchCall(document.Get(), L"SaveAs2", DISPATCH_METHOD,
                                  std::move(args), nullptr, &error);
        DispatchCall(document.Get(), L"Close", DISPATCH_METHOD, {VariantInt(0)},
                     nullptr);
        if (FAILED(hr)) {
            return L"Word couldn't save it." +
                   (error.empty() ? L"" : L" " + error);
        }
    } else if (job.kind == ConvertKind::Excel) {
        ComPtr<IDispatch> workbooks = DispatchObject(app, L"Workbooks");
        ComPtr<IDispatch> workbook;
        if (workbooks) {
            workbook = DispatchObject(
                workbooks.Get(), L"Open",
                {VariantText(job.input), VariantInt(0), VariantBool(true),
                 VariantMissing(), VariantText(kNoPassword), VariantMissing(),
                 VariantBool(true), VariantMissing(), VariantMissing(),
                 VariantMissing(), VariantBool(false), VariantMissing(),
                 VariantBool(false)},
                &openError);
        }
        if (!workbook) {
            return L"Excel couldn't open it." +
                   (openError.empty() ? L"" : L" " + openError);
        }
        HRESULT hr;
        if (ext == L"pdf") {
            hr = DispatchCall(workbook.Get(), L"ExportAsFixedFormat",
                              DISPATCH_METHOD,
                              {VariantInt(0), VariantText(output)}, nullptr,
                              &error);
        } else {
            // XlFileFormat. CSV is the UTF-8 kind (Excel 2016 and later),
            // with this PC's list separator.
            auto saveAs = [&](int format) {
                std::vector<VARIANT> args = {VariantText(output),
                                             VariantInt(format)};
                for (int i = 0; i < 6; i++) {
                    args.push_back(VariantMissing());
                }
                args.push_back(VariantBool(false));  // AddToMru
                args.push_back(VariantMissing());
                args.push_back(VariantMissing());
                args.push_back(VariantBool(ext == L"csv"));  // Local
                return DispatchCall(workbook.Get(), L"SaveAs", DISPATCH_METHOD,
                                    std::move(args), nullptr, &error);
            };
            int format = ext == L"xlsx"  ? 51
                         : ext == L"xls" ? 56
                         : ext == L"ods" ? 60
                                         : 62;
            hr = saveAs(format);
            if (FAILED(hr) && format == 62) {
                error.clear();
                hr = saveAs(6);  // Older Excel: plain CSV
            }
        }
        DispatchCall(workbook.Get(), L"Close", DISPATCH_METHOD,
                     {VariantBool(false)}, nullptr);
        if (FAILED(hr)) {
            return L"Excel couldn't save it." +
                   (error.empty() ? L"" : L" " + error);
        }
    } else {
        ComPtr<IDispatch> presentations = DispatchObject(app, L"Presentations");
        ComPtr<IDispatch> presentation;
        if (presentations) {
            const int kTrue = -1, kFalse = 0;  // MsoTriState
            presentation = DispatchObject(
                presentations.Get(), L"Open",
                {VariantText(job.input), VariantInt(kTrue), VariantInt(kFalse),
                 VariantInt(kFalse)},
                &openError);
        }
        if (!presentation) {
            return L"PowerPoint couldn't open it." +
                   (openError.empty() ? L"" : L" " + openError);
        }
        // PpSaveAsFileType
        int format = ext == L"pdf"    ? 32
                     : ext == L"pptx" ? 24
                     : ext == L"ppt"  ? 1
                                      : 35;  // OpenDocument
        HRESULT hr = DispatchCall(presentation.Get(), L"SaveAs",
                                  DISPATCH_METHOD,
                                  {VariantText(output), VariantInt(format)},
                                  nullptr, &error);
        DispatchCall(presentation.Get(), L"Close", DISPATCH_METHOD, {},
                     nullptr);
        if (FAILED(hr)) {
            return L"PowerPoint couldn't save it." +
                   (error.empty() ? L"" : L" " + error);
        }
    }
    if (GetFileAttributesW(output.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return L"The Office app didn't save the new file.";
    }
    return L"";
}

////////////////////////////////////////////////////////////////////////////////
// The converting thread

std::wstring ConvertPicture(const ConvertJob& job, const std::wstring& output) {
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.Put())))) {
        return L"Windows' picture converter isn't available.";
    }
    int maxSide = kPictureSizes[std::clamp(job.options.pictureSize, 0, 4)];
    if (job.resize > 0) {
        maxSide = job.resize;
        if (PictureSide(factory.Get(), job.input) <= maxSide) {
            return L"It's already that small.";
        }
    }
    ComPtr<IWICBitmap> bitmap;
    std::wstring taken;
    PictureResult read =
        ReadPicture(factory.Get(), job.input, maxSide, bitmap, &taken);
    if (read == PictureResult::Failed) {
        return L"Windows couldn't read the picture.";
    }
    std::wstring error;
    if (read == PictureResult::Done && job.extension != L"webp") {
        WritePicture(factory.Get(), bitmap.Get(), output, job.extension,
                     job.options.quality, error, taken);
        return error;
    }

    // WebP, or a picture Windows can't read: FFmpeg. Pictures Windows can
    // read go through a PNG first, so they're the right way up.
    if (job.ffmpeg.empty()) {
        return read == PictureResult::CantRead
                   ? L"Windows can't read this picture."
                   : L"Saving WebP pictures needs FFmpeg.";
    }
    std::wstring input = job.input;
    std::wstring temporary;
    if (read == PictureResult::Done) {
        WCHAR folder[MAX_PATH] = {}, name[MAX_PATH] = {};
        GetTempPathW(ARRAYSIZE(folder), folder);
        if (!GetTempFileNameW(folder, L"DP", 0, name)) {
            return L"DualPane couldn't make a temporary file.";
        }
        DeleteFileW(name);
        temporary = std::wstring(name) + L".png";
        if (WritePicture(factory.Get(), bitmap.Get(), temporary, L"png", 0,
                         error) != PictureResult::Done) {
            return error;
        }
        input = temporary;
    }
    std::vector<std::wstring> args = {L"-hide_banner", L"-nostdin", L"-y",
                                      L"-i", input, L"-frames:v", L"1"};
    if (read == PictureResult::CantRead && maxSide > 0) {
        std::wstring s = std::to_wstring(maxSide);
        args.insert(args.end(),
                    {L"-vf", L"scale='if(gt(iw,ih),min(" + s +
                                 L",iw),-1)':'if(gt(iw,ih),-1,min(" + s +
                                 L",ih))'"});
    }
    if (job.extension == L"webp") {
        const PCWSTR kQualities[] = {L"95", L"85", L"70"};
        args.insert(args.end(),
                    {L"-c:v", L"libwebp", L"-quality",
                     kQualities[std::clamp(job.options.quality, 0, 2)]});
    } else if (job.extension == L"jpg") {
        args.insert(args.end(), {L"-q:v", L"2"});
    }
    args.insert(args.end(), {L"-progress", L"pipe:1", L"-nostats", output});
    error = RunFfmpeg(job.ffmpeg, args);
    if (!temporary.empty()) {
        DeleteFileW(temporary.c_str());
    }
    return error;
}

void ConvertThread() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    RetryMessageFilter filter;
    IMessageFilter* oldFilter = nullptr;
    CoRegisterMessageFilter(&filter, &oldFilter);
    OfficeApps office;
    for (;;) {
        ConvertJob job;
        {
            std::lock_guard<std::mutex> lock(g_convert.mutex);
            if (g_convert.jobs.empty() || g_convert.cancel) {
                g_convert.jobs.clear();
                g_convert.running = false;
                break;
            }
            job = std::move(g_convert.jobs.front());
            g_convert.jobs.pop_front();
            g_convert.current = job.input.substr(job.input.find_last_of(L'\\') + 1);
            g_convert.percent = -1;
            g_convert.position = -1;
            g_convert.duration = -1;
            g_convert.doing = job.trim || job.join ? L"Saving video"
                              : job.resize         ? L"Resizing"
                                                   : L"Converting";
        }
        PostConvertChanged();

        std::wstring output = ConvertOutputPath(job.input, job.folder,
                                                job.extension, job.suffix);
        std::wstring error;
        if (job.trim) {
            error = TrimVideo(job, output);
        } else if (job.join) {
            error = JoinClips(job, output);
        } else if (job.kind == ConvertKind::Picture) {
            error = ConvertPicture(job, output);
        } else if (job.kind == ConvertKind::Video ||
                   job.kind == ConvertKind::Sound) {
            int64_t duration = MediaDuration(job.ffmpeg, job.input);
            {
                std::lock_guard<std::mutex> lock(g_convert.mutex);
                g_convert.duration = duration;
            }
            error = g_convert.cancel
                        ? L"Cancelled."
                        : RunFfmpeg(job.ffmpeg, MediaArguments(job, output),
                                    duration);
        } else {
            error = ConvertOffice(office, job, output);
        }
        if (!error.empty()) {
            DeleteFileW(output.c_str());
        }
        {
            std::lock_guard<std::mutex> lock(g_convert.mutex);
            g_convert.done++;
            g_convert.percent = -1;
            g_convert.position = -1;
            if (error.empty()) {
                g_convert.outputs.push_back(output);
            } else if (!g_convert.cancel) {
                g_convert.failures.push_back(
                    job.input.substr(job.input.find_last_of(L'\\') + 1) +
                    L": " + error);
            }
        }
        PostConvertChanged();
    }
    office.Close();
    CoRegisterMessageFilter(oldFilter, nullptr);
    CoUninitialize();
    if (g.main) {
        PostMessageW(g.main, kConvertFinished, 0, 0);
    }
}

bool ConversionsRunning() {
    std::lock_guard<std::mutex> lock(g_convert.mutex);
    return g_convert.running;
}

void CancelConversions() {
    std::lock_guard<std::mutex> lock(g_convert.mutex);
    if (!g_convert.running) {
        return;
    }
    g_convert.cancel = true;
    g_convert.cancelled = true;
    g_convert.jobs.clear();
    if (g_convert.process) {
        TerminateProcess(g_convert.process, 1);
    }
}

////////////////////////////////////////////////////////////////////////////////
// The progress panel, at the bottom right of the window

void PlaceConvertPanel() {
    if (!g_convertPanel || !IsWindowVisible(g_convertPanel)) {
        return;
    }
    RECT client;
    GetClientRect(g.main, &client);
    POINT corner = {client.right, client.bottom};
    ClientToScreen(g.main, &corner);
    int width = S(380), height = S(112);
    SetWindowPos(g_convertPanel, nullptr, corner.x - width - S(16),
                 corner.y - height - S(40), width, height,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(g_convertCancel, nullptr, width - S(12) - S(92), S(10), S(92),
                 S(30), SWP_NOZORDER | SWP_NOACTIVATE);
}

void ShowConvertPanel() {
    if (!g_convertPanel) {
        g_convertPanel = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kConvertPanelClass, L"",
            WS_POPUP | WS_BORDER | WS_CLIPCHILDREN, 0, 0, 0, 0, g.main,
            nullptr, g.instance, nullptr);
        if (!g_convertPanel) {
            return;
        }
        StyleDialogWindow(g_convertPanel, true);
        g_convertCancel = CreateButton(g_convertPanel, 1, kGlyphClose,
                                       L"Cancel", L"Stop converting");
    }
    if (!IsWindowVisible(g_convertPanel)) {
        ShowWindow(g_convertPanel, SW_SHOWNOACTIVATE);
        SetTimer(g_convertPanel, 1, 1000, nullptr);  // Keeps "time left" fresh
    }
    PlaceConvertPanel();
    InvalidateRect(g_convertPanel, nullptr, FALSE);
}

// "1:05" or "1:02:03".
std::wstring ClockText(int64_t microseconds) {
    int64_t seconds = std::max<int64_t>(0, microseconds / 1000000);
    WCHAR text[32];
    if (seconds >= 3600) {
        swprintf_s(text, L"%lld:%02lld:%02lld", seconds / 3600,
                   seconds / 60 % 60, seconds % 60);
    } else {
        swprintf_s(text, L"%lld:%02lld", seconds / 60, seconds % 60);
    }
    return text;
}

// "About 3 min left".
std::wstring TimeLeftText(double seconds) {
    if (seconds < 50) {
        return L"Less than a minute left";
    }
    int minutes = static_cast<int>(seconds / 60 + 0.5);
    if (minutes < 60) {
        return L"About " + std::to_wstring(std::max(minutes, 1)) +
               (minutes == 1 ? L" minute left" : L" minutes left");
    }
    return L"About " + std::to_wstring(minutes / 60) + L" hr " +
           std::to_wstring(minutes % 60) + L" min left";
}

void PaintConvertPanel(HWND hWnd, HDC dc) {
    RECT rc;
    GetClientRect(hWnd, &rc);
    FillRect(dc, &rc, g.barBrush);
    int total, done, percent;
    int64_t position, duration;
    ULONGLONG batchStart;
    std::wstring current;
    std::wstring title;
    {
        std::lock_guard<std::mutex> lock(g_convert.mutex);
        title = g_convert.doing;
        total = g_convert.total;
        done = g_convert.done;
        percent = g_convert.percent;
        position = g_convert.position;
        duration = g_convert.duration;
        batchStart = g_convert.batchStart;
        current = g_convert.current;
    }
    // How far along the whole list is, and a guess at the time left from
    // how long it has taken so far.
    double fraction =
        total > 0 ? (done + std::max(percent, 0) / 100.0) / total : 0;
    fraction = std::clamp(fraction, 0.0, 1.0);
    double elapsed = batchStart ? (GetTickCount64() - batchStart) / 1000.0 : 0;

    SetBkMode(dc, TRANSPARENT);
    int margin = S(14);
    int right = rc.right - S(12) - S(92) - S(8);

    // "Converting 2 of 5 · 43%", in the heading font.
    LOGFONTW headingFont = {};
    GetObjectW(g.textFont, sizeof(headingFont), &headingFont);
    headingFont.lfWeight = FW_SEMIBOLD;
    HFONT bold = CreateFontIndirectW(&headingFont);
    HGDIOBJ oldFont = SelectObject(dc, bold);
    if (total > 1) {
        title += L" " + std::to_wstring(std::min(done + 1, total)) + L" of " +
                 std::to_wstring(total);
    }
    if (percent >= 0 || done > 0) {
        title += L"  \x00B7  " +
                 std::to_wstring(static_cast<int>(fraction * 100)) + L"%";
    }
    RECT heading = {margin, S(10), right, S(32)};
    SetTextColor(dc, g.colors.text);
    DrawTextW(dc, title.c_str(), -1, &heading,
              DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
                  DT_NOPREFIX);
    SelectObject(dc, g.textFont);
    DeleteObject(bold);

    RECT name = {margin, S(34), rc.right - margin, S(54)};
    SetTextColor(dc, g.colors.subtle);
    DrawTextW(dc, current.c_str(), -1, &name,
              DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
                  DT_NOPREFIX);

    // The bar, with rounded ends.
    int barHeight = S(8);
    RECT track = {margin, S(62), rc.right - margin, S(62) + barHeight};
    auto roundBar = [&](const RECT& r, COLORREF color) {
        if (r.right <= r.left) {
            return;
        }
        HBRUSH brush = CreateSolidBrush(color);
        HGDIOBJ oldBrush = SelectObject(dc, brush);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, r.left, r.top, r.right + 1, r.bottom + 1, barHeight,
                  barHeight);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(brush);
    };
    roundBar(track, MixColors(g.colors.bar, g.colors.text, 0.18));
    RECT fill = track;
    fill.right = track.left + std::max<LONG>(
        fraction > 0 ? barHeight : 0,
        static_cast<LONG>((track.right - track.left) * fraction));
    roundBar(fill, g.colors.accent);

    // Below the bar: time left, or how far into the video it is.
    std::wstring status;
    if (fraction >= 0.01 && elapsed >= 4) {
        status = TimeLeftText(elapsed * (1 - fraction) / fraction);
    } else if (percent < 0 && position < 0) {
        status = L"Getting ready...";
    } else {
        status = L"Working out the time left...";
    }
    if (position >= 0 && duration > 0) {
        status += L"  \x00B7  " + ClockText(position) + L" of " +
                  ClockText(duration);
    } else if (position >= 0) {
        status += L"  \x00B7  " + ClockText(position) + L" done";
    }
    RECT footer = {margin, S(76), rc.right - margin, S(100)};
    DrawTextW(dc, status.c_str(), -1, &footer,
              DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
                  DT_NOPREFIX);
    SelectObject(dc, oldFont);
}

LRESULT CALLBACK ConvertPanelProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                                  LPARAM lParam) {
    switch (uMsg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            HDC memory = CreateCompatibleDC(dc);
            HBITMAP bitmap = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
            HGDIOBJ old = SelectObject(memory, bitmap);
            PaintConvertPanel(hWnd, memory);
            BitBlt(dc, 0, 0, rc.right, rc.bottom, memory, 0, 0, SRCCOPY);
            SelectObject(memory, old);
            DeleteObject(bitmap);
            DeleteDC(memory);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_TIMER:
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;
        case WM_DRAWITEM:
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(wParam) == 1 && HIWORD(wParam) == BN_CLICKED) {
                CancelConversions();
                return 0;
            }
            break;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// When the work list is done: select the new files and say what didn't work.
void OnConvertFinished() {
    std::vector<std::wstring> outputs;
    std::vector<std::wstring> failures;
    {
        std::lock_guard<std::mutex> lock(g_convert.mutex);
        if (g_convert.running) {
            return;  // More was added; it carries on
        }
        outputs = std::move(g_convert.outputs);
        failures = std::move(g_convert.failures);
        g_convert.outputs.clear();
        g_convert.failures.clear();
        g_convert.total = 0;
        g_convert.done = 0;
        g_convert.percent = -1;
        g_convert.current.clear();
        g_convert.cancel = false;
        g_convert.cancelled = false;
    }
    if (g_convertPanel) {
        KillTimer(g_convertPanel, 1);
        ShowWindow(g_convertPanel, SW_HIDE);
    }

    // Select the new files in a pane showing their folder.
    if (!outputs.empty()) {
        std::wstring folder =
            outputs.front().substr(0, outputs.front().find_last_of(L'\\'));
        for (Pane* pane : g.panes) {
            Pidl shown = GetPaneFolder(pane);
            std::wstring shownPath = PidlName(shown.Get(), SIGDN_FILESYSPATH);
            while (!shownPath.empty() && shownPath.back() == L'\\') {
                shownPath.pop_back();
            }
            if (_wcsicmp(shownPath.c_str(), folder.c_str()) != 0) {
                continue;
            }
            pane->pendingSelect.clear();
            for (const std::wstring& output : outputs) {
                size_t slash = output.find_last_of(L'\\');
                if (_wcsicmp(output.substr(0, slash).c_str(), folder.c_str()) ==
                    0) {
                    pane->pendingSelect.push_back(output.substr(slash + 1));
                }
            }
            pane->pendingSelectFolder = folder;
            pane->pendingSelectUntil = GetTickCount64() + 10000;
            pane->pendingMove = false;
            break;
        }
    }

    if (!failures.empty()) {
        std::wstring body;
        size_t shown = std::min<size_t>(failures.size(), 6);
        for (size_t i = 0; i < shown; i++) {
            body += failures[i] + L"\n";
        }
        if (failures.size() > shown) {
            body += L"And " + std::to_wstring(failures.size() - shown) +
                    L" more.";
        }
        ShowMessage(failures.size() == 1 && outputs.empty()
                        ? L"The file wasn't saved"
                        : std::to_wstring(failures.size()) +
                              (failures.size() == 1 ? L" file wasn't saved"
                                                    : L" files weren't saved"),
                    body, {{kGlyphClose, L"Close"}});
    }
}

////////////////////////////////////////////////////////////////////////////////
// The "Convert to" menu

enum : UINT {
    kConvertTargetFirst = 0x7200,  // + index into kConvertTargets
    kConvertToOtherPane = 0x7280,
    kConvertPictureSizeFirst = 0x7290,
    kConvertVideoSizeFirst = 0x72A0,
    kConvertQualityFirst = 0x72B0,
};

PCWSTR ConvertKindHeading(ConvertKind kind) {
    switch (kind) {
        case ConvertKind::Picture: return L"Pictures";
        case ConvertKind::Video: return L"Videos";
        case ConvertKind::Sound: return L"Sound";
        case ConvertKind::Word: return L"Word documents";
        case ConvertKind::Excel: return L"Excel workbooks";
        case ConvertKind::PowerPoint: return L"PowerPoint presentations";
        default: return L"";
    }
}

WCHAR ConvertKindGlyph(ConvertKind kind) {
    switch (kind) {
        case ConvertKind::Picture: return kGlyphPicture;
        case ConvertKind::Video: return kGlyphVideo;
        case ConvertKind::Sound: return kGlyphSound;
        default: return kGlyphDocument;
    }
}

// Whether a target is worth offering for these files: not the format they're
// all in already (pictures and videos excepted, as they may be made
// smaller), and only what this PC can do.
bool OfferConvertTarget(const ConvertTarget& target,
                        const std::vector<std::wstring>& files) {
    if (target.kind == ConvertKind::Picture && target.extension ==
                                                   std::wstring(L"heic") &&
        !CanSaveHeic()) {
        return false;
    }
    if (target.kind == ConvertKind::Picture ||
        target.kind == ConvertKind::Video) {
        return true;
    }
    auto same = [](std::wstring ext, const std::wstring& target) {
        if (ext == L"jpeg") ext = L"jpg";
        return ext == target;
    };
    for (const std::wstring& file : files) {
        if (ConvertKindOf(file) != target.kind) {
            continue;
        }
        std::wstring ext = LowerText(PathFindExtensionW(file.c_str()));
        if (!ext.empty()) {
            ext.erase(0, 1);
        }
        if (!same(ext, target.extension)) {
            return true;
        }
    }
    return false;
}

void AddConvertTargets(HMENU menu,
                       ConvertKind kind,
                       const std::vector<std::wstring>& files) {
    for (size_t i = 0; i < ARRAYSIZE(kConvertTargets); i++) {
        const ConvertTarget& target = kConvertTargets[i];
        if (target.kind == kind && OfferConvertTarget(target, files)) {
            AddCompactCommand(menu, kConvertTargetFirst + static_cast<UINT>(i),
                              target.label, 0);
        }
    }
}

// The submenu for the selected files, or nullptr if none can be converted.
HMENU BuildConvertMenu(const std::vector<std::wstring>& files) {
    LoadConvertOptions();
    std::vector<ConvertKind> kinds;
    for (const std::wstring& file : files) {
        ConvertKind kind = ConvertKindOf(file);
        if (kind == ConvertKind::None ||
            (IsOfficeKind(kind) && !OfficeAppInstalled(kind))) {
            continue;
        }
        if (std::find(kinds.begin(), kinds.end(), kind) == kinds.end()) {
            kinds.push_back(kind);
        }
    }
    if (kinds.empty()) {
        return nullptr;
    }
    std::sort(kinds.begin(), kinds.end());
    HMENU menu = CreateCompactPopup();
    if (kinds.size() == 1) {
        AddConvertTargets(menu, kinds[0], files);
    } else {
        for (ConvertKind kind : kinds) {
            HMENU sub = CreateCompactPopup();
            AddConvertTargets(sub, kind, files);
            if (GetMenuItemCount(sub) == 0) {
                DestroyMenu(sub);
                continue;
            }
            auto item = std::make_unique<CompactMenuItem>();
            item->text = ConvertKindHeading(kind);
            item->glyph = ConvertKindGlyph(kind);
            AddCompactItem(menu, 0, std::move(item), sub);
        }
    }
    if (GetMenuItemCount(menu) == 0) {
        DestroyMenu(menu);
        return nullptr;
    }

    AddCompactSeparator(menu);
    AddCompactCommand(menu, kConvertToOtherPane, L"Put copies in the other pane",
                      0)
        ->checked = g_convertOptions.toOtherPane;
    auto has = [&](ConvertKind kind) {
        return std::find(kinds.begin(), kinds.end(), kind) != kinds.end();
    };
    if (has(ConvertKind::Picture)) {
        HMENU sizes = CreateCompactPopup();
        for (size_t i = 0; i < ARRAYSIZE(kPictureSizes); i++) {
            std::wstring label =
                kPictureSizes[i] ? L"Longest side " +
                                       std::to_wstring(kPictureSizes[i]) +
                                       L" pixels"
                                 : L"Original size";
            AddCompactCommand(sizes, kConvertPictureSizeFirst + static_cast<UINT>(i),
                              label, 0)
                ->checked = g_convertOptions.pictureSize == static_cast<int>(i);
        }
        auto item = std::make_unique<CompactMenuItem>();
        item->text = L"Picture size";
        AddCompactItem(menu, 0, std::move(item), sizes);
    }
    if (has(ConvertKind::Video)) {
        HMENU sizes = CreateCompactPopup();
        for (size_t i = 0; i < ARRAYSIZE(kVideoSizes); i++) {
            std::wstring label = kVideoSizes[i]
                                     ? std::to_wstring(kVideoSizes[i]) + L"p"
                                     : L"Original size";
            AddCompactCommand(sizes, kConvertVideoSizeFirst + static_cast<UINT>(i),
                              label, 0)
                ->checked = g_convertOptions.videoSize == static_cast<int>(i);
        }
        auto item = std::make_unique<CompactMenuItem>();
        item->text = L"Video size";
        AddCompactItem(menu, 0, std::move(item), sizes);
    }
    if (has(ConvertKind::Picture) || has(ConvertKind::Video) ||
        has(ConvertKind::Sound)) {
        HMENU qualities = CreateCompactPopup();
        for (int i = 0; i < 3; i++) {
            AddCompactCommand(qualities, kConvertQualityFirst + i,
                              kQualityNames[i], 0)
                ->checked = g_convertOptions.quality == i;
        }
        auto item = std::make_unique<CompactMenuItem>();
        item->text = L"Quality";
        AddCompactItem(menu, 0, std::move(item), qualities);
    }
    return menu;
}

// Adds to the work list and starts on it.
void QueueConversions(std::vector<ConvertJob> jobs) {
    {
        std::lock_guard<std::mutex> lock(g_convert.mutex);
        if (!g_convert.running) {
            g_convert.total = 0;
            g_convert.done = 0;
            g_convert.cancel = false;
            g_convert.cancelled = false;
            g_convert.batchStart = GetTickCount64();
        }
        for (ConvertJob& job : jobs) {
            g_convert.jobs.push_back(std::move(job));
            g_convert.total++;
        }
        if (!g_convert.running) {
            g_convert.running = true;
            std::thread(ConvertThread).detach();
        }
    }
    ShowConvertPanel();
}

// Converts the files of this kind.
void StartConversion(Pane* pane,
                     const std::vector<std::wstring>& files,
                     ConvertKind kind,
                     const std::wstring& extension) {
    std::vector<std::wstring> chosen;
    for (const std::wstring& file : files) {
        if (ConvertKindOf(file) == kind) {
            chosen.push_back(file);
        }
    }
    if (chosen.empty()) {
        return;
    }
    std::wstring ffmpeg;
    if (kind == ConvertKind::Video || kind == ConvertKind::Sound ||
        extension == L"webp") {
        ffmpeg = GetFfmpeg();
        if (ffmpeg.empty()) {
            return;
        }
    } else if (kind == ConvertKind::Picture) {
        ffmpeg = FindFfmpeg();  // For pictures Windows can't read
    }

    std::wstring otherFolder;
    if (g_convertOptions.toOtherPane) {
        Pidl other = GetPaneFolder(g.panes[1 - pane->index]);
        otherFolder = PidlName(other.Get(), SIGDN_FILESYSPATH);
    }
    std::vector<ConvertJob> jobs;
    for (const std::wstring& file : chosen) {
        ConvertJob job;
        job.kind = kind;
        job.input = file;
        job.extension = extension;
        job.folder = !otherFolder.empty()
                         ? otherFolder
                         : file.substr(0, file.find_last_of(L'\\'));
        job.ffmpeg = ffmpeg;
        job.options = g_convertOptions;
        jobs.push_back(std::move(job));
    }
    QueueConversions(std::move(jobs));
}

// Runs a command from the "Convert to" menu. Returns false if it isn't one.
bool HandleConvertCommand(UINT command,
                          Pane* pane,
                          const std::vector<std::wstring>& files) {
    if (command >= kConvertTargetFirst &&
        command < kConvertTargetFirst + ARRAYSIZE(kConvertTargets)) {
        const ConvertTarget& target = kConvertTargets[command - kConvertTargetFirst];
        StartConversion(pane, files, target.kind, target.extension);
    } else if (command == kConvertToOtherPane) {
        g_convertOptions.toOtherPane = !g_convertOptions.toOtherPane;
        SaveConvertOptions();
    } else if (command >= kConvertPictureSizeFirst &&
               command < kConvertPictureSizeFirst + ARRAYSIZE(kPictureSizes)) {
        g_convertOptions.pictureSize = command - kConvertPictureSizeFirst;
        SaveConvertOptions();
    } else if (command >= kConvertVideoSizeFirst &&
               command < kConvertVideoSizeFirst + ARRAYSIZE(kVideoSizes)) {
        g_convertOptions.videoSize = command - kConvertVideoSizeFirst;
        SaveConvertOptions();
    } else if (command >= kConvertQualityFirst &&
               command < kConvertQualityFirst + 3) {
        g_convertOptions.quality = command - kConvertQualityFirst;
        SaveConvertOptions();
    } else {
        return false;
    }
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// Making pictures smaller, in the same kind of file

constexpr UINT kResizeFirst = 0x7D00;  // + index into kResizes
constexpr UINT kResizeToOtherPane = 0x7D10;
constexpr WCHAR kGlyphResize = 0xE73F;

const struct {
    int side;
    PCWSTR name;
} kResizes[] = {
    {800, L"Small"}, {1280, L"Medium"}, {1920, L"Large"}, {3840, L"Extra large"}};

// The new file's kind, or empty if it can't be made smaller. HEIC becomes JPG,
// which opens everywhere.
std::wstring ResizedExtension(const std::wstring& path) {
    std::wstring ext = LowerText(PathFindExtensionW(path.c_str()));
    static const std::map<std::wstring, std::wstring> kinds = {
        {L".jpg", L"jpg"},  {L".jpeg", L"jpg"}, {L".jpe", L"jpg"},
        {L".jfif", L"jpg"}, {L".heic", L"jpg"}, {L".heif", L"jpg"},
        {L".hif", L"jpg"},  {L".avif", L"jpg"}, {L".jxr", L"jpg"},
        {L".wdp", L"jpg"},  {L".png", L"png"},  {L".tga", L"png"},
        {L".bmp", L"bmp"},  {L".dib", L"bmp"},  {L".tif", L"tif"},
        {L".tiff", L"tif"}, {L".webp", L"webp"}};
    auto found = kinds.find(ext);
    return found == kinds.end() ? L"" : found->second;
}

void AddResizeMenu(HMENU menu, const std::vector<std::wstring>& files) {
    auto count = std::count_if(files.begin(), files.end(),
                               [](const std::wstring& file) {
                                   return !ResizedExtension(file).empty();
                               });
    if (count == 0) {
        return;
    }
    LoadConvertOptions();
    HMENU sizes = CreateCompactPopup();
    for (size_t i = 0; i < ARRAYSIZE(kResizes); i++) {
        AddCompactCommand(sizes, kResizeFirst + static_cast<UINT>(i),
                          kResizes[i].name, 0,
                          std::to_wstring(kResizes[i].side) + L" pixels");
    }
    AddCompactSeparator(sizes);
    AddCompactCommand(sizes, kResizeToOtherPane, L"Put copies in the other pane",
                      0)
        ->checked = g_convertOptions.toOtherPane;
    auto item = std::make_unique<CompactMenuItem>();
    item->text = count == 1 ? L"Resize picture" : L"Resize pictures";
    item->glyph = kGlyphResize;
    AddCompactItem(menu, 0, std::move(item), sizes);
}

bool HandleResizeCommand(UINT command,
                         Pane* pane,
                         const std::vector<std::wstring>& files) {
    if (command == kResizeToOtherPane) {
        g_convertOptions.toOtherPane = !g_convertOptions.toOtherPane;
        SaveConvertOptions();
        return true;
    }
    if (command < kResizeFirst ||
        command >= kResizeFirst + ARRAYSIZE(kResizes)) {
        return false;
    }
    std::wstring other;
    if (g_convertOptions.toOtherPane) {
        other = PidlName(GetPaneFolder(g.panes[1 - pane->index]).Get(),
                         SIGDN_FILESYSPATH);
    }
    std::vector<ConvertJob> jobs;
    bool webp = false;
    for (const std::wstring& file : files) {
        ConvertJob job;
        job.extension = ResizedExtension(file);
        if (job.extension.empty()) {
            continue;
        }
        webp = webp || job.extension == L"webp";
        job.kind = ConvertKind::Picture;
        job.input = file;
        job.folder = !other.empty() ? other
                                    : file.substr(0, file.find_last_of(L'\\'));
        job.options.quality = 1;
        job.suffix = L" (smaller)";
        job.resize = kResizes[command - kResizeFirst].side;
        jobs.push_back(std::move(job));
    }
    std::wstring ffmpeg = webp ? GetFfmpeg() : FindFfmpeg();
    if (webp && ffmpeg.empty()) {
        return true;
    }
    for (ConvertJob& job : jobs) {
        job.ffmpeg = ffmpeg;
    }
    QueueConversions(std::move(jobs));
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// Checksums and comparing files (the reading is in file_check.h)

// Work on a background thread that the user may have to wait for.
struct FileTask {
    std::atomic<bool> cancel{false};
    std::atomic<HWND> window{nullptr};  // The progress dialog, once shown
    std::atomic<bool> finished{false};
    std::atomic<uint64_t> total{0};     // Bytes to read, or files to check
    std::atomic<uint64_t> read{0};
    std::atomic<int> percent{-1};
    std::atomic<ULONGLONG> toldAt{0};

    // For work where the total isn't known: shows how many files are done.
    void Count(uint64_t files) {
        uint64_t now = read += files;
        ULONGLONG time = GetTickCount64();
        if (time - toldAt >= 100) {
            if (HWND target = window) {
                toldAt = time;
                PostMessageW(target, kDialogCount, static_cast<WPARAM>(now), 0);
            }
        }
    }

    void Add(uint64_t bytes) {
        uint64_t now = read += bytes;
        int value = total ? static_cast<int>(
                                std::min<uint64_t>(100, now * 100 / total))
                          : 0;
        if (percent.exchange(value) != value) {
            if (HWND target = window) {
                PostMessageW(target, kDialogProgress, value, 0);
            }
        }
    }
};

// Runs the work, showing a dialog with progress and Cancel if it takes more
// than a moment. Returns false if it was cancelled. The work can outlive the
// call then, so it must own what it uses.
bool RunFileTask(const std::wstring& heading,
                 uint64_t total,
                 std::function<void(FileTask&)> work,
                 const std::wstring& body = L"",
                 const std::wstring& cancelLabel = L"Cancel") {
    auto task = std::make_shared<FileTask>();
    task->total = total;
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::shared_ptr<void> event(done, [](HANDLE h) {
        if (h) {
            CloseHandle(h);
        }
    });
    std::thread([task, event, work = std::move(work)]() {
        work(*task);
        task->finished = true;
        SetEvent(event.get());
        if (HWND target = task->window) {
            PostMessageW(target, kDialogFinish, kDialogFinished, 0);
        }
    }).detach();
    if (WaitForSingleObject(done, 300) == WAIT_OBJECT_0) {
        return true;
    }

    MessageDialog progress;
    progress.heading = heading;
    progress.progressBody =
        body.empty() ? L"Reading " + FormatBytes(total) + L"..." : body;
    progress.body = progress.progressBody;
    progress.buttons = {{kGlyphClose, cancelLabel}};
    progress.start = [task](HWND window) {
        task->window = window;
        if (task->finished) {  // Finished just before it could be told
            PostMessageW(window, kDialogFinish, kDialogFinished, 0);
        }
    };
    int result = ShowMessageDialog(progress);
    task->window = nullptr;
    if (result != kDialogFinished) {
        task->cancel = true;
        return false;
    }
    return true;
}

std::wstring FileNameOf(const std::wstring& path) {
    return path.substr(path.find_last_of(L'\\') + 1);
}

uint64_t FileSizeOf(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        return 0;
    }
    return (static_cast<uint64_t>(data.nFileSizeHigh) << 32) |
           data.nFileSizeLow;
}

std::wstring ReadErrorText(const std::wstring& path, DWORD error) {
    std::wstring name = L"\"" + FileNameOf(path) + L"\"";
    switch (error) {
        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:
            return name + L" is in use by another program.";
        case ERROR_ACCESS_DENIED:
            return L"Windows doesn't let you read " + name + L".";
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
            return name + L" isn't there any more.";
    }
    return name + L" couldn't be read (Windows error " +
           std::to_wstring(error) + L").";
}

// A checksum has no spaces to wrap at, so dialogs show it on several lines.
std::wstring ChecksumLines(const std::wstring& hex) {
    std::wstring lines;
    for (size_t i = 0; i < hex.size(); i += 32) {
        lines += (i ? L"\n" : L"") + hex.substr(i, 32);
    }
    return lines;
}

// The files (not folders) selected in a pane.
std::vector<std::wstring> SelectedFiles(Pane* pane) {
    std::vector<std::wstring> files;
    ComPtr<IFolderView2> folderView;
    ComPtr<IShellItemArray> items;
    DWORD count = 0;
    if (!pane || !pane->browser ||
        FAILED(pane->browser->GetCurrentView(
            IID_PPV_ARGS(folderView.Put()))) ||
        FAILED(folderView->GetSelection(FALSE, items.Put())) || !items ||
        FAILED(items->GetCount(&count))) {
        return files;
    }
    for (DWORD i = 0; i < count; i++) {
        ComPtr<IShellItem> item;
        PWSTR path = nullptr;
        if (FAILED(items->GetItemAt(i, item.Put())) ||
            FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            continue;
        }
        DWORD attributes = GetFileAttributesW(path);
        if (attributes != INVALID_FILE_ATTRIBUTES &&
            !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            files.push_back(path);
        }
        CoTaskMemFree(path);
    }
    return files;
}

void CopyChecksums(const std::vector<std::wstring>& files) {
    struct State {
        std::vector<std::wstring> files;
        std::vector<std::wstring> checksums;
        std::wstring error;
    };
    auto state = std::make_shared<State>();
    state->files = files;
    uint64_t total = 0;
    for (const std::wstring& file : files) {
        total += FileSizeOf(file);
    }
    if (!RunFileTask(L"Working out the checksum", total,
                     [state](FileTask& task) {
                         for (const std::wstring& file : state->files) {
                             std::wstring hex;
                             DWORD error = 0;
                             if (filecheck::HashFile(
                                     file, BCRYPT_SHA256_ALGORITHM, task.cancel,
                                     [&task](uint64_t n) { task.Add(n); }, hex,
                                     error) != filecheck::HashResult::Done) {
                                 state->error = ReadErrorText(file, error);
                                 return;
                             }
                             state->checksums.push_back(hex);
                         }
                     })) {
        return;
    }
    if (!state->error.empty()) {
        ShowMessage(L"Couldn't work out the checksum", state->error,
                    {{kGlyphClose, L"Close"}});
        return;
    }
    // One file: just the checksum. Several: a list as sha256sum writes it.
    std::wstring text;
    if (files.size() == 1) {
        text = state->checksums[0];
    } else {
        for (size_t i = 0; i < files.size(); i++) {
            text += state->checksums[i] + L"  " + FileNameOf(files[i]) + L"\r\n";
        }
    }
    if (!SetClipboardText(text)) {
        ShowMessage(L"Couldn't copy the checksum",
                    L"Another program is using the clipboard. Try again.",
                    {{kGlyphClose, L"Close"}});
        return;
    }
    if (files.size() == 1) {
        ShowMessage(L"SHA-256 copied",
                    FileNameOf(files[0]) + L"\n\n" + ChecksumLines(text),
                    {{kGlyphClose, L"Close"}});
    } else {
        ShowMessage(L"SHA-256 copied",
                    L"The checksums of " +
                        CountText(static_cast<int>(files.size()), L"file",
                                  L"files") +
                        L" are on the clipboard, one per line with the file's "
                        L"name.",
                    {{kGlyphClose, L"Close"}});
    }
}

// Checks a file against the checksum on the clipboard.
void VerifyChecksum(const std::wstring& file) {
    filecheck::Checksum expected =
        filecheck::FindChecksum(ClipboardText(), FileNameOf(file));
    if (expected.hex.empty()) {
        ShowMessage(
            expected.ambiguous ? L"Which checksum?" : L"Copy the checksum first",
            expected.ambiguous
                ? L"The copied text has several checksums, and none is clearly "
                  L"for \"" + FileNameOf(file) +
                      L"\". Copy just that file's checksum, then try again."
                : L"Copy the checksum from the website or message it came in, "
                  L"then choose Verify copied checksum again. MD5, SHA-1, "
                  L"SHA-256, SHA-384 and SHA-512 all work.",
            {{kGlyphClose, L"Close"}});
        return;
    }
    struct State {
        std::wstring hex;
        std::wstring error;
    };
    auto state = std::make_shared<State>();
    if (!RunFileTask(L"Checking the file", FileSizeOf(file),
                     [state, file, expected](FileTask& task) {
                         DWORD error = 0;
                         if (filecheck::HashFile(
                                 file, expected.algorithm, task.cancel,
                                 [&task](uint64_t n) { task.Add(n); },
                                 state->hex,
                                 error) != filecheck::HashResult::Done) {
                             state->error = ReadErrorText(file, error);
                         }
                     })) {
        return;
    }
    if (!state->error.empty()) {
        ShowMessage(L"Couldn't check the file", state->error,
                    {{kGlyphClose, L"Close"}});
    } else if (state->hex == expected.hex) {
        ShowMessage(L"The checksum matches",
                    L"\"" + FileNameOf(file) + L"\" matches the copied " +
                        expected.name + L" checksum.\n\n" +
                        ChecksumLines(state->hex),
                    {{kGlyphClose, L"Close"}});
    } else {
        ShowMessage(L"The checksum doesn't match",
                    L"\"" + FileNameOf(file) + L"\" isn't the file this " +
                        expected.name +
                        L" checksum was made from. The download may be "
                        L"damaged or changed, or the checksum may be for "
                        L"another file.\n\nCopied checksum:\n" +
                        ChecksumLines(expected.hex) + L"\n\nThis file:\n" +
                        ChecksumLines(state->hex),
                    {{kGlyphClose, L"Close"}});
    }
}

void CompareTwoFiles(const std::wstring& a, const std::wstring& b) {
    auto comparison = std::make_shared<filecheck::Comparison>();
    if (!RunFileTask(L"Comparing the files", FileSizeOf(a),
                     [comparison, a, b](FileTask& task) {
                         *comparison = filecheck::CompareFiles(
                             a, b, task.cancel,
                             [&task](uint64_t n) { task.Add(n); });
                     })) {
        return;
    }
    const filecheck::Comparison& c = *comparison;
    std::wstring paths = a + L"\n" + b;
    std::wstring heading;
    std::wstring body;
    switch (c.result) {
        case filecheck::Compared::Same:
            heading = L"The files are identical";
            body = L"Every byte is the same (" + FormatBytes(c.sizeA) + L").";
            break;
        case filecheck::Compared::SameFile:
            heading = L"These are the same file";
            body = L"Both names lead to one file on the disk, so changing or "
                   L"emptying one changes the other.";
            break;
        case filecheck::Compared::DifferentSize: {
            heading = L"The files are different";
            uint64_t gap = c.sizeA > c.sizeB ? c.sizeA - c.sizeB
                                             : c.sizeB - c.sizeA;
            body = L"Their sizes differ by " + FormatBytes(gap) +
                   L": the first is " + FormatBytes(c.sizeA) +
                   L" and the second is " + FormatBytes(c.sizeB) + L".";
            break;
        }
        case filecheck::Compared::Different:
            heading = L"The files are different";
            body = L"They're the same size (" + FormatBytes(c.sizeA) +
                   L"), but the contents differ, first at byte " +
                   std::to_wstring(c.offset + 1) + L".";
            break;
        default:
            heading = L"Couldn't compare the files";
            body = ReadErrorText(c.failedOnB ? b : a, c.error);
            break;
    }
    ShowMessage(heading, body + L"\n\n" + paths, {{kGlyphClose, L"Close"}});
}

enum : UINT {
    kCheckCopy = 0x7300,
    kCheckVerify,
    kCheckCompare,
};

// The two files "Compare" would compare: two selected here, or one here and
// one in the other pane.
bool FilesToCompare(Pane* pane,
                    const std::vector<std::wstring>& files,
                    std::wstring& a,
                    std::wstring& b,
                    bool& otherPane) {
    otherPane = false;
    if (files.size() == 2) {
        a = files[0];
        b = files[1];
        return true;
    }
    if (files.size() == 1) {
        std::vector<std::wstring> other = SelectedFiles(g.panes[1 - pane->index]);
        if (other.size() == 1 &&
            _wcsicmp(other[0].c_str(), files[0].c_str()) != 0) {
            a = files[0];
            b = other[0];
            otherPane = true;
            return true;
        }
    }
    return false;
}

void AddCheckMenu(HMENU menu, Pane* pane, const std::vector<std::wstring>& files) {
    if (files.empty()) {
        return;
    }
    HMENU check = CreateCompactPopup();
    AddCompactCommand(check, kCheckCopy, L"Copy SHA-256", kGlyphCopy);
    if (files.size() == 1) {
        AddCompactCommand(check, kCheckVerify, L"Verify copied checksum",
                          kGlyphCheck);
    }
    std::wstring a, b;
    bool otherPane = false;
    AddCompactSeparator(check);
    if (FilesToCompare(pane, files, a, b, otherPane)) {
        std::wstring label = L"Compare the two files";
        if (otherPane) {
            std::wstring name = FileNameOf(b);
            if (name.size() > 40) {
                name = name.substr(0, 26) + L"..." + name.substr(name.size() - 11);
            }
            label = L"Compare with \"" + name + L"\" in the other pane";
        }
        AddCompactCommand(check, kCheckCompare, label, kGlyphMirror);
    } else if (files.size() == 1) {
        auto item = std::make_unique<CompactMenuItem>();
        item->text = L"To compare, select a file in the other pane too";
        item->disabled = true;
        AddCompactItem(check, 0, std::move(item));
    }
    RemoveTrailingSeparator(check);
    auto item = std::make_unique<CompactMenuItem>();
    item->text = L"Checksum and compare";
    item->glyph = kGlyphCheck;
    AddCompactItem(menu, 0, std::move(item), check);
}

bool HandleCheckCommand(UINT command,
                        Pane* pane,
                        const std::vector<std::wstring>& files) {
    if (files.empty()) {
        return false;
    }
    if (command == kCheckCopy) {
        CopyChecksums(files);
    } else if (command == kCheckVerify) {
        VerifyChecksum(files[0]);
    } else if (command == kCheckCompare) {
        std::wstring a, b;
        bool otherPane = false;
        if (FilesToCompare(pane, files, a, b, otherPane)) {
            CompareTwoFiles(a, b);
        }
    } else {
        return false;
    }
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// Opening a folder in a terminal

enum class TerminalKind { WindowsTerminal, PowerShell7, PowerShell, Cmd, GitBash };

struct Terminal {
    TerminalKind kind;
    PCWSTR name;
    PCWSTR key;  // In DualPane.ini
    std::wstring path;
};

bool IsProgramThere(const std::wstring& path) {
    DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

// The terminals on this PC, looked for in the places they install to (not on
// the PATH, since one of these may be started as administrator).
std::vector<Terminal> InstalledTerminals() {
    std::wstring localAppData = KnownFolderPath(FOLDERID_LocalAppData);
    std::wstring programFiles = KnownFolderPath(FOLDERID_ProgramFiles);
    std::wstring system = KnownFolderPath(FOLDERID_System);
    std::wstring storeApps = localAppData + L"\\Microsoft\\WindowsApps\\";

    std::vector<std::wstring> gitFolders;
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        WCHAR folder[MAX_PATH] = {};
        DWORD size = sizeof(folder);
        if (RegGetValueW(root, L"SOFTWARE\\GitForWindows", L"InstallPath",
                         RRF_RT_REG_SZ, nullptr, folder, &size) ==
                ERROR_SUCCESS &&
            folder[0]) {
            gitFolders.push_back(folder);
        }
    }
    gitFolders.push_back(programFiles + L"\\Git");

    struct Candidate {
        TerminalKind kind;
        PCWSTR name;
        PCWSTR key;
        std::vector<std::wstring> paths;
    };
    std::vector<Candidate> candidates = {
        {TerminalKind::WindowsTerminal, L"Windows Terminal", L"wt",
         {storeApps + L"wt.exe"}},
        {TerminalKind::PowerShell7, L"PowerShell 7", L"pwsh",
         {programFiles + L"\\PowerShell\\7\\pwsh.exe", storeApps + L"pwsh.exe"}},
        {TerminalKind::PowerShell, L"Windows PowerShell", L"powershell",
         {system + L"\\WindowsPowerShell\\v1.0\\powershell.exe"}},
        {TerminalKind::Cmd, L"Command Prompt", L"cmd", {system + L"\\cmd.exe"}},
        {TerminalKind::GitBash, L"Git Bash", L"gitbash", {}},
    };
    for (const std::wstring& folder : gitFolders) {
        candidates.back().paths.push_back(folder + L"\\git-bash.exe");
    }
    std::vector<Terminal> terminals;
    for (const Candidate& candidate : candidates) {
        for (const std::wstring& path : candidate.paths) {
            if (IsProgramThere(path)) {
                terminals.push_back(
                    {candidate.kind, candidate.name, candidate.key, path});
                break;
            }
        }
    }
    return terminals;
}

// The one Ctrl+` opens: the one picked, or the first there is.
size_t DefaultTerminal(const std::vector<Terminal>& terminals) {
    std::wstring key = ReadIniString(L"Terminal");
    for (size_t i = 0; i < terminals.size(); i++) {
        if (key == terminals[i].key) {
            return i;
        }
    }
    return 0;
}

// Programs started as administrator don't get the folder to start in from
// Windows, so each is told in its own way.
std::wstring TerminalArguments(TerminalKind kind, const std::wstring& folder) {
    switch (kind) {
        case TerminalKind::WindowsTerminal:
            return L"-d " + QuoteArgument(filecheck::TerminalPath(folder));
        case TerminalKind::PowerShell7:
        case TerminalKind::PowerShell:
            return L"-NoExit -Command " +
                   QuoteArgument(L"Set-Location -LiteralPath " +
                                 filecheck::PowerShellString(folder));
        case TerminalKind::Cmd:
            // pushd also takes network folders, which cd doesn't.
            return L"/k pushd \"" + folder + L"\"";
        case TerminalKind::GitBash:
            return QuoteArgument(L"--cd=" + folder);
    }
    return L"";
}

void OpenTerminal(const Terminal& terminal,
                  const std::wstring& folder,
                  bool admin) {
    std::wstring arguments = TerminalArguments(terminal.kind, folder);
    SHELLEXECUTEINFOW info = {sizeof(info)};
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.hwnd = g.main;
    info.lpVerb = admin ? L"runas" : L"open";
    info.lpFile = terminal.path.c_str();
    info.lpParameters = arguments.c_str();
    info.lpDirectory = folder.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info)) {
        DWORD error = GetLastError();
        if (error != ERROR_CANCELLED) {  // "No" to Windows' question
            ShowMessage(std::wstring(terminal.name) + L" didn't open",
                        L"Windows couldn't start it in " + folder +
                            L" (error " + std::to_wstring(error) + L").",
                        {{kGlyphClose, L"Close"}});
        }
    }
}

// The folder a pane shows, or the one it was searching. Empty if it isn't a
// folder on a disk (This PC, for one).
std::wstring TerminalFolder(Pane* pane) {
    if (pane->inSearchResults && pane->searchOrigin) {
        return PidlName(pane->searchOrigin.Get(), SIGDN_FILESYSPATH);
    }
    Pidl folder = GetPaneFolder(pane);
    return PidlName(folder.Get(), SIGDN_FILESYSPATH);
}

void OpenDefaultTerminal(Pane* pane, bool admin) {
    std::vector<Terminal> terminals = InstalledTerminals();
    std::wstring folder = TerminalFolder(pane);
    if (terminals.empty() || folder.empty()) {
        MessageBeep(MB_ICONINFORMATION);
        return;
    }
    OpenTerminal(terminals[DefaultTerminal(terminals)], folder, admin);
}

enum : UINT {
    kTerminalOpenFirst = 0x7400,     // + index into InstalledTerminals
    kTerminalAdminFirst = 0x7410,
    kTerminalDefaultFirst = 0x7420,
    kTerminalLast = 0x742F,
};

bool HandleTerminalCommand(UINT command, const std::wstring& folder) {
    if (command < kTerminalOpenFirst || command > kTerminalLast) {
        return false;
    }
    std::vector<Terminal> terminals = InstalledTerminals();
    size_t index = (command - kTerminalOpenFirst) % 16;
    if (index >= terminals.size()) {
        return true;
    }
    if (command >= kTerminalDefaultFirst) {
        WriteIniString(L"Terminal", terminals[index].key);
    } else {
        OpenTerminal(terminals[index], folder, command >= kTerminalAdminFirst);
    }
    return true;
}

// "Open in Terminal" on the right-click menu of a folder.
void AddTerminalMenu(HMENU menu) {
    std::vector<Terminal> terminals = InstalledTerminals();
    if (terminals.empty()) {
        return;
    }
    HMENU open = CreateCompactPopup();
    HMENU admin = CreateCompactPopup();
    for (size_t i = 0; i < terminals.size(); i++) {
        UINT index = static_cast<UINT>(i);
        AddCompactCommand(open, kTerminalOpenFirst + index, terminals[i].name, 0);
        AddCompactCommand(admin, kTerminalAdminFirst + index, terminals[i].name,
                          0);
    }
    AddCompactSeparator(open);
    auto adminItem = std::make_unique<CompactMenuItem>();
    adminItem->text = L"As administrator";
    adminItem->glyph = kGlyphAdmin;
    AddCompactItem(open, 0, std::move(adminItem), admin);
    auto item = std::make_unique<CompactMenuItem>();
    item->text = L"Open in Terminal";
    item->glyph = kGlyphTerminal;
    AddCompactItem(menu, 0, std::move(item), open);
}

// The same for the pane's own folder, on the "..." menu, with the choice of
// what Ctrl+` opens.
void AppendTerminalMenu(HMENU menu, Pane* pane) {
    std::vector<Terminal> terminals = InstalledTerminals();
    if (terminals.empty()) {
        return;
    }
    size_t standard = DefaultTerminal(terminals);
    UINT state = TerminalFolder(pane).empty() ? MF_GRAYED : MF_ENABLED;
    HMENU open = CreatePopupMenu();
    HMENU admin = CreatePopupMenu();
    HMENU choose = CreatePopupMenu();
    for (size_t i = 0; i < terminals.size(); i++) {
        UINT index = static_cast<UINT>(i);
        std::wstring name = terminals[i].name;
        AppendMenuW(open, MF_STRING | state, kTerminalOpenFirst + index,
                    (name + (i == standard ? L"\tCtrl+`" : L"")).c_str());
        AppendMenuW(admin, MF_STRING | state, kTerminalAdminFirst + index,
                    (name + (i == standard ? L"\tCtrl+Shift+`" : L"")).c_str());
        AppendMenuItem(choose, kTerminalDefaultFirst + index, name.c_str(),
                       i == standard, true);
    }
    AppendMenuW(open, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(open, MF_POPUP, reinterpret_cast<UINT_PTR>(admin),
                L"As administrator");
    AppendMenuW(open, MF_POPUP, reinterpret_cast<UINT_PTR>(choose),
                L"Ctrl+` opens");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(open),
                L"Open in Terminal");
}

////////////////////////////////////////////////////////////////////////////////
// What's using this file? (asking Windows and closing programs is in
// file_locks.h)

constexpr UINT kLocksShow = 0x7500;
constexpr WCHAR kGlyphLock = 0xE72E;
constexpr size_t kLocksMaxFiles = 5000;  // In folders

struct LockCheck {
    std::vector<std::wstring> paths;  // What was asked about
    std::vector<filelocks::Program> programs;
    size_t files = 0;
    bool limited = false;     // More files than it looked at
    bool held = false;        // Something keeps one of `paths` as it is
    bool heldFolder = false;  // ...and it's a folder
    size_t failed = 0;
    DWORD error = 0;
};

bool IsFolderPath(const std::wstring& path) {
    DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool IsNetworkPath(const std::wstring& path) {
    return path.starts_with(L"\\\\") ||
           GetDriveTypeW(path.substr(0, 3).c_str()) == DRIVE_REMOTE;
}

// The files in these files and folders, folder by folder, up to the limit.
std::vector<std::wstring> FilesInside(const std::vector<std::wstring>& paths,
                                      const std::atomic<bool>& cancel,
                                      bool& limited) {
    std::vector<std::wstring> files;
    std::deque<std::wstring> folders;
    limited = false;
    for (const std::wstring& path : paths) {
        (IsFolderPath(path) ? static_cast<void>(folders.push_back(path))
                            : files.push_back(path));
    }
    while (!folders.empty() && !cancel) {
        std::wstring folder = std::move(folders.front());
        folders.pop_front();
        std::vector<DirEntry> entries;
        ListFolder(folder, entries);
        for (const DirEntry& entry : entries) {
            std::wstring path = folder + L"\\" + entry.name;
            if (entry.isFolder) {
                folders.push_back(std::move(path));
            } else if (files.size() >= kLocksMaxFiles) {
                limited = true;
                return files;
            } else {
                files.push_back(std::move(path));
            }
        }
    }
    return files;
}

// Fills in the check on a background thread. Returns false if cancelled.
bool RunLockCheck(std::shared_ptr<LockCheck>& check) {
    auto fresh = std::make_shared<LockCheck>();
    fresh->paths = check->paths;
    bool done = RunFileTask(
        L"Looking for programs", 0,
        [fresh](FileTask& task) {
            std::vector<std::wstring> files =
                FilesInside(fresh->paths, task.cancel, fresh->limited);
            fresh->files = files.size();
            task.total = files.size();
            // A preview that was just closed can take a moment to let go.
            for (int attempt = 0; attempt < 4 && !task.cancel; attempt++) {
                filelocks::Search search{task.cancel,
                                         [&task, attempt](size_t n) {
                                             if (attempt == 0) {
                                                 task.Add(n);
                                             }
                                         },
                                         {}};
                filelocks::FindUsers(files.data(), files.size(), search);
                fresh->programs = std::move(search.programs);
                fresh->failed = search.failed;
                fresh->error = search.error;
                bool onlyOurs =
                    !fresh->programs.empty() &&
                    std::all_of(fresh->programs.begin(), fresh->programs.end(),
                                [](const filelocks::Program& p) {
                                    return p.kind == filelocks::Kind::Self ||
                                           _wcsicmp(p.exe.c_str(),
                                                    L"prevhost.exe") == 0;
                                });
                if (!onlyOurs || attempt == 3) {
                    break;
                }
                Sleep(400);
            }
            for (const std::wstring& path : fresh->paths) {
                if (filelocks::IsHeld(path)) {
                    fresh->held = true;
                    fresh->heldFolder = fresh->heldFolder || IsFolderPath(path);
                }
            }
        },
        L"Checking which programs have files open...");
    if (done) {
        check = fresh;
    }
    return done;
}

std::wstring ShortName(const std::wstring& name, size_t longest) {
    if (name.size() <= longest) {
        return name;
    }
    return name.substr(0, longest - 14) + L"..." + name.substr(name.size() - 11);
}

// One line for each program, with processes of the same program together.
std::wstring ProgramLines(const std::vector<filelocks::Program>& programs,
                          bool showFiles) {
    struct Line {
        std::wstring label;
        std::wstring note;
        int processes = 0;
        std::set<std::wstring> files;
    };
    std::vector<Line> lines;
    for (const filelocks::Program& program : programs) {
        std::wstring label = ShortName(program.name, 60);
        std::wstring note;
        if (!program.exe.empty() &&
            _wcsicmp(program.exe.c_str(), program.name.c_str()) != 0) {
            note = program.exe;
        }
        PCWSTR kind = nullptr;
        switch (program.kind) {
            case filelocks::Kind::Service:
                kind = L"a Windows service";
                break;
            case filelocks::Kind::System:
                kind = L"part of Windows";
                break;
            case filelocks::Kind::NoAccess:
                kind = L"runs as administrator or another user";
                break;
            default:
                break;
        }
        if (kind) {
            note += (note.empty() ? L"" : L", ") + std::wstring(kind);
        }
        auto line = std::find_if(lines.begin(), lines.end(), [&](const Line& l) {
            return l.label == label && l.note == note;
        });
        if (line == lines.end()) {
            lines.push_back({label, note, 0, {}});
            line = lines.end() - 1;
        }
        line->processes++;
        line->files.insert(program.files.begin(), program.files.end());
    }

    std::wstring text;
    size_t shown = 0;
    for (const Line& line : lines) {
        if (shown == 8 && lines.size() > 9) {
            text += L"\n\u2022 " + std::to_wstring(lines.size() - shown) +
                    L" more";
            break;
        }
        shown++;
        std::wstring note = line.note;
        if (line.processes > 1) {
            note += (note.empty() ? L"" : L", ") +
                    std::to_wstring(line.processes) + L" processes";
        }
        text += (text.empty() ? L"\u2022 " : L"\n\u2022 ") + line.label;
        if (!note.empty()) {
            text += L" (" + note + L")";
        }
        if (showFiles && !line.files.empty()) {
            text += L": " + ShortName(FileNameOf(*line.files.begin()), 50);
            if (line.files.size() > 1) {
                text += L" and " + std::to_wstring(line.files.size() - 1) +
                        L" more";
            }
        }
    }
    return text;
}

size_t CountPrograms(const std::vector<filelocks::Program>& programs) {
    std::set<std::wstring> names;
    for (const filelocks::Program& program : programs) {
        names.insert(program.name + L"\n" + program.exe);
    }
    return names.size();
}

// Asks before ending programs, and ends them.
void EndPrograms(const std::vector<filelocks::Program>& programs) {
    size_t count = CountPrograms(programs);
    std::wstring name = ShortName(programs[0].name, 40);
    int answer = ShowMessage(
        count == 1 ? L"End \"" + name + L"\" without saving?"
                   : L"End " + std::to_wstring(count) +
                         L" programs without saving?",
        ProgramLines(programs, false) +
            L"\n\nThis stops the whole program right away, in all its windows. "
            L"Anything you haven't saved in it is lost.",
        {{kGlyphClose, count == 1 ? L"End program" : L"End programs"},
         {0, L"Cancel"}},
        1);
    if (answer != 0) {
        return;
    }
    std::wstring failed;
    for (const filelocks::Program& program : programs) {
        if (filelocks::End(program) != ERROR_SUCCESS) {
            failed = program.name;
        }
    }
    if (!failed.empty()) {
        ShowMessage(L"Windows didn't let DualPane end it",
                    L"\"" + failed + L"\" is still running.", {{0, L"OK"}});
    }
}

// Shows the programs that have these files (or files in these folders) open,
// and offers to close them. `retry` is what to offer once nothing does.
// With `moving`, it's asked before a move, and ends as soon as nothing keeps
// the files where they are.
enum class MoveAnswer { Move, Skip, Cancel };
struct Moving {
    bool others = false;  // There are more items, which can be moved
    MoveAnswer answer = MoveAnswer::Cancel;
};

void ShowWhatsUsing(const std::vector<std::wstring>& paths,
                    const std::function<void()>& retry = nullptr,
                    std::shared_ptr<LockCheck> check = nullptr,
                    Moving* moving = nullptr) {
    if (paths.empty()) {
        return;
    }
    bool again = false;
    {
        PreviewPause pause;
        bool folders = std::any_of(paths.begin(), paths.end(), IsFolderPath);
        bool single = paths.size() == 1;
        std::wstring name = single
                                ? L"\"" + ShortName(FileNameOf(paths[0]), 60) + L"\""
                                : CountText(static_cast<int>(paths.size()),
                                            L"item", L"items");
        std::vector<filelocks::Program> asked;  // To close, already
        if (!check) {
            check = std::make_shared<LockCheck>();
            check->paths = paths;
            if (!RunLockCheck(check)) {
                return;
            }
        }
        enum Action { Close, EndNow, Recheck, Retry, Skip, Done };
        while (true) {
            if (moving && (!check->held || check->programs.empty())) {
                // If it's stuck without Windows knowing why, Windows' own
                // message is as good as any.
                moving->answer = MoveAnswer::Move;
                return;
            }
            std::vector<filelocks::Program> closable;
            std::vector<filelocks::Program> endable;
            bool explorer = false;
            bool noAccess = false;
            bool leftAlone = false;
            for (const filelocks::Program& program : check->programs) {
                bool before = std::any_of(
                    asked.begin(), asked.end(), [&](const auto& other) {
                        return filelocks::SameProgram(program, other);
                    });
                switch (program.kind) {
                    case filelocks::Kind::Window:
                        closable.push_back(program);
                        if (before) {
                            endable.push_back(program);
                        }
                        break;
                    case filelocks::Kind::NoWindow:
                        endable.push_back(program);
                        break;
                    case filelocks::Kind::Explorer:
                        explorer = true;
                        break;
                    case filelocks::Kind::NoAccess:
                        noAccess = true;
                        break;
                    case filelocks::Kind::Service:
                    case filelocks::Kind::System:
                        leftAlone = true;
                        break;
                    case filelocks::Kind::Self:
                        break;
                }
            }

            std::wstring heading;
            std::wstring body;
            std::vector<DialogButton> buttons;
            std::vector<Action> actions;
            if (check->programs.empty()) {
                bool unsure = check->held || check->failed > 0;
                if (check->held) {
                    heading = name + (single ? L" is in use" : L" are in use");
                    body = check->heldFolder
                               ? L"No program has a file in it open, but one "
                                 L"has the folder itself open, and Windows "
                                 L"doesn't say which. It's often a terminal "
                                 L"that is in this folder."
                               : L"Something has it open, but Windows doesn't "
                                 L"say what.";
                } else if (check->failed > 0) {
                    heading = L"Windows couldn't check " +
                              std::wstring(check->failed == check->files
                                               ? name
                                               : L"some of the files");
                    body = L"No program was found using the others.";
                    if (check->failed == check->files) {
                        body = L"";
                    }
                    body += (body.empty() ? L"" : L" ") +
                            std::wstring(L"Windows error ") +
                            std::to_wstring(check->error) + L".";
                } else {
                    heading = L"No program is using " + name;
                    body = !folders ? L"Nothing on this PC has it open."
                           : check->files == 0
                               ? L"There are no files in it."
                               : L"DualPane checked " +
                                     CountText(static_cast<int>(check->files),
                                               L"file", L"files") +
                                     L".";
                    if (!single && !folders) {
                        body = L"Nothing on this PC has them open.";
                    }
                }
                if (retry && !unsure) {
                    buttons.push_back({kGlyphMove, L"Try again"});
                    actions.push_back(Retry);
                } else if (unsure) {
                    buttons.push_back({kGlyphRefresh, L"Check again"});
                    actions.push_back(Recheck);
                }
            } else {
                size_t count = CountPrograms(check->programs);
                heading = (folders ? L"Files in " + name + L" are open in "
                                   : name + (single ? L" is open in "
                                                    : L" are open in ")) +
                          (count == 1
                               ? ShortName(check->programs[0].name, 60)
                               : CountText(static_cast<int>(count), L"program",
                                           L"programs"));
                body = ProgramLines(check->programs, folders || !single);
                if (moving) {
                    body += single ? L"\n\nIt can't be moved until it's "
                                     L"closed there."
                                   : L"\n\nThey can't be moved until they're "
                                     L"closed there.";
                } else {
                    body +=
                       L"\n\nUntil it's closed there, Windows may not let you "
                       L"move, rename or delete it.";
                }
                if (!closable.empty()) {
                    body += L"\n\nClosing it here closes the whole program, not "
                            L"just this file. It asks about unsaved work "
                            L"first, as when you click its X.";
                }
                if (explorer) {
                    body += L"\n\nDualPane doesn't close Windows Explorer, "
                            L"which also runs the desktop. Close its folder "
                            L"windows, or select another file in them.";
                }
                if (leftAlone) {
                    body += L"\n\nDualPane doesn't close Windows' own programs "
                            L"and services. They often let go by themselves "
                            L"after a moment.";
                }
                if (noAccess) {
                    body += L"\n\nDualPane isn't allowed to close programs "
                            L"that run as administrator or as another user. "
                            L"Close them yourself, then check again.";
                }
                if (!closable.empty()) {
                    buttons.push_back(
                        {moving ? kGlyphMove : kGlyphClose,
                         moving                         ? L"Close and move"
                         : CountPrograms(closable) == 1 ? L"Close program"
                                                        : L"Close programs"});
                    actions.push_back(Close);
                }
                if (!endable.empty()) {
                    buttons.push_back({kGlyphDelete, L"End now..."});
                    actions.push_back(EndNow);
                }
                if (buttons.size() < 2) {
                    buttons.push_back({kGlyphRefresh, L"Check again"});
                    actions.push_back(Recheck);
                }
            }
            if (check->limited) {
                body += L"\n\nThere are more files in it: only the first " +
                        std::to_wstring(kLocksMaxFiles) + L" were checked.";
            }
            if (std::any_of(paths.begin(), paths.end(), IsNetworkPath)) {
                body += L"\n\nIt's on a network drive. Windows can't say "
                        L"whether another computer has it open.";
            }
            if (moving && moving->others) {
                buttons.push_back({kGlyphForward, L"Move the rest"});
                actions.push_back(Skip);
            }
            if (moving) {
                buttons.push_back({kGlyphClose, L"Cancel"});
            } else {
                buttons.push_back({kGlyphCheck, L"Done"});
            }
            actions.push_back(Done);

            MessageDialog dialog;
            dialog.heading = heading;
            dialog.body = body;
            dialog.buttons = buttons;
            dialog.width = moving ? 580 : 480;
            // Closing lets the user save first, so it's safe to suggest.
            dialog.defaultButton = moving && actions[0] == Close
                                       ? 0
                                       : static_cast<int>(actions.size()) - 1;
            int answer = ShowMessageDialog(dialog);
            Action action = answer < 0 ? Done : actions[answer];
            if (action == Skip) {
                moving->answer = MoveAnswer::Skip;
                return;
            }
            if (action == Done) {
                break;
            }
            if (action == Retry) {
                again = true;
                break;
            }
            if (action == Close) {
                asked.insert(asked.end(), closable.begin(), closable.end());
                RunFileTask(
                    L"Waiting for it to close", 0,
                    [closable, paths, move = moving != nullptr](FileTask& task) {
                        std::function<bool()> free;
                        if (move) {
                            free = [&paths] {
                                return std::none_of(paths.begin(), paths.end(),
                                                    filelocks::IsHeld);
                            };
                        }
                        filelocks::AskToClose(closable, task.cancel, 120000,
                                              free);
                    },
                    moving ? L"If the program asks whether to save your work, "
                             L"answer it first. The move goes on once it's "
                             L"closed."
                           : L"If the program asks whether to save your work, "
                             L"answer it first. To keep it open after all, "
                             L"choose Stop waiting.",
                    L"Stop waiting");
            } else if (action == EndNow) {
                EndPrograms(endable);
            }
            if (!RunLockCheck(check)) {
                break;
            }
        }
    }
    if (again && retry) {
        retry();
    }
}

void OfferWhatsUsing(const std::vector<std::wstring>& paths,
                     const std::function<void()>& retry) {
    // Most of the time everything worked, or the user chose to skip items:
    // only go on for what is still there and can't be moved.
    std::vector<std::wstring> stuck;
    for (const std::wstring& path : paths) {
        DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            continue;
        }
        PCWSTR extension = PathFindExtensionW(path.c_str());
        // Windows doesn't call running programs "in use", and a folder is
        // stuck because of what's in it.
        if ((attributes & FILE_ATTRIBUTE_DIRECTORY) || filelocks::IsHeld(path) ||
            _wcsicmp(extension, L".exe") == 0 ||
            _wcsicmp(extension, L".dll") == 0) {
            stuck.push_back(path);
        }
    }
    if (stuck.empty()) {
        return;
    }
    auto check = std::make_shared<LockCheck>();
    check->paths = stuck;
    {
        PreviewPause pause;
        if (!RunLockCheck(check)) {
            return;
        }
    }
    if (!check->programs.empty() || check->held) {
        ShowWhatsUsing(stuck, retry, check);
    }
}

bool FreeForMove(const std::vector<std::wstring>& paths,
                 std::set<std::wstring>& skip) {
    struct State {
        std::vector<std::wstring> paths;
        std::vector<std::wstring> held;  // Files, also inside folders
        std::set<std::wstring> items;    // The items they're in
    };
    auto state = std::make_shared<State>();
    state->paths = paths;
    bool done = RunFileTask(
        L"Getting ready to move", 0,
        [state](FileTask& task) {
            for (const std::wstring& path : state->paths) {
                if (task.cancel) {
                    return;
                }
                std::vector<std::wstring> files;
                if (!IsFolderPath(path)) {
                    files.push_back(path);
                } else if (!IsNetworkPath(path)) {  // Slow to look through
                    bool limited = false;
                    files = FilesInside({path}, task.cancel, limited);
                }
                for (const std::wstring& file : files) {
                    if (task.cancel) {
                        return;
                    }
                    if (filelocks::IsHeld(file)) {
                        state->held.push_back(file);
                        state->items.insert(path);
                    }
                }
            }
        },
        L"Checking whether any of the files are in use...");
    if (!done) {
        return false;
    }
    if (state->held.empty()) {
        return true;
    }
    auto check = std::make_shared<LockCheck>();
    check->paths = state->held;
    if (!RunLockCheck(check)) {
        return false;
    }
    Moving moving;
    moving.others = state->items.size() < paths.size();
    ShowWhatsUsing(state->held, nullptr, check, &moving);
    if (moving.answer == MoveAnswer::Skip) {
        skip = state->items;
    }
    return moving.answer != MoveAnswer::Cancel;
}

void AddLocksMenu(HMENU menu, const std::vector<std::wstring>& paths) {
    // Not for whole drives.
    if (paths.empty() ||
        std::any_of(paths.begin(), paths.end(), [](const std::wstring& path) {
            return path.size() <= 3 || path.back() == L'\\';
        })) {
        return;
    }
    AddCompactCommand(menu, kLocksShow,
                      paths.size() > 1         ? L"What's using these items?"
                      : IsFolderPath(paths[0]) ? L"What's using this folder?"
                                               : L"What's using this file?",
                      kGlyphLock);
}

bool HandleLocksCommand(UINT command, const std::vector<std::wstring>& paths) {
    if (command != kLocksShow) {
        return false;
    }
    ShowWhatsUsing(paths);
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// Finding duplicate files (comparing them is in duplicates.h)
//
// Lists identical files in a folder, or in both panes, and moves the copies
// the user picks to the Recycle Bin. At least one file of each group always
// stays, and nothing is picked until the user does.

constexpr UINT kDuplicatesFind = 0x7600;
constexpr WCHAR kDuplicatesClass[] = L"DualPaneDuplicates";

enum : int {
    ID_DUPLICATES_SELECT = 4201,
    ID_DUPLICATES_DELETE,
    ID_DUPLICATES_CLOSE,
};

struct DuplicateSearch {
    std::vector<std::wstring> folders;
    std::vector<std::wstring> single;  // Files to compare besides those
    std::wstring target;  // If set, only look for copies of this file
    std::vector<std::wstring> avoid;  // Windows' and programs' own folders
    duplicates::Result result;
    size_t files = 0;
};

struct DuplicatesDialog {
    struct Row {
        int group;
        int file;  // -1 for the line above a group
    };
    HWND window = nullptr;
    HWND list = nullptr;
    HWND select = nullptr;
    HWND remove = nullptr;
    HWND close = nullptr;
    HFONT headingFont = nullptr;
    RECT headingRect = {};
    RECT hintRect = {};
    RECT summaryRect = {};
    std::wstring heading;
    std::wstring summary;
    const std::vector<std::wstring>* folders = nullptr;
    std::wstring target;
    const std::vector<duplicates::Group>* groups = nullptr;
    std::vector<std::vector<bool>>* chosen = nullptr;
    std::vector<Row> rows;
    bool done = false;
    bool apply = false;
    WCHAR text[1024] = {};
};

std::wstring FolderOf(const std::wstring& path) {
    return path.substr(0, path.find_last_of(L'\\'));
}

void UpdateDuplicates(DuplicatesDialog& dialog, bool lastCopy = false) {
    int count = 0;
    ULONGLONG bytes = 0;
    for (size_t i = 0; i < dialog.groups->size(); i++) {
        int chosen = static_cast<int>(std::count((*dialog.chosen)[i].begin(),
                                                 (*dialog.chosen)[i].end(), true));
        count += chosen;
        bytes += chosen * (*dialog.groups)[i].size;
    }
    if (count == 0) {
        dialog.summary = L"Check the copies you don't need, or use Select. "
                         L"Nothing is selected yet.";
    } else {
        dialog.summary = CountText(count, L"file", L"files") + L" selected, " +
                         FormatBytes(bytes) + L".";
    }
    if (lastCopy) {
        dialog.summary = L"One copy of each file always stays. " +
                         (count ? dialog.summary : L"");
        MessageBeep(MB_ICONINFORMATION);
    }
    EnableWindow(dialog.remove, count > 0);
    InvalidateRect(dialog.list, nullptr, FALSE);
    InvalidateRect(dialog.window, &dialog.summaryRect, FALSE);
}

void ToggleDuplicate(DuplicatesDialog& dialog, int index) {
    if (index < 0 || index >= static_cast<int>(dialog.rows.size()) ||
        dialog.rows[index].file < 0) {
        return;
    }
    std::vector<bool>& chosen = (*dialog.chosen)[dialog.rows[index].group];
    int file = dialog.rows[index].file;
    chosen[file] = !chosen[file];
    bool all = std::find(chosen.begin(), chosen.end(), false) == chosen.end();
    if (all) {
        chosen[file] = false;
    }
    UpdateDuplicates(dialog, all);
}

// Ticks every copy but one in each group: the one `better` likes best.
void ChooseDuplicates(
    DuplicatesDialog& dialog,
    const std::function<bool(const duplicates::Item&, const duplicates::Item&)>&
        better) {
    for (size_t i = 0; i < dialog.groups->size(); i++) {
        const auto& files = (*dialog.groups)[i].files;
        size_t keep = 0;
        for (size_t j = 1; j < files.size(); j++) {
            if (better(files[j], files[keep])) {
                keep = j;
            }
        }
        for (size_t j = 0; j < files.size(); j++) {
            (*dialog.chosen)[i][j] = j != keep;
        }
    }
}

// Ticks the copies in one folder that are also somewhere else.
void ChooseDuplicatesIn(DuplicatesDialog& dialog, const std::wstring& folder) {
    for (size_t i = 0; i < dialog.groups->size(); i++) {
        const auto& files = (*dialog.groups)[i].files;
        bool elsewhere =
            std::any_of(files.begin(), files.end(), [&](const auto& file) {
                return !duplicates::IsWithin(file.path, folder);
            });
        for (size_t j = 0; j < files.size(); j++) {
            (*dialog.chosen)[i][j] =
                elsewhere && duplicates::IsWithin(files[j].path, folder);
        }
    }
}

void ShowDuplicatesSelectMenu(DuplicatesDialog& dialog) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 1, L"All but the newest of each");
    AppendMenuW(menu, MF_STRING, 2, L"All but the oldest of each");
    if (!dialog.target.empty()) {
        AppendMenuW(menu, MF_STRING, 4, L"All but the file you right-clicked");
    }
    if (dialog.folders->size() > 1 && dialog.folders->size() <= 10) {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        for (size_t i = 0; i < dialog.folders->size(); i++) {
            std::wstring label =
                L"Copies in " + ShortName((*dialog.folders)[i], 60);
            for (size_t at = 0;
                 (at = label.find(L'&', at)) != std::wstring::npos; at += 2) {
                label.insert(at, 1, L'&');
            }
            AppendMenuW(menu, MF_STRING, 10 + i, label.c_str());
        }
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 3, L"None");
    RECT rc;
    GetWindowRect(dialog.select, &rc);
    TPMPARAMS params = {sizeof(params), rc};
    UINT command = TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_VERTICAL,
        rc.left, rc.bottom, dialog.window, &params);
    DestroyMenu(menu);
    if (command == 0) {
        return;
    }
    if (command == 1) {
        ChooseDuplicates(dialog, [](const auto& a, const auto& b) {
            return a.modified > b.modified;
        });
    } else if (command == 2) {
        ChooseDuplicates(dialog, [](const auto& a, const auto& b) {
            return a.modified < b.modified;
        });
    } else if (command == 3) {
        for (auto& chosen : *dialog.chosen) {
            chosen.assign(chosen.size(), false);
        }
    } else if (command == 4) {
        ChooseDuplicates(dialog, [&](const auto& a, const auto&) {
            return a.path == dialog.target;
        });
    } else if (command >= 10) {
        ChooseDuplicatesIn(dialog, (*dialog.folders)[command - 10]);
    }
    UpdateDuplicates(dialog);
}

LRESULT CALLBACK DuplicatesWndProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                                   LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog = reinterpret_cast<DuplicatesDialog*>(
        GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            FillRect(dc, &rc, g.barBrush);
            SetBkMode(dc, TRANSPARENT);
            UINT line = DT_LEFT | DT_SINGLELINE | DT_VCENTER |
                        DT_END_ELLIPSIS | DT_NOPREFIX;
            SetTextColor(dc, g.colors.text);
            HGDIOBJ oldFont = SelectObject(dc, dialog->headingFont);
            DrawTextW(dc, dialog->heading.c_str(), -1, &dialog->headingRect,
                      line);
            SelectObject(dc, g.textFont);
            DrawTextW(dc, dialog->summary.c_str(), -1, &dialog->summaryRect,
                      line);
            SetTextColor(dc, g.colors.subtle);
            DrawTextW(dc,
                      L"The files in each group are identical. Double-click "
                      L"one to open it.",
                      -1, &dialog->hintRect, line);
            SelectObject(dc, oldFont);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_DRAWITEM:
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        case WM_NOTIFY: {
            auto* header = reinterpret_cast<NMHDR*>(lParam);
            if (header->hwndFrom != dialog->list) {
                break;
            }
            if (header->code == LVN_GETDISPINFOW) {
                auto* info = reinterpret_cast<NMLVDISPINFOW*>(lParam);
                int index = info->item.iItem;
                if (!(info->item.mask & LVIF_TEXT) || index < 0 ||
                    index >= static_cast<int>(dialog->rows.size())) {
                    return 0;
                }
                const DuplicatesDialog::Row& row = dialog->rows[index];
                const duplicates::Group& group = (*dialog->groups)[row.group];
                std::wstring text;
                if (row.file < 0) {
                    if (info->item.iSubItem == 1) {
                        text = CountText(static_cast<int>(group.files.size()),
                                         L"copy", L"copies") +
                               L", " + FormatBytes(group.size) + L" each";
                    }
                } else {
                    const duplicates::Item& file = group.files[row.file];
                    switch (info->item.iSubItem) {
                        case 0:  // For screen readers; drawn as a box
                            text = (*dialog->chosen)[row.group][row.file]
                                       ? L"Selected"
                                       : L"Not selected";
                            break;
                        case 1:
                            text = FileNameOf(file.path);
                            break;
                        case 2:
                            text = FolderOf(file.path);
                            break;
                        case 3:
                            text = FormatFileTime(file.modified);
                            break;
                    }
                }
                lstrcpynW(dialog->text, text.c_str(), ARRAYSIZE(dialog->text));
                info->item.pszText = dialog->text;
                return 0;
            }
            if (header->code == NM_CLICK || header->code == NM_DBLCLK) {
                auto* click = reinterpret_cast<NMITEMACTIVATE*>(lParam);
                if (click->iSubItem == 0) {  // Quick clicks count too
                    ToggleDuplicate(*dialog, click->iItem);
                } else if (header->code == NM_DBLCLK && click->iItem >= 0 &&
                           click->iItem <
                               static_cast<int>(dialog->rows.size())) {
                    const auto& row = dialog->rows[click->iItem];
                    if (row.file >= 0) {
                        ShellExecuteW(hWnd, nullptr,
                                      (*dialog->groups)[row.group]
                                          .files[row.file]
                                          .path.c_str(),
                                      nullptr, nullptr, SW_SHOWNORMAL);
                    }
                }
                return 0;
            }
            if (header->code == LVN_KEYDOWN) {
                auto* key = reinterpret_cast<NMLVKEYDOWN*>(lParam);
                if (key->wVKey == VK_SPACE) {
                    ToggleDuplicate(*dialog, ListView_GetNextItem(
                                                 dialog->list, -1, LVNI_FOCUSED));
                }
                return 0;
            }
            if (header->code == NM_CUSTOMDRAW) {
                auto* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(lParam);
                size_t index = draw->nmcd.dwItemSpec;
                switch (draw->nmcd.dwDrawStage) {
                    case CDDS_PREPAINT:
                        return CDRF_NOTIFYITEMDRAW;
                    case CDDS_ITEMPREPAINT:
                        return CDRF_NOTIFYSUBITEMDRAW;
                    case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
                        if (index >= dialog->rows.size()) {
                            return CDRF_DODEFAULT;
                        }
                        const auto& row = dialog->rows[index];
                        if (row.file < 0) {
                            draw->clrText = g.colors.accent;
                            SelectObject(draw->nmcd.hdc, g.boldFont);
                            return CDRF_NEWFONT;
                        }
                        draw->clrText = g.colors.text;
                        SelectObject(draw->nmcd.hdc, g.textFont);
                        if (draw->iSubItem != 0) {
                            return CDRF_NEWFONT;
                        }
                        RECT box = {};
                        ListView_GetSubItemRect(
                            dialog->list, static_cast<int>(index), 0,
                            LVIR_LABEL, &box);
                        box.left = 0;
                        bool ticked = (*dialog->chosen)[row.group][row.file];
                        FillRect(draw->nmcd.hdc, &box, g.editBrush);
                        SetBkMode(draw->nmcd.hdc, TRANSPARENT);
                        DrawGlyph(draw->nmcd.hdc,
                                  ticked ? kGlyphCheckboxChecked
                                         : kGlyphCheckbox,
                                  g.iconFont, box,
                                  ticked ? g.colors.accent : g.colors.subtle);
                        return CDRF_SKIPDEFAULT;
                    }
                }
            }
            break;
        }
        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED) {
                if (LOWORD(wParam) == ID_DUPLICATES_SELECT) {
                    ShowDuplicatesSelectMenu(*dialog);
                } else if (LOWORD(wParam) == ID_DUPLICATES_DELETE) {
                    dialog->apply = true;
                    dialog->done = true;
                } else if (LOWORD(wParam) == ID_DUPLICATES_CLOSE) {
                    dialog->done = true;
                }
                return 0;
            }
            break;
        case WM_CLOSE:
            dialog->done = true;
            return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// Shows the groups. Returns true if the ticked files should go.
bool ShowDuplicatesList(const std::vector<std::wstring>& folders,
                        const std::vector<duplicates::Group>& groups,
                        std::vector<std::vector<bool>>& chosen,
                        const std::wstring& leftOut,
                        const std::wstring& target) {
    DuplicatesDialog dialog;
    dialog.target = target;
    dialog.folders = &folders;
    dialog.groups = &groups;
    dialog.chosen = &chosen;
    int extra = 0;
    ULONGLONG wasted = 0;
    for (size_t i = 0; i < groups.size(); i++) {
        dialog.rows.push_back({static_cast<int>(i), -1});
        for (size_t j = 0; j < groups[i].files.size(); j++) {
            dialog.rows.push_back({static_cast<int>(i), static_cast<int>(j)});
        }
        extra += static_cast<int>(groups[i].files.size()) - 1;
        wasted += groups[i].size * (groups[i].files.size() - 1);
    }
    dialog.heading = CountText(extra, L"extra copy", L"extra copies") +
                     (extra == 1 ? L" takes up " : L" take up ") +
                     FormatBytes(wasted);

    LOGFONTW headingFont = {};
    GetObjectW(g.textFont, sizeof(headingFont), &headingFont);
    headingFont.lfHeight = headingFont.lfHeight * 4 / 3;
    headingFont.lfWeight = FW_SEMIBOLD;
    dialog.headingFont = CreateFontIndirectW(&headingFont);

    RECT owner;
    GetWindowRect(g.main, &owner);
    int margin = S(24);
    int buttonHeight = S(34);
    int width = std::max(S(700), std::min(S(980), static_cast<int>(
                                                      owner.right - owner.left) -
                                                      S(80)));
    int inner = width - 2 * margin;
    int y = margin;
    dialog.headingRect = {margin, y, width - margin, y + S(32)};
    y += S(34);
    dialog.hintRect = {margin, y, width - margin, y + S(24)};
    y += S(34);
    int listTop = y;
    int listHeight = std::max(
        S(240),
        std::min(S(460),
                 static_cast<int>(owner.bottom - owner.top) - S(300)));
    y += listHeight + S(10);
    dialog.summaryRect = {margin, y, width - margin, y + S(24)};
    y += S(36);
    int buttonsTop = y;
    y += buttonHeight + margin;

    RECT frame = {0, 0, width, y};
    AdjustWindowRectExForDpi(&frame, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE,
                             WS_EX_DLGMODALFRAME, g.dpi);
    int frameWidth = frame.right - frame.left;
    int frameHeight = frame.bottom - frame.top;
    int x = owner.left + (owner.right - owner.left - frameWidth) / 2;
    int top = owner.top + (owner.bottom - owner.top - frameHeight) / 3;
    dialog.window = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kDuplicatesClass,
        L"Duplicate files",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, x,
        std::max(static_cast<int>(owner.top), top), frameWidth, frameHeight,
        g.main, nullptr, g.instance, &dialog);
    if (!dialog.window) {
        DeleteObject(dialog.headingFont);
        return false;
    }
    StyleDialogWindow(dialog.window, false);

    dialog.list = CreateWindowExW(
        0, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA |
            LVS_NOSORTHEADER | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        margin, listTop, inner, listHeight, dialog.window, nullptr, g.instance,
        nullptr);
    ListView_SetExtendedListViewStyle(
        dialog.list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SendMessageW(dialog.list, WM_SETFONT, reinterpret_cast<WPARAM>(g.textFont),
                 FALSE);
    StyleList(dialog.list);
    // An empty picture this tall makes the rows taller.
    HIMAGELIST spacer = ImageList_Create(1, S(26), ILC_COLOR32, 1, 1);
    ListView_SetImageList(dialog.list, spacer, LVSIL_SMALL);
    int rest = inner - S(40) - S(150) - S(24);
    PCWSTR columnNames[] = {L"", L"Name", L"Folder", L"Date modified"};
    int columnWidths[] = {S(40), rest * 9 / 20, rest - rest * 9 / 20, S(150)};
    for (int i = 0; i < 4; i++) {
        LVCOLUMNW column = {};
        column.mask = LVCF_TEXT | LVCF_WIDTH;
        column.pszText = const_cast<PWSTR>(columnNames[i]);
        column.cx = columnWidths[i];
        ListView_InsertColumn(dialog.list, i, &column);
    }
    ListView_SetItemCountEx(dialog.list, static_cast<int>(dialog.rows.size()),
                            0);

    dialog.select = CreateButton(dialog.window, ID_DUPLICATES_SELECT,
                                 kGlyphCheckboxChecked, L"Select...", nullptr);
    dialog.remove = CreateButton(dialog.window, ID_DUPLICATES_DELETE,
                                 kGlyphDelete, L"Move to Recycle Bin", nullptr);
    dialog.close = CreateButton(dialog.window, ID_DUPLICATES_CLOSE, kGlyphClose,
                                L"Close", nullptr);
    SetPropW(dialog.remove, L"primary", reinterpret_cast<HANDLE>(1));
    int selectWidth = std::max(LabelButtonWidth(dialog.select), S(90));
    int removeWidth = LabelButtonWidth(dialog.remove);
    int closeWidth = std::max(LabelButtonWidth(dialog.close), S(90));
    int right = width - margin;
    SetWindowPos(dialog.select, dialog.list, margin, buttonsTop, selectWidth,
                 buttonHeight, SWP_NOACTIVATE);
    SetWindowPos(dialog.remove, dialog.select,
                 right - closeWidth - S(8) - removeWidth, buttonsTop,
                 removeWidth, buttonHeight, SWP_NOACTIVATE);
    SetWindowPos(dialog.close, dialog.remove, right - closeWidth, buttonsTop,
                 closeWidth, buttonHeight, SWP_NOACTIVATE);
    for (HWND button : {dialog.select, dialog.remove, dialog.close}) {
        SetWindowLongPtrW(button, GWL_STYLE,
                          GetWindowLongPtrW(button, GWL_STYLE) | WS_TABSTOP);
    }
    UpdateDuplicates(dialog);
    if (!leftOut.empty()) {
        dialog.summary += L"  " + leftOut;
    }

    EnableWindow(g.main, FALSE);
    ShowWindow(dialog.window, SW_SHOW);
    SetFocus(dialog.list);

    MSG msg = {};
    bool quit = false;
    while (!dialog.done) {
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {
            quit = true;
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            dialog.done = true;
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            GetParent(msg.hwnd) == dialog.window && msg.hwnd != dialog.list) {
            SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
            continue;
        }
        if (IsDialogMessageW(dialog.window, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    EnableWindow(g.main, TRUE);
    DestroyWindow(dialog.window);
    DeleteObject(dialog.headingFont);
    SetActiveWindow(g.main);
    if (quit) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        return false;
    }
    return dialog.apply;
}

// Moves the ticked files to the Recycle Bin. Takes what is gone out of the
// groups. Returns false to stop there. With `photos`, the files are photos that
// look alike rather than copies.
bool RemoveDuplicates(std::vector<duplicates::Group>& groups,
                      std::vector<std::vector<bool>>& chosen,
                      bool photos = false) {
    std::vector<std::wstring> recycle;
    std::vector<std::wstring> forGood;
    size_t picked = 0;
    ULONGLONG freed = 0;
    int gone = 0;
    std::vector<std::wstring> stuck;
    size_t safeCount = 0;
    {
        PreviewPause pause;  // A file in the preview can't be deleted
        std::vector<std::unique_ptr<duplicates::Keeper>> keepers;
        std::vector<duplicates::Item> safe =
            duplicates::SafeToDelete(groups, chosen, keepers);
        safeCount = safe.size();
        for (const auto& group : chosen) {
            picked += std::count(group.begin(), group.end(), true);
        }
        for (const duplicates::Item& item : safe) {
            (duplicates::HasRecycleBin(item.path) ? recycle : forGood).push_back(item.path);
        }
        if (!forGood.empty()) {
            std::wstring count = CountText(static_cast<int>(forGood.size()),
                                           L"file", L"files");
            std::vector<DialogButton> buttons;
            buttons.push_back({kGlyphDelete, L"Delete for good"});
            if (!recycle.empty()) {
                buttons.push_back({0, L"Skip those"});
            }
            buttons.push_back({0, L"Cancel"});
            int answer = ShowMessage(
                L"There's no Recycle Bin for " + count,
                L"Network drives and USB sticks don't have one. If you delete " +
                    std::wstring(forGood.size() == 1 ? L"it" : L"them") +
                    L", you can't get " +
                    (forGood.size() == 1 ? L"it" : L"them") +
                    (photos ? L" back. One photo of each group stays."
                            : L" back. One copy of each file stays.") +
                    L"\n\n\u2022 " +
                    ShortName(forGood[0], 70) +
                    (forGood.size() > 1
                         ? L"\n\u2022 " + std::to_wstring(forGood.size() - 1) +
                               L" more"
                         : L""),
                buttons, static_cast<int>(buttons.size()) - 1);
            if (answer < 0 || answer == static_cast<int>(buttons.size()) - 1) {
                return true;  // Back to the list
            }
            if (answer == 1) {
                forGood.clear();
            }
        }
        duplicates::DeleteFiles(g.main, recycle, true);
        duplicates::DeleteFiles(g.main, forGood, false);
        for (const std::vector<std::wstring>* list : {&recycle, &forGood}) {
            for (const std::wstring& path : *list) {
                if (!duplicates::IsGone(path)) {
                    stuck.push_back(path);
                }
            }
        }
    }

    // Leave out what is gone, and groups with a single file left.
    std::vector<duplicates::Group> left;
    std::vector<std::vector<bool>> leftChosen;
    std::set<std::wstring> tried(recycle.begin(), recycle.end());
    tried.insert(forGood.begin(), forGood.end());
    for (duplicates::Group& group : groups) {
        duplicates::Group rest;
        rest.size = group.size;
        for (duplicates::Item& file : group.files) {
            if (!duplicates::IsGone(file.path)) {
                rest.files.push_back(std::move(file));
            } else if (tried.count(file.path)) {
                gone++;
                freed += file.size;
            }
        }
        if (rest.files.size() > 1) {
            leftChosen.push_back(std::vector<bool>(rest.files.size(), false));
            left.push_back(std::move(rest));
        }
    }
    groups = std::move(left);
    chosen = std::move(leftChosen);

    OfferWhatsUsing(stuck, nullptr);

    std::wstring heading;
    std::wstring body;
    if (gone == 0) {
        heading = L"No files were removed";
    } else if (forGood.empty()) {
        heading = CountText(gone, photos ? L"photo is" : L"copy is",
                            photos ? L"photos are" : L"copies are") +
                  L" in the Recycle Bin";
        body = L"Empty the Recycle Bin to free " + FormatBytes(freed) +
               L". Until then you can restore " +
               (gone == 1 ? L"it" : L"them") + L" from there.";
    } else {
        heading = CountText(gone, photos ? L"photo was" : L"copy was",
                            photos ? L"photos were" : L"copies were") +
                  L" removed";
        body = FormatBytes(freed) + L" in all.";
    }
    if (picked > safeCount) {
        body += (body.empty() ? L"" : L"\n\n") +
                CountText(static_cast<int>(picked - safeCount), L"file",
                          L"files") +
                L" stayed, because a file changed since the search or the " +
                (photos ? L"photo" : L"copy") + L" to keep is in use.";
    }
    if (groups.empty()) {
        ShowMessage(heading, body, {{kGlyphCheck, L"Done"}});
        return false;
    }
    body += (body.empty() ? L"" : L"\n\n") +
            CountText(static_cast<int>(groups.size()), L"group", L"groups") +
            (photos ? L" of similar photos left." : L" of duplicates left.");
    return ShowMessage(heading, body,
                       {{kGlyphBack, photos ? L"Back to the photos"
                                            : L"Back to the list"},
                        {kGlyphCheck, L"Done"}},
                       1) == 0;
}

// Windows' and programs' own files: they need their copies.
std::vector<std::wstring> ProgramFolders() {
    std::vector<std::wstring> folders;
    for (const KNOWNFOLDERID* id :
         {&FOLDERID_Windows, &FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86,
          &FOLDERID_ProgramFilesX64, &FOLDERID_ProgramData}) {
        std::wstring path = KnownFolderPath(*id);
        if (!path.empty()) {
            folders.push_back(path);
        }
    }
    return folders;
}

// The files to compare. Leaves out hidden files and folders (such as AppData
// and .git), which programs look after themselves.
std::vector<duplicates::Item> ListForDuplicates(const DuplicateSearch& search,
                                                const std::atomic<bool>& cancel) {
    std::vector<duplicates::Item> items;
    for (const std::wstring& path : search.single) {
        WIN32_FILE_ATTRIBUTE_DATA data = {};
        if (cancel ||
            !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) ||
            ((data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) &&
             path != search.target)) {
            continue;
        }
        items.push_back(
            {path,
             (static_cast<uint64_t>(data.nFileSizeHigh) << 32) |
                 data.nFileSizeLow,
             FileTimeValue(data.ftLastWriteTime), data.dwFileAttributes});
    }
    std::set<std::wstring> known;  // Not to list one twice
    for (const std::wstring& path : search.single) {
        known.insert(LowerCase(path));
    }
    std::deque<std::wstring> folders(search.folders.begin(),
                                     search.folders.end());
    while (!folders.empty() && !cancel) {
        std::wstring folder = std::move(folders.front());
        folders.pop_front();
        std::vector<DirEntry> entries;
        ListFolder(folder, entries);
        if (folder.back() != L'\\') {
            folder += L'\\';
        }
        for (const DirEntry& entry : entries) {
            if ((entry.attributes & FILE_ATTRIBUTE_HIDDEN) ||
                entry.name == L".git") {
                continue;
            }
            std::wstring path = folder + entry.name;
            if (!entry.isFolder) {
                if (!known.empty() && known.count(LowerCase(path))) {
                    continue;
                }
                items.push_back(
                    {std::move(path), entry.size, entry.modified,
                     entry.attributes});
            } else if (std::none_of(search.avoid.begin(), search.avoid.end(),
                                    [&](const std::wstring& avoid) {
                                        return duplicates::IsWithin(path, avoid);
                                    })) {
                folders.push_back(std::move(path));
            }
        }
    }
    return items;
}

// Says so if a place to look in belongs to Windows or programs.
bool RefuseProgramFolders(const DuplicateSearch& search,
                          const std::wstring& heading) {
    std::set<std::wstring> places(search.folders.begin(), search.folders.end());
    for (const std::wstring& file : search.single) {
        places.insert(FolderOf(file));
    }
    for (const std::wstring& folder : places) {
        for (const std::wstring& avoid : search.avoid) {
            if (duplicates::IsWithin(folder, avoid)) {
                ShowMessage(heading,
                            L"\"" + ShortName(folder, 70) +
                                L"\" belongs to Windows or your programs. They "
                                L"need their files, even if there are several "
                                L"copies.",
                            {{0, L"OK"}});
                return true;
            }
        }
    }
    return false;
}

// Compares the files in these folders and these single files with each other.
// With a target, only finds the copies of that one.
void FindDuplicatesIn(const std::vector<std::wstring>& folders,
                      const std::vector<std::wstring>& files = {},
                      const std::wstring& target = L"") {
    auto search = std::make_shared<DuplicateSearch>();
    search->folders = duplicates::SeparateFolders(folders);
    search->single = files;
    search->target = target;
    search->avoid = ProgramFolders();
    if (RefuseProgramFolders(*search,
                             L"DualPane doesn't look for duplicates there")) {
        return;
    }
    bool finished = RunFileTask(
        L"Looking for duplicates", 0,
        [search](FileTask& task) {
            std::vector<duplicates::Item> items =
                ListForDuplicates(*search, task.cancel);
            search->files = items.size();
            if (!search->target.empty()) {
                uint64_t size = 0;
                for (const duplicates::Item& item : items) {
                    if (item.path == search->target) {
                        size = item.size;
                    }
                }
                std::erase_if(items, [size](const duplicates::Item& item) {
                    return item.size != size;
                });
            }
            search->result = duplicates::Find(
                items, task.cancel,
                {[&task](uint64_t total) { task.total = total; },
                 [&task](uint64_t bytes) { task.Add(bytes); }});
        },
        L"Comparing files. Large folders can take a few minutes...");
    if (!finished) {
        return;
    }

    std::wstring leftOut;
    if (search->result.onlineOnly) {
        leftOut = CountText(static_cast<int>(search->result.onlineOnly),
                            L"online-only file was", L"online-only files were") +
                  L" left out.";
    }
    if (search->result.unreadable) {
        leftOut += (leftOut.empty() ? L"" : L" ") +
                   CountText(static_cast<int>(search->result.unreadable),
                             L"file", L"files") +
                   L" couldn't be read.";
    }
    std::vector<duplicates::Group> groups = std::move(search->result.groups);
    if (!target.empty()) {
        std::erase_if(groups, [&](const duplicates::Group& group) {
            return std::none_of(
                group.files.begin(), group.files.end(),
                [&](const auto& file) { return file.path == target; });
        });
    }
    if (groups.empty()) {
        std::wstring body = L"DualPane looked at " +
                            CountText(static_cast<int>(search->files), L"file",
                                      L"files") +
                            L".";
        if (!target.empty()) {
            body = L"DualPane looked in \"" +
                   ShortName(folders.empty() ? FolderOf(target) : folders[0],
                             60) +
                   L"\" and the folders inside it. It compares what's in the "
                   L"files, not their names.";
        }
        ShowMessage(target.empty() ? L"No duplicates found"
                                   : L"No copies of \"" +
                                         ShortName(FileNameOf(target), 50) +
                                         L"\" found",
                    leftOut.empty() ? body : body + L" " + leftOut,
                    {{kGlyphCheck, L"Done"}});
        return;
    }
    std::vector<std::vector<bool>> chosen;
    for (const duplicates::Group& group : groups) {
        chosen.push_back(std::vector<bool>(group.files.size(), false));
    }
    while (ShowDuplicatesList(search->folders, groups, chosen, leftOut,
                              target) &&
           RemoveDuplicates(groups, chosen)) {
        leftOut.clear();
    }
}

// Asks whether to look in the open folder or in both panes'. `what` is what's
// looked for. Returns false if the user doesn't want to after all.
bool AskWhereToLook(const std::wstring& heading,
                    const std::wstring& what,
                    std::vector<std::wstring>& folders) {
    std::wstring here = TerminalFolder(ActivePane());
    std::wstring there = TerminalFolder(OtherPane());
    if (here.empty()) {
        here.swap(there);
    }
    if (here.empty()) {
        ShowMessage(L"Open a folder first",
                    L"DualPane looks for " + what +
                        L" in the folder that is open in a pane.",
                    {{0, L"OK"}});
        return false;
    }
    bool both = !there.empty() &&
                duplicates::SeparateFolders({here, there}).size() > 1;
    std::wstring body = L"This folder:\n" + ShortName(here, 70);
    std::vector<DialogButton> buttons = {{kGlyphSearch, L"This folder"}};
    if (both) {
        body += L"\n\nOther pane:\n" + ShortName(there, 70);
        buttons.push_back({kGlyphSwap, L"Both panes"});
    }
    body += L"\n\nDualPane also looks in the folders inside. You choose what to "
            L"remove afterwards, and one of each always stays.";
    buttons.push_back({kGlyphClose, L"Cancel"});
    int answer = ShowMessage(heading, body, buttons, 0);
    if (answer == 0) {
        folders = {here};
    } else if (both && answer == 1) {
        folders = {here, there};
    }
    return !folders.empty();
}

// From the ... menu: asks where to look.
void ShowFindDuplicates() {
    Pane* pane = ActivePane();
    std::vector<std::wstring> folders;
    if (AskWhereToLook(L"Find duplicate files", L"duplicates", folders)) {
        FindDuplicatesIn(folders);
    }
    FocusView(pane);
}

void AddDuplicatesMenu(HMENU menu, const std::vector<std::wstring>& paths) {
    if (paths.empty()) {
        return;
    }
    AddCompactCommand(menu, kDuplicatesFind,
                      paths.size() > 1         ? L"Find duplicates in these"
                      : IsFolderPath(paths[0]) ? L"Find duplicates in it"
                                               : L"Find copies of this file",
                      kGlyphCopy);
}

// Hidden folders in a larger selection are left out.
void SplitSelection(const std::vector<std::wstring>& paths,
                    std::vector<std::wstring>& folders,
                    std::vector<std::wstring>& files) {
    for (const std::wstring& path : paths) {
        DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            continue;
        }
        if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            files.push_back(path);
        } else if (paths.size() == 1 || path.size() <= 3 ||
                   (!(attributes & FILE_ATTRIBUTE_HIDDEN) &&
                    FileNameOf(path) != L".git")) {
            folders.push_back(path);
        }
    }
}

bool HandleDuplicatesCommand(UINT command,
                             Pane* pane,
                             const std::vector<std::wstring>& paths) {
    if (command != kDuplicatesFind || paths.empty()) {
        return false;
    }
    std::vector<std::wstring> folders;
    std::vector<std::wstring> files;
    SplitSelection(paths, folders, files);
    if (paths.size() == 1 && files.size() == 1) {
        // Look for its copies in the open folder.
        std::wstring open = TerminalFolder(pane);
        FindDuplicatesIn({open.empty() ? FolderOf(files[0]) : open}, files,
                         files[0]);
    } else {
        FindDuplicatesIn(folders, files);
    }
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// Folder sizes (adding them up is in folder_sizes.h)
//
// Shows what takes up the space in a folder, or in the selected items: the
// largest first, with a bar for each one's share. Folders can be opened to see
// what's in them, without measuring again.

constexpr UINT kSizesShow = 0x7700;
constexpr WCHAR kGlyphFolder = 0xE8B7;
constexpr WCHAR kSizesClass[] = L"DualPaneSizes";

enum : int {
    ID_SIZES_UP = 4301,
    ID_SIZES_SHOW,
    ID_SIZES_CLOSE,
};

struct SizesDialog {
    struct Row {
        std::wstring path;
        uint64_t size = 0;
        uint64_t files = 0;
        int node = -1;  // In the tree, for folders
        bool onlineOnly = false;
        bool unreadable = false;
    };
    HWND window = nullptr;
    HWND list = nullptr;
    HWND up = nullptr;
    HWND show = nullptr;
    HWND close = nullptr;
    HFONT headingFont = nullptr;
    RECT headingRect = {};
    RECT hintRect = {};
    RECT summaryRect = {};
    std::wstring heading;
    std::wstring hint;
    std::wstring summary;
    std::shared_ptr<foldersizes::Tree> tree;
    std::vector<foldersizes::FileEntry> selectedFiles;
    int node = 0;
    std::vector<Row> rows;
    std::wstring showPath;  // What to show in the pane afterwards
    bool done = false;
    WCHAR text[1024] = {};
};

// The name of a folder, or of a drive.
std::wstring ItemName(const std::wstring& path) {
    std::wstring name = FileNameOf(path);
    return name.empty() ? path : name;
}

std::wstring CountLarge(uint64_t count, PCWSTR one, PCWSTR many) {
    WCHAR plain[32], grouped[64];
    swprintf_s(plain, L"%llu", static_cast<unsigned long long>(count));
    NUMBERFMTW format = {0, 1, 3, const_cast<PWSTR>(L"."),
                         const_cast<PWSTR>(L","), 1};
    WCHAR separator[8] = {};
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_STHOUSAND, separator,
                        ARRAYSIZE(separator))) {
        format.lpThousandSep = separator;
    }
    if (!GetNumberFormatEx(LOCALE_NAME_USER_DEFAULT, 0, plain, &format, grouped,
                           ARRAYSIZE(grouped))) {
        lstrcpynW(grouped, plain, ARRAYSIZE(grouped));
    }
    return std::wstring(grouped) + L" " + (count == 1 ? one : many);
}

// Shows what's in one of the folders. `select` is the folder to select, when
// going back up from it.
void ShowSizesOf(SizesDialog& dialog, int index, int select = -1) {
    const foldersizes::Tree& tree = *dialog.tree;
    const foldersizes::Node& node = tree[index];
    dialog.node = index;
    dialog.rows.clear();
    std::vector<foldersizes::FileEntry> files;
    if (node.path.empty()) {
        files = dialog.selectedFiles;
    } else {
        std::vector<std::wstring> folders;
        foldersizes::List(node.path, files, folders);
    }
    for (const foldersizes::FileEntry& file : files) {
        SizesDialog::Row row;
        row.path = file.path;
        row.size = file.size;
        row.onlineOnly = file.onlineOnly;
        dialog.rows.push_back(std::move(row));
    }
    for (int child : node.children) {
        SizesDialog::Row row;
        row.path = tree[child].path;
        row.size = tree[child].size;
        row.files = tree[child].files;
        row.node = child;
        row.unreadable = tree[child].unreadable && !tree[child].files;
        dialog.rows.push_back(std::move(row));
    }
    std::stable_sort(dialog.rows.begin(), dialog.rows.end(),
                     [](const auto& a, const auto& b) {
                         if (a.size != b.size) {
                             return a.size > b.size;
                         }
                         return StrCmpLogicalW(a.path.c_str(),
                                               b.path.c_str()) < 0;
                     });

    dialog.heading =
        (node.path.empty() ? std::wstring(L"The selected items")
                           : ShortName(ItemName(node.path), 60)) +
        (node.path.empty() ? L" take up " : L" takes up ") +
        FormatBytes(node.size);
    dialog.hint = CountLarge(node.files, L"file", L"files") +
                  (node.folders ? L" in " + CountLarge(node.folders, L"folder",
                                                       L"folders")
                                : L"") +
                  (node.path.empty() ? L"" : L"  \u00B7  " + node.path);
    dialog.summary = node.children.empty()
                         ? L""
                         : L"Double-click a folder to see what's in it.";
    if (node.onlineOnly) {
        dialog.summary =
            CountLarge(node.onlineOnly, L"file is", L"files are") +
            L" only online and " + (node.onlineOnly == 1 ? L"takes" : L"take") +
            L" no space here.";
    }
    if (node.unreadable) {
        dialog.summary =
            L"Windows doesn't let DualPane look in " +
            CountLarge(node.unreadable, L"folder", L"folders") +
            L", so the real size is larger." +
            (node.onlineOnly ? L" " + dialog.summary : L"");
    }
    EnableWindow(dialog.up, node.parent >= 0);
    int focus = 0;
    for (size_t i = 0; i < dialog.rows.size(); i++) {
        if (select >= 0 && dialog.rows[i].node == select) {
            focus = static_cast<int>(i);
        }
    }
    ListView_SetItemState(dialog.list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemCountEx(dialog.list, static_cast<int>(dialog.rows.size()),
                            0);
    if (!dialog.rows.empty()) {
        ListView_SetItemState(dialog.list, focus, LVIS_SELECTED | LVIS_FOCUSED,
                              LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(dialog.list, focus, FALSE);
    }
    InvalidateRect(dialog.window, nullptr, FALSE);
    InvalidateRect(dialog.list, nullptr, FALSE);
}

void OpenSizesRow(SizesDialog& dialog, int index) {
    if (index < 0 || index >= static_cast<int>(dialog.rows.size())) {
        return;
    }
    if (dialog.rows[index].node >= 0) {
        ShowSizesOf(dialog, dialog.rows[index].node);
    } else {
        ShellExecuteW(dialog.window, nullptr, dialog.rows[index].path.c_str(),
                      nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void SizesUp(SizesDialog& dialog) {
    int parent = (*dialog.tree)[dialog.node].parent;
    if (parent >= 0) {
        ShowSizesOf(dialog, parent, dialog.node);
        SetFocus(dialog.list);
    }
}

LRESULT CALLBACK SizesWndProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                              LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog =
        reinterpret_cast<SizesDialog*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            FillRect(dc, &rc, g.barBrush);
            SetBkMode(dc, TRANSPARENT);
            UINT line = DT_LEFT | DT_SINGLELINE | DT_VCENTER |
                        DT_END_ELLIPSIS | DT_NOPREFIX;
            SetTextColor(dc, g.colors.text);
            HGDIOBJ oldFont = SelectObject(dc, dialog->headingFont);
            DrawTextW(dc, dialog->heading.c_str(), -1, &dialog->headingRect,
                      line);
            SelectObject(dc, g.textFont);
            DrawTextW(dc, dialog->summary.c_str(), -1, &dialog->summaryRect,
                      line);
            SetTextColor(dc, g.colors.subtle);
            DrawTextW(dc, dialog->hint.c_str(), -1, &dialog->hintRect, line);
            SelectObject(dc, oldFont);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_DRAWITEM:
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        case WM_NOTIFY: {
            auto* header = reinterpret_cast<NMHDR*>(lParam);
            if (header->hwndFrom != dialog->list) {
                break;
            }
            uint64_t whole = (*dialog->tree)[dialog->node].size;
            if (header->code == LVN_GETDISPINFOW) {
                auto* info = reinterpret_cast<NMLVDISPINFOW*>(lParam);
                int index = info->item.iItem;
                if (!(info->item.mask & LVIF_TEXT) || index < 0 ||
                    index >= static_cast<int>(dialog->rows.size())) {
                    return 0;
                }
                const SizesDialog::Row& row = dialog->rows[index];
                std::wstring text;
                switch (info->item.iSubItem) {
                    case 0:  // For screen readers; drawn as a picture
                        text = row.node >= 0 ? L"Folder" : L"File";
                        break;
                    case 1:
                        text = ItemName(row.path);
                        break;
                    case 2:
                        text = row.onlineOnly   ? L"Online only"
                               : row.unreadable ? L"Not allowed"
                                                : FormatBytes(row.size);
                        break;
                    case 3:
                        text = std::to_wstring(whole ? row.size * 100 / whole
                                                     : 0) +
                               L"%";
                        break;
                    case 4:
                        if (row.node >= 0) {
                            text = CountLarge(row.files, L"file", L"files");
                        }
                        break;
                }
                lstrcpynW(dialog->text, text.c_str(), ARRAYSIZE(dialog->text));
                info->item.pszText = dialog->text;
                return 0;
            }
            if (header->code == NM_DBLCLK) {
                OpenSizesRow(*dialog,
                             reinterpret_cast<NMITEMACTIVATE*>(lParam)->iItem);
                return 0;
            }
            if (header->code == NM_CUSTOMDRAW) {
                auto* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(lParam);
                size_t index = draw->nmcd.dwItemSpec;
                HDC dc = draw->nmcd.hdc;
                switch (draw->nmcd.dwDrawStage) {
                    case CDDS_PREPAINT:
                        return CDRF_NOTIFYITEMDRAW;
                    case CDDS_ITEMPREPAINT:
                        return CDRF_NOTIFYSUBITEMDRAW;
                    case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
                        if (index >= dialog->rows.size() ||
                            (draw->iSubItem != 0 && draw->iSubItem != 3)) {
                            return CDRF_DODEFAULT;
                        }
                        const SizesDialog::Row& row = dialog->rows[index];
                        RECT box = {};
                        ListView_GetSubItemRect(
                            dialog->list, static_cast<int>(index),
                            draw->iSubItem, LVIR_LABEL, &box);
                        if (draw->iSubItem == 0) {
                            box.left = 0;
                        }
                        FillRect(dc, &box, g.editBrush);
                        SetBkMode(dc, TRANSPARENT);
                        if (draw->iSubItem == 0) {
                            DrawGlyph(dc,
                                      row.node >= 0 ? kGlyphFolder
                                                    : kGlyphDocument,
                                      g.iconFont, box,
                                      row.node >= 0 ? g.colors.accent
                                                    : g.colors.subtle);
                            return CDRF_SKIPDEFAULT;
                        }
                        // The bar, with the percentage after it.
                        double share =
                            whole ? static_cast<double>(row.size) / whole : 0;
                        RECT text = box;
                        text.left = box.right - S(48);
                        RECT bar = {box.left + S(8), 0, text.left - S(4), 0};
                        int middle = (box.top + box.bottom) / 2;
                        bar.top = middle - S(4);
                        bar.bottom = middle + S(4);
                        HBRUSH track = CreateSolidBrush(g.colors.border);
                        FillRect(dc, &bar, track);
                        DeleteObject(track);
                        if (row.size) {
                            RECT part = bar;
                            part.right = std::max(
                                bar.left + S(2),
                                bar.left + static_cast<LONG>(
                                               (bar.right - bar.left) * share));
                            HBRUSH fill = CreateSolidBrush(g.colors.accent);
                            FillRect(dc, &part, fill);
                            DeleteObject(fill);
                        }
                        std::wstring percent =
                            row.size && share < 0.01
                                ? L"<1%"
                                : std::to_wstring(
                                      static_cast<int>(share * 100 + 0.5)) +
                                      L"%";
                        SelectObject(dc, g.textFont);
                        SetTextColor(dc, g.colors.text);
                        text.right -= S(6);
                        DrawTextW(dc, percent.c_str(), -1, &text,
                                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                        return CDRF_SKIPDEFAULT;
                    }
                }
            }
            break;
        }
        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED) {
                if (LOWORD(wParam) == ID_SIZES_UP) {
                    SizesUp(*dialog);
                } else if (LOWORD(wParam) == ID_SIZES_SHOW) {
                    int index =
                        ListView_GetNextItem(dialog->list, -1, LVNI_SELECTED);
                    if (index >= 0 &&
                        index < static_cast<int>(dialog->rows.size())) {
                        dialog->showPath = dialog->rows[index].path;
                        dialog->done = true;
                    } else {
                        MessageBeep(MB_ICONINFORMATION);
                    }
                } else if (LOWORD(wParam) == ID_SIZES_CLOSE) {
                    dialog->done = true;
                }
                return 0;
            }
            break;
        case WM_CLOSE:
            dialog->done = true;
            return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// Returns the item to show in the pane, if the user asked for that.
std::wstring ShowSizesWindow(std::shared_ptr<foldersizes::Tree> tree,
                             std::vector<foldersizes::FileEntry> files) {
    SizesDialog dialog;
    dialog.tree = std::move(tree);
    dialog.selectedFiles = std::move(files);
    LOGFONTW headingFont = {};
    GetObjectW(g.textFont, sizeof(headingFont), &headingFont);
    headingFont.lfHeight = headingFont.lfHeight * 4 / 3;
    headingFont.lfWeight = FW_SEMIBOLD;
    dialog.headingFont = CreateFontIndirectW(&headingFont);

    RECT owner;
    GetWindowRect(g.main, &owner);
    int margin = S(24);
    int buttonHeight = S(34);
    int width = std::max(S(700), std::min(S(900), static_cast<int>(
                                                      owner.right - owner.left) -
                                                      S(80)));
    int inner = width - 2 * margin;
    int y = margin;
    dialog.headingRect = {margin, y, width - margin, y + S(32)};
    y += S(34);
    dialog.hintRect = {margin, y, width - margin, y + S(24)};
    y += S(34);
    int listTop = y;
    int listHeight = std::max(
        S(240),
        std::min(S(500), static_cast<int>(owner.bottom - owner.top) - S(300)));
    y += listHeight + S(10);
    dialog.summaryRect = {margin, y, width - margin, y + S(24)};
    y += S(36);
    int buttonsTop = y;
    y += buttonHeight + margin;

    RECT frame = {0, 0, width, y};
    AdjustWindowRectExForDpi(&frame, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE,
                             WS_EX_DLGMODALFRAME, g.dpi);
    int frameWidth = frame.right - frame.left;
    int frameHeight = frame.bottom - frame.top;
    int x = owner.left + (owner.right - owner.left - frameWidth) / 2;
    int top = owner.top + (owner.bottom - owner.top - frameHeight) / 3;
    dialog.window = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kSizesClass,
        L"Folder sizes", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
        x, std::max(static_cast<int>(owner.top), top), frameWidth, frameHeight,
        g.main, nullptr, g.instance, &dialog);
    if (!dialog.window) {
        DeleteObject(dialog.headingFont);
        return L"";
    }
    StyleDialogWindow(dialog.window, false);

    dialog.list = CreateWindowExW(
        0, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA |
            LVS_NOSORTHEADER | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        margin, listTop, inner, listHeight, dialog.window, nullptr, g.instance,
        nullptr);
    ListView_SetExtendedListViewStyle(
        dialog.list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SendMessageW(dialog.list, WM_SETFONT, reinterpret_cast<WPARAM>(g.textFont),
                 FALSE);
    StyleList(dialog.list);
    // An empty picture this tall makes the rows taller.
    HIMAGELIST spacer = ImageList_Create(1, S(26), ILC_COLOR32, 1, 1);
    ListView_SetImageList(dialog.list, spacer, LVSIL_SMALL);
    PCWSTR columnNames[] = {L"", L"Name", L"Size", L"Share", L"Contains"};
    int columnWidths[] = {S(40), 0, S(100), S(190), S(120)};
    columnWidths[1] = inner - S(24) - S(40) - S(100) - S(190) - S(120);
    for (int i = 0; i < 5; i++) {
        LVCOLUMNW column = {};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        column.fmt = i == 2 || i == 4 ? LVCFMT_RIGHT : LVCFMT_LEFT;
        column.pszText = const_cast<PWSTR>(columnNames[i]);
        column.cx = columnWidths[i];
        ListView_InsertColumn(dialog.list, i, &column);
    }

    dialog.up = CreateButton(dialog.window, ID_SIZES_UP, kGlyphUp, L"Up",
                             nullptr);
    dialog.show = CreateButton(dialog.window, ID_SIZES_SHOW, kGlyphOpenPane,
                               L"Show in pane", nullptr);
    dialog.close = CreateButton(dialog.window, ID_SIZES_CLOSE, kGlyphClose,
                                L"Close", nullptr);
    int upWidth = std::max(LabelButtonWidth(dialog.up), S(90));
    int showWidth = LabelButtonWidth(dialog.show);
    int closeWidth = std::max(LabelButtonWidth(dialog.close), S(90));
    int right = width - margin;
    SetWindowPos(dialog.up, dialog.list, margin, buttonsTop, upWidth,
                 buttonHeight, SWP_NOACTIVATE);
    SetWindowPos(dialog.show, dialog.up, right - closeWidth - S(8) - showWidth,
                 buttonsTop, showWidth, buttonHeight, SWP_NOACTIVATE);
    SetWindowPos(dialog.close, dialog.show, right - closeWidth, buttonsTop,
                 closeWidth, buttonHeight, SWP_NOACTIVATE);
    for (HWND button : {dialog.up, dialog.show, dialog.close}) {
        SetWindowLongPtrW(button, GWL_STYLE,
                          GetWindowLongPtrW(button, GWL_STYLE) | WS_TABSTOP);
    }
    ShowSizesOf(dialog, 0);

    EnableWindow(g.main, FALSE);
    ShowWindow(dialog.window, SW_SHOW);
    SetFocus(dialog.list);

    MSG msg = {};
    bool quit = false;
    while (!dialog.done) {
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {
            quit = true;
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            dialog.done = true;
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_BACK) {
            SizesUp(dialog);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            if (msg.hwnd == dialog.list) {
                OpenSizesRow(dialog, ListView_GetNextItem(dialog.list, -1,
                                                          LVNI_SELECTED));
                continue;
            }
            if (GetParent(msg.hwnd) == dialog.window) {
                SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
                continue;
            }
        }
        if (IsDialogMessageW(dialog.window, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    EnableWindow(g.main, TRUE);
    DestroyWindow(dialog.window);
    DeleteObject(dialog.headingFont);
    SetActiveWindow(g.main);
    if (quit) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        return L"";
    }
    return dialog.showPath;
}

// Measures the folders and files and shows the result.
void ShowFolderSizes(Pane* pane, const std::vector<std::wstring>& paths) {
    struct State {
        std::vector<std::wstring> folders;
        std::vector<foldersizes::FileEntry> files;
        foldersizes::Tree tree;
    };
    auto state = std::make_shared<State>();
    for (const std::wstring& path : paths) {
        WIN32_FILE_ATTRIBUTE_DATA data = {};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
            continue;
        }
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            state->folders.push_back(path);
            continue;
        }
        foldersizes::FileEntry file;
        file.path = path;
        file.onlineOnly =
            data.dwFileAttributes & filecheck::kOnlineOnlyAttributes;
        if (!file.onlineOnly) {
            file.size = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) |
                        data.nFileSizeLow;
        }
        state->files.push_back(std::move(file));
    }
    if (state->folders.empty() && state->files.empty()) {
        MessageBeep(MB_ICONINFORMATION);
        return;
    }
    bool finished = RunFileTask(
        L"Adding up folder sizes", 0,
        [state](FileTask& task) {
            state->tree = foldersizes::Measure(
                state->folders, state->files, task.cancel,
                [&task](uint64_t files) { task.Count(files); });
        },
        L"Files so far:");
    if (!finished) {
        return;
    }
    std::wstring show = ShowSizesWindow(
        std::shared_ptr<foldersizes::Tree>(state, &state->tree), state->files);
    if (!show.empty()) {
        SetActivePane(pane->index);
        ShowRecentFileInPane(pane, show);
    } else {
        FocusView(pane);
    }
}

// From the ... menu: the folder that is open.
void ShowOpenFolderSizes() {
    Pane* pane = ActivePane();
    std::wstring folder = TerminalFolder(pane);
    if (folder.empty()) {
        ShowMessage(L"Open a folder first",
                    L"DualPane shows the sizes of what's in the folder that is "
                    L"open in the active pane.",
                    {{0, L"OK"}});
        return;
    }
    ShowFolderSizes(pane, {folder});
}

void AddSizesMenu(HMENU menu, const std::vector<std::wstring>& paths) {
    if (paths.empty() || (paths.size() == 1 && !IsFolderPath(paths[0]))) {
        return;  // The status bar shows the size of one file
    }
    AddCompactCommand(menu, kSizesShow,
                      paths.size() == 1 ? L"Folder size" : L"Sizes of these",
                      kGlyphChart);
}

bool HandleSizesCommand(UINT command,
                        Pane* pane,
                        const std::vector<std::wstring>& paths) {
    if (command != kSizesShow) {
        return false;
    }
    ShowFolderSizes(pane, paths);
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// Sorting photos by date (working out the dates is in photo_dates.h)
//
// Moves photos and videos into folders such as 2026\December. Shows what will
// go where first, and nothing moves until the user says so.

constexpr UINT kPhotosSort = 0x7A00;
constexpr WCHAR kPhotosClass[] = L"DualPanePhotos";

enum : int {
    ID_PHOTOS_LAYOUT = 4401,
    ID_PHOTOS_PLACE,
    ID_PHOTOS_FILE_DATES,
    ID_PHOTOS_MOVE,
    ID_PHOTOS_CANCEL,
};

enum class DateSource { Taken, Name, File };

struct PhotoFile {
    std::wstring path;
    photodates::Kind kind = photodates::Kind::Picture;
    photodates::Date date;
    DateSource source = DateSource::File;
    bool include = true;
};

struct PhotosDialog {
    HWND window = nullptr;
    HWND list = nullptr;
    HWND layoutButton = nullptr;
    HWND placeButton = nullptr;
    HWND fileDates = nullptr;
    HWND move = nullptr;
    HWND cancel = nullptr;
    HFONT headingFont = nullptr;
    RECT headingRect = {};
    RECT hintRect = {};
    RECT summaryRect = {};
    std::wstring heading;
    std::wstring hint;
    std::wstring summary;
    std::vector<PhotoFile> files;
    std::wstring here;   // The folder the photos are in
    std::wstring there;  // The other pane's, if that's another folder
    bool toOtherPane = false;
    bool useFileDates = true;
    photodates::Layout layout = photodates::Layout::YearMonth;
    int moving = 0;
    bool apply = false;
    bool done = false;
    WCHAR text[1024] = {};
};

photodates::Date ToPhotoDate(const SYSTEMTIME& time) {
    return {time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute,
            time.wSecond};
}

// From universal time to the time on this PC.
bool LocalPhotoDate(const SYSTEMTIME& utc, photodates::Date& date) {
    SYSTEMTIME local;
    if (!SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) {
        return false;
    }
    date = ToPhotoDate(local);
    return true;
}

bool LocalPhotoDate(const FILETIME& time, photodates::Date& date) {
    SYSTEMTIME utc;
    return FileTimeToSystemTime(&time, &utc) && LocalPhotoDate(utc, date);
}

int ThisYear() {
    SYSTEMTIME now;
    GetLocalTime(&now);
    return now.wYear;
}

// The date Windows finds inside the file.
bool WindowsPhotoDate(const std::wstring& path,
                      photodates::Kind kind,
                      photodates::Date& date) {
    // PKEY_Photo_DateTaken and PKEY_Media_DateEncoded
    static const PROPERTYKEY kTaken = {
        {0x14B81DA1, 0x0135, 0x4D31, {0x96, 0xD9, 0x6C, 0xBF, 0xC9, 0x67, 0x1A, 0x99}},
        36867};
    static const PROPERTYKEY kEncoded = {
        {0x2E4B640D, 0x5019, 0x46D8, {0x88, 0x81, 0x55, 0x41, 0x4C, 0xC5, 0xCA, 0xA0}},
        100};
    ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreFromParsingName(
            path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(store.Put())))) {
        return false;
    }
    PROPVARIANT value;
    PropVariantInit(&value);
    bool found = false;
    if (SUCCEEDED(store->GetValue(
            kind == photodates::Kind::Video ? kEncoded : kTaken, &value)) &&
        value.vt == VT_FILETIME) {
        // Some cameras leave the date empty, which reads as 1904 or 1970.
        photodates::Date read;
        found = LocalPhotoDate(value.filetime, read) && read.year >= 1990 &&
                read.year <= ThisYear() + 1;
        if (found) {
            date = read;
        }
    }
    PropVariantClear(&value);
    return found;
}

bool ReadJpegDate(const std::wstring& path, photodates::Date& date) {
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    std::vector<uint8_t> data(256 * 1024);
    DWORD read = 0;
    BOOL ok = ReadFile(file, data.data(), static_cast<DWORD>(data.size()),
                       &read, nullptr);
    CloseHandle(file);
    return ok && photodates::JpegDateTaken(data.data(), read, date);
}

// The date from inside the file if it has one, or else from its name, or else
// the date the file was last changed.
void ReadPhotoDate(PhotoFile& file) {
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (!GetFileAttributesExW(file.path.c_str(), GetFileExInfoStandard,
                              &data)) {
        file.path.clear();  // It's gone
        return;
    }
    // Looking inside a file that's only online would download it.
    bool inside = !(data.dwFileAttributes & filecheck::kOnlineOnlyAttributes);
    std::wstring extension = LowerText(PathFindExtensionW(file.path.c_str()));
    bool jpeg = extension == L".jpg" || extension == L".jpeg" ||
                extension == L".jpe" || extension == L".jfif";
    photodates::Date date;
    auto taken = [&] {
        return inside && (jpeg ? ReadJpegDate(file.path, date)
                               : WindowsPhotoDate(file.path, file.kind, date));
    };
    auto named = [&] {
        bool utc = false;
        if (!photodates::NameDate(FileNameOf(file.path), ThisYear() + 1, date,
                                  utc)) {
            return false;
        }
        if (utc) {
            SYSTEMTIME time = {};
            time.wYear = static_cast<WORD>(date.year);
            time.wMonth = static_cast<WORD>(date.month);
            time.wDay = static_cast<WORD>(date.day);
            time.wHour = static_cast<WORD>(date.hour);
            time.wMinute = static_cast<WORD>(date.minute);
            time.wSecond = static_cast<WORD>(date.second);
            return LocalPhotoDate(time, date);
        }
        return true;
    };
    // A video's own date is when saving it ended, or when it was converted,
    // so its name comes first.
    if (file.kind == photodates::Kind::Video) {
        if (named()) {
            file.source = DateSource::Name;
        } else if (taken()) {
            file.source = DateSource::Taken;
        } else {
            LocalPhotoDate(data.ftLastWriteTime, date);
        }
    } else if (taken()) {
        file.source = DateSource::Taken;
    } else if (named()) {
        file.source = DateSource::Name;
    } else {
        LocalPhotoDate(data.ftLastWriteTime, date);
    }
    file.date = date;
}

std::wstring PhotoMonthName(int month) {
    WCHAR name[80] = {};
    if (month < 1 || month > 12 ||
        !GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT,
                         LOCALE_SMONTHNAME1 + month - 1, name,
                         ARRAYSIZE(name))) {
        return photodates::Digits(month, 2);
    }
    return name;
}

std::wstring PhotoSubfolder(const PhotosDialog& dialog, const PhotoFile& file) {
    return photodates::FolderFor(file.date, dialog.layout,
                                 PhotoMonthName(file.date.month));
}

std::wstring JoinPath(const std::wstring& folder, const std::wstring& name) {
    return folder + (!folder.empty() && folder.back() == L'\\' ? L"" : L"\\") +
           name;
}

std::wstring PhotoTarget(const PhotosDialog& dialog, const PhotoFile& file) {
    return JoinPath(dialog.toOtherPane ? dialog.there : dialog.here,
                    PhotoSubfolder(dialog, file));
}

bool PhotoIsInPlace(const PhotosDialog& dialog, const PhotoFile& file) {
    return _wcsicmp(FolderOf(file.path).c_str(),
                    PhotoTarget(dialog, file).c_str()) == 0;
}

bool PhotoCanMove(const PhotosDialog& dialog, const PhotoFile& file) {
    return (dialog.useFileDates || file.source != DateSource::File) &&
           !PhotoIsInPlace(dialog, file);
}

std::wstring CountPhotos(const std::vector<const PhotoFile*>& files) {
    size_t videos = std::count_if(files.begin(), files.end(), [](auto* file) {
        return file->kind == photodates::Kind::Video;
    });
    if (videos == 0) {
        return CountLarge(files.size(), L"photo", L"photos");
    }
    if (videos == files.size()) {
        return CountLarge(files.size(), L"video", L"videos");
    }
    return CountLarge(files.size(), L"photo or video", L"photos and videos");
}

PCWSTR kPhotoLayoutNames[] = {
    L"2026\\December",
    L"2026\\12 December",
    L"2026-12",
    L"2026\\2026-12-17",
    L"2026",
};
static_assert(ARRAYSIZE(kPhotoLayoutNames) ==
              static_cast<size_t>(photodates::Layout::Count));

void UpdatePhotos(PhotosDialog& dialog) {
    std::vector<const PhotoFile*> moving;
    std::set<std::wstring> folders;
    size_t inPlace = 0;
    size_t byFileDate = 0;
    for (const PhotoFile& file : dialog.files) {
        inPlace += PhotoIsInPlace(dialog, file);
        byFileDate += file.source == DateSource::File;
        if (file.include && PhotoCanMove(dialog, file)) {
            moving.push_back(&file);
            folders.insert(LowerText(PhotoSubfolder(dialog, file)));
        }
    }
    dialog.moving = static_cast<int>(moving.size());
    if (moving.empty()) {
        dialog.heading = inPlace == dialog.files.size()
                             ? L"These are already sorted"
                             : L"Nothing is chosen to move";
    } else {
        dialog.heading = L"Move " + CountPhotos(moving) + L" into " +
                         CountLarge(folders.size(), L"folder", L"folders");
    }
    dialog.hint = L"In " + (dialog.toOtherPane ? dialog.there : dialog.here);
    if (byFileDate) {
        dialog.summary =
            CountLarge(byFileDate, L"file doesn't", L"files don't") +
            L" say when " + (byFileDate == 1 ? L"it was" : L"they were") +
            L" taken. " +
            (dialog.useFileDates
                 ? L"The date the file was last changed is used instead."
                 : (byFileDate == 1 ? L"It stays where it is."
                                    : L"They stay where they are."));
    } else {
        dialog.summary = L"Uncheck what should stay where it is.";
    }
    SetWindowTextW(dialog.layoutButton,
                   (std::wstring(L"Folders: ") +
                    kPhotoLayoutNames[static_cast<int>(dialog.layout)])
                       .c_str());
    SetWindowTextW(dialog.placeButton,
                   dialog.toOtherPane ? L"In: other pane" : L"In: this folder");
    SetPropW(dialog.fileDates, L"glyph",
             reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(
                 dialog.useFileDates ? kGlyphCheckboxChecked
                                     : kGlyphCheckbox)));
    EnableWindow(dialog.move, dialog.moving > 0);
    for (HWND window : {dialog.window, dialog.list, dialog.layoutButton,
                        dialog.placeButton, dialog.fileDates, dialog.move}) {
        InvalidateRect(window, nullptr, FALSE);
    }
}

void TogglePhoto(PhotosDialog& dialog, int index) {
    if (index < 0 || index >= static_cast<int>(dialog.files.size()) ||
        !PhotoCanMove(dialog, dialog.files[index])) {
        return;
    }
    // Several selected: all like this one.
    bool include = !dialog.files[index].include;
    dialog.files[index].include = include;
    if (ListView_GetItemState(dialog.list, index, LVIS_SELECTED)) {
        for (int i = -1; (i = ListView_GetNextItem(dialog.list, i,
                                                   LVNI_SELECTED)) >= 0;) {
            dialog.files[i].include = include;
        }
    }
    UpdatePhotos(dialog);
}

int ShowPhotosMenu(HMENU menu, HWND button, HWND owner) {
    RECT rc;
    GetWindowRect(button, &rc);
    TPMPARAMS params = {sizeof(params), rc};
    int command = TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_VERTICAL,
        rc.left, rc.bottom, owner, &params);
    DestroyMenu(menu);
    return command;
}

void ChoosePhotoLayout(PhotosDialog& dialog) {
    HMENU menu = CreatePopupMenu();
    PCWSTR notes[] = {L"Year, then month", L"Months in order",
                      L"One folder per month", L"One folder per day",
                      L"Year only"};
    for (int i = 0; i < static_cast<int>(ARRAYSIZE(kPhotoLayoutNames)); i++) {
        AppendMenuItem(menu, 1 + i,
                       (std::wstring(kPhotoLayoutNames[i]) + L"\t" + notes[i])
                           .c_str(),
                       i == static_cast<int>(dialog.layout), true);
    }
    if (int command = ShowPhotosMenu(menu, dialog.layoutButton, dialog.window)) {
        dialog.layout = static_cast<photodates::Layout>(command - 1);
        WriteIniInt(L"PhotoFolders", command - 1);
        UpdatePhotos(dialog);
    }
}

void ChoosePhotoPlace(PhotosDialog& dialog) {
    HMENU menu = CreatePopupMenu();
    AppendMenuItem(menu, 1, (L"This folder\t" + ShortName(dialog.here, 60)).c_str(),
                   !dialog.toOtherPane, true);
    AppendMenuItem(menu, 2, (L"Other pane\t" + ShortName(dialog.there, 60)).c_str(),
                   dialog.toOtherPane, true);
    if (int command = ShowPhotosMenu(menu, dialog.placeButton, dialog.window)) {
        dialog.toOtherPane = command == 2;
        UpdatePhotos(dialog);
    }
}

std::wstring PhotoDateText(const photodates::Date& date) {
    SYSTEMTIME time = {};
    time.wYear = static_cast<WORD>(date.year);
    time.wMonth = static_cast<WORD>(date.month);
    time.wDay = static_cast<WORD>(date.day);
    WCHAR text[80] = {};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &time, nullptr,
                    text, ARRAYSIZE(text), nullptr);
    return text;
}

LRESULT CALLBACK PhotosWndProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                               LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog =
        reinterpret_cast<PhotosDialog*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            FillRect(dc, &rc, g.barBrush);
            SetBkMode(dc, TRANSPARENT);
            UINT line = DT_LEFT | DT_SINGLELINE | DT_VCENTER |
                        DT_END_ELLIPSIS | DT_NOPREFIX;
            SetTextColor(dc, g.colors.text);
            HGDIOBJ oldFont = SelectObject(dc, dialog->headingFont);
            DrawTextW(dc, dialog->heading.c_str(), -1, &dialog->headingRect,
                      line);
            SelectObject(dc, g.textFont);
            DrawTextW(dc, dialog->summary.c_str(), -1, &dialog->summaryRect,
                      line);
            SetTextColor(dc, g.colors.subtle);
            DrawTextW(dc, dialog->hint.c_str(), -1, &dialog->hintRect,
                      line | DT_PATH_ELLIPSIS);
            SelectObject(dc, oldFont);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_DRAWITEM:
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        case WM_NOTIFY: {
            auto* header = reinterpret_cast<NMHDR*>(lParam);
            if (header->hwndFrom != dialog->list) {
                break;
            }
            int count = static_cast<int>(dialog->files.size());
            if (header->code == LVN_GETDISPINFOW) {
                auto* info = reinterpret_cast<NMLVDISPINFOW*>(lParam);
                int index = info->item.iItem;
                if (!(info->item.mask & LVIF_TEXT) || index < 0 ||
                    index >= count) {
                    return 0;
                }
                const PhotoFile& file = dialog->files[index];
                bool canMove = PhotoCanMove(*dialog, file);
                std::wstring text;
                switch (info->item.iSubItem) {
                    case 0:  // For screen readers; drawn as a check box
                        text = canMove && file.include ? L"Checked"
                                                       : L"Not checked";
                        break;
                    case 1:
                        text = FileNameOf(file.path);
                        break;
                    case 2:
                        text = PhotoDateText(file.date);
                        break;
                    case 3:
                        text = file.source == DateSource::Taken ? L"Date taken"
                               : file.source == DateSource::Name
                                   ? L"File name"
                                   : L"File date";
                        break;
                    case 4:
                        text = PhotoIsInPlace(*dialog, file) ? L"Already there"
                               : canMove && file.include
                                   ? PhotoSubfolder(*dialog, file)
                                   : L"Stays";
                        break;
                }
                lstrcpynW(dialog->text, text.c_str(), ARRAYSIZE(dialog->text));
                info->item.pszText = dialog->text;
                return 0;
            }
            if (header->code == NM_CLICK || header->code == NM_DBLCLK) {
                auto* click = reinterpret_cast<NMITEMACTIVATE*>(lParam);
                if (click->iSubItem == 0) {  // Quick clicks count too
                    TogglePhoto(*dialog, click->iItem);
                } else if (header->code == NM_DBLCLK && click->iItem >= 0 &&
                           click->iItem < count) {
                    ShellExecuteW(hWnd, nullptr,
                                  dialog->files[click->iItem].path.c_str(),
                                  nullptr, nullptr, SW_SHOWNORMAL);
                }
                return 0;
            }
            if (header->code == LVN_KEYDOWN) {
                if (reinterpret_cast<NMLVKEYDOWN*>(lParam)->wVKey == VK_SPACE) {
                    TogglePhoto(*dialog, ListView_GetNextItem(dialog->list, -1,
                                                              LVNI_FOCUSED));
                }
                return 0;
            }
            if (header->code == NM_CUSTOMDRAW) {
                auto* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(lParam);
                int index = static_cast<int>(draw->nmcd.dwItemSpec);
                switch (draw->nmcd.dwDrawStage) {
                    case CDDS_PREPAINT:
                        return CDRF_NOTIFYITEMDRAW;
                    case CDDS_ITEMPREPAINT:
                        return CDRF_NOTIFYSUBITEMDRAW;
                    case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
                        if (index < 0 || index >= count) {
                            return CDRF_DODEFAULT;
                        }
                        const PhotoFile& file = dialog->files[index];
                        bool canMove = PhotoCanMove(*dialog, file);
                        bool moves = canMove && file.include;
                        if (draw->iSubItem == 0) {
                            RECT box = {};
                            ListView_GetSubItemRect(dialog->list, index, 0,
                                                    LVIR_LABEL, &box);
                            box.left = 0;
                            FillRect(draw->nmcd.hdc, &box, g.editBrush);
                            if (canMove) {
                                DrawGlyph(draw->nmcd.hdc,
                                          moves ? kGlyphCheckboxChecked
                                                : kGlyphCheckbox,
                                          g.iconFont, box,
                                          moves ? g.colors.accent
                                                : g.colors.subtle);
                            }
                            return CDRF_SKIPDEFAULT;
                        }
                        bool guess = draw->iSubItem == 3 &&
                                     file.source == DateSource::File;
                        draw->clrText = moves && !guess ? g.colors.text
                                                        : g.colors.subtle;
                        return CDRF_NEWFONT;
                    }
                }
            }
            break;
        }
        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED) {
                switch (LOWORD(wParam)) {
                    case ID_PHOTOS_LAYOUT:
                        ChoosePhotoLayout(*dialog);
                        break;
                    case ID_PHOTOS_PLACE:
                        ChoosePhotoPlace(*dialog);
                        break;
                    case ID_PHOTOS_FILE_DATES:
                        dialog->useFileDates = !dialog->useFileDates;
                        WriteIniInt(L"PhotoFileDates", dialog->useFileDates);
                        UpdatePhotos(*dialog);
                        break;
                    case ID_PHOTOS_MOVE:
                        if (dialog->moving > 0) {
                            dialog->apply = true;
                            dialog->done = true;
                        }
                        break;
                    case ID_PHOTOS_CANCEL:
                        dialog->done = true;
                        break;
                }
                return 0;
            }
            break;
        case WM_CLOSE:
            dialog->done = true;
            return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// Shows what will go where. Returns true to go ahead.
bool ShowPhotosWindow(PhotosDialog& dialog) {
    LOGFONTW headingFont = {};
    GetObjectW(g.textFont, sizeof(headingFont), &headingFont);
    headingFont.lfHeight = headingFont.lfHeight * 4 / 3;
    headingFont.lfWeight = FW_SEMIBOLD;
    dialog.headingFont = CreateFontIndirectW(&headingFont);

    RECT owner;
    GetWindowRect(g.main, &owner);
    int margin = S(24);
    int buttonHeight = S(34);
    int width = std::max(S(760), std::min(S(920), static_cast<int>(
                                                      owner.right - owner.left) -
                                                      S(80)));
    int inner = width - 2 * margin;
    int y = margin;
    dialog.headingRect = {margin, y, width - margin, y + S(32)};
    y += S(34);
    dialog.hintRect = {margin, y, width - margin, y + S(24)};
    y += S(34);
    int optionsTop = y;
    y += buttonHeight + S(10);
    int listTop = y;
    int listHeight = std::max(
        S(220),
        std::min(S(460), static_cast<int>(owner.bottom - owner.top) - S(340)));
    y += listHeight + S(10);
    dialog.summaryRect = {margin, y, width - margin, y + S(24)};
    y += S(36);
    int buttonsTop = y;
    y += buttonHeight + margin;

    RECT frame = {0, 0, width, y};
    AdjustWindowRectExForDpi(&frame, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE,
                             WS_EX_DLGMODALFRAME, g.dpi);
    int frameWidth = frame.right - frame.left;
    int frameHeight = frame.bottom - frame.top;
    int x = owner.left + (owner.right - owner.left - frameWidth) / 2;
    int top = owner.top + (owner.bottom - owner.top - frameHeight) / 3;
    dialog.window = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kPhotosClass,
        L"Sort photos by date",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, x,
        std::max(static_cast<int>(owner.top), top), frameWidth, frameHeight,
        g.main, nullptr, g.instance, &dialog);
    if (!dialog.window) {
        DeleteObject(dialog.headingFont);
        return false;
    }
    StyleDialogWindow(dialog.window, false);

    dialog.layoutButton =
        CreateButton(dialog.window, ID_PHOTOS_LAYOUT, kGlyphFolder,
                     L"Folders: 2026\\2026-12-17", nullptr);
    dialog.placeButton = CreateButton(dialog.window, ID_PHOTOS_PLACE,
                                      kGlyphOpenPane, L"In: this folder",
                                      nullptr);
    dialog.fileDates =
        CreateButton(dialog.window, ID_PHOTOS_FILE_DATES, kGlyphCheckbox,
                     L"Use file dates if there's no other", nullptr);
    int at = margin;
    HWND after = nullptr;
    for (HWND button :
         {dialog.layoutButton, dialog.placeButton, dialog.fileDates}) {
        int buttonWidth = LabelButtonWidth(button) + S(8);
        SetWindowPos(button, after, at, optionsTop, buttonWidth, buttonHeight,
                     SWP_NOACTIVATE | (after ? 0 : SWP_NOZORDER));
        at += buttonWidth + S(8);
        after = button;
    }
    EnableWindow(dialog.placeButton, !dialog.there.empty());

    dialog.list = CreateWindowExW(
        0, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA |
            LVS_NOSORTHEADER | LVS_SHOWSELALWAYS,
        margin, listTop, inner, listHeight, dialog.window, nullptr, g.instance,
        nullptr);
    ListView_SetExtendedListViewStyle(
        dialog.list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SendMessageW(dialog.list, WM_SETFONT, reinterpret_cast<WPARAM>(g.textFont),
                 FALSE);
    StyleList(dialog.list);
    // An empty picture this tall makes the rows taller.
    HIMAGELIST spacer = ImageList_Create(1, S(26), ILC_COLOR32, 1, 1);
    ListView_SetImageList(dialog.list, spacer, LVSIL_SMALL);
    PCWSTR columnNames[] = {L"", L"Name", L"Date", L"From", L"Goes to"};
    int columnWidths[] = {S(40), 0, S(100), S(100), S(190)};
    columnWidths[1] = inner - S(24) - S(40) - S(100) - S(100) - S(190);
    for (int i = 0; i < 5; i++) {
        LVCOLUMNW column = {};
        column.mask = LVCF_TEXT | LVCF_WIDTH;
        column.pszText = const_cast<PWSTR>(columnNames[i]);
        column.cx = columnWidths[i];
        ListView_InsertColumn(dialog.list, i, &column);
    }
    SetWindowPos(dialog.list, dialog.fileDates, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    dialog.move = CreateButton(dialog.window, ID_PHOTOS_MOVE, kGlyphMove,
                               L"Move them", nullptr);
    dialog.cancel = CreateButton(dialog.window, ID_PHOTOS_CANCEL, kGlyphClose,
                                 L"Cancel", nullptr);
    int moveWidth = std::max(LabelButtonWidth(dialog.move), S(120));
    int cancelWidth = std::max(LabelButtonWidth(dialog.cancel), S(90));
    int right = width - margin;
    SetWindowPos(dialog.move, dialog.list,
                 right - cancelWidth - S(8) - moveWidth, buttonsTop, moveWidth,
                 buttonHeight, SWP_NOACTIVATE);
    SetWindowPos(dialog.cancel, dialog.move, right - cancelWidth, buttonsTop,
                 cancelWidth, buttonHeight, SWP_NOACTIVATE);
    for (HWND button : {dialog.layoutButton, dialog.placeButton,
                        dialog.fileDates, dialog.move, dialog.cancel}) {
        SetWindowLongPtrW(button, GWL_STYLE,
                          GetWindowLongPtrW(button, GWL_STYLE) | WS_TABSTOP);
    }
    ListView_SetItemCountEx(dialog.list, static_cast<int>(dialog.files.size()),
                            0);
    UpdatePhotos(dialog);

    EnableWindow(g.main, FALSE);
    ShowWindow(dialog.window, SW_SHOW);
    SetFocus(dialog.list);

    MSG msg = {};
    bool quit = false;
    while (!dialog.done) {
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {
            quit = true;
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            dialog.done = true;
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            GetParent(msg.hwnd) == dialog.window && msg.hwnd != dialog.list) {
            SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == L'A' &&
            msg.hwnd == dialog.list && IsKeyDown(VK_CONTROL)) {
            ListView_SetItemState(dialog.list, -1, LVIS_SELECTED,
                                  LVIS_SELECTED);
            continue;
        }
        if (IsDialogMessageW(dialog.window, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    EnableWindow(g.main, TRUE);
    DestroyWindow(dialog.window);
    DeleteObject(dialog.headingFont);
    SetActiveWindow(g.main);
    if (quit) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        return false;
    }
    return dialog.apply;
}

// The folders the last sort made. Undo puts the photos back but leaves these,
// so DualPane removes them once a photo is back and they're empty.
struct SortedPhotos {
    std::vector<std::wstring> folders;  // Outer folders first
    std::vector<std::wstring> photos;   // Where some were before
    ULONGLONG checkedAt = 0;
} g_sortedPhotos;

// Only ever removes empty folders: RemoveDirectory refuses others.
void RemoveEmptyFolders(std::vector<std::wstring>& folders) {
    for (size_t i = folders.size(); i-- > 0;) {
        if (RemoveDirectoryW(folders[i].c_str())) {
            SHChangeNotify(SHCNE_RMDIR, SHCNF_PATHW, folders[i].c_str(),
                           nullptr);
            folders.erase(folders.begin() + i);
        } else if (GetLastError() == ERROR_FILE_NOT_FOUND ||
                   GetLastError() == ERROR_PATH_NOT_FOUND) {
            folders.erase(folders.begin() + i);
        }
    }
}

// Runs with the status timer.
void TidyAfterUndo() {
    SortedPhotos& sorted = g_sortedPhotos;
    ULONGLONG now = GetTickCount64();
    if (sorted.folders.empty() || now - sorted.checkedAt < 1000) {
        return;
    }
    sorted.checkedAt = now;
    if (std::any_of(sorted.photos.begin(), sorted.photos.end(),
                    [](const std::wstring& path) {
                        return GetFileAttributesW(path.c_str()) !=
                               INVALID_FILE_ATTRIBUTES;
                    })) {
        RemoveEmptyFolders(sorted.folders);
    }
}

// Makes a folder and those above it, and remembers which ones are new.
bool MakeFolders(const std::wstring& path, std::vector<std::wstring>& made) {
    DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        return attributes & FILE_ATTRIBUTE_DIRECTORY;
    }
    std::wstring above = FolderOf(path);
    if (above.empty() || above.size() >= path.size() ||
        !MakeFolders(above, made)) {
        return false;
    }
    if (!CreateDirectoryW(path.c_str(), nullptr)) {
        return GetLastError() == ERROR_ALREADY_EXISTS && IsFolderPath(path);
    }
    made.push_back(path);
    SHChangeNotify(SHCNE_MKDIR, SHCNF_PATHW, path.c_str(), nullptr);
    return true;
}

void MovePhotos(Pane* pane, const PhotosDialog& dialog) {
    PreviewPause pause;  // It can't move a previewed file
    std::vector<const PhotoFile*> moving;
    std::vector<std::wstring> paths;
    for (const PhotoFile& file : dialog.files) {
        if (file.include && PhotoCanMove(dialog, file)) {
            moving.push_back(&file);
            paths.push_back(file.path);
        }
    }
    std::set<std::wstring> inUse;
    if (moving.empty() || !FreeForMove(paths, inUse)) {
        return;
    }

    // The folders are made first, not by the move: Windows' Undo would throw
    // away folders that were part of it, with the photos still inside.
    std::vector<std::wstring> made;
    std::map<std::wstring, ComPtr<IShellItem>> folders;
    for (const PhotoFile* file : moving) {
        std::wstring target = PhotoTarget(dialog, *file);
        ComPtr<IShellItem>& folder = folders[LowerText(target)];
        if (folder || inUse.count(file->path)) {
            continue;
        }
        if (!MakeFolders(target, made) ||
            FAILED(SHCreateItemFromParsingName(target.c_str(), nullptr,
                                               IID_PPV_ARGS(folder.Put())))) {
            RemoveEmptyFolders(made);
            ShowMessage(L"Couldn't make the folders",
                        L"Windows didn't let DualPane make \"" +
                            ShortName(target, 70) +
                            L"\". Nothing was moved.",
                        {{kGlyphClose, L"Close"}});
            return;
        }
    }

    ComPtr<IFileOperation> operation;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(operation.Put())))) {
        RemoveEmptyFolders(made);
        return;
    }
    operation->SetOwnerWindow(g.main);
    operation->SetOperationFlags(FOF_ALLOWUNDO | FOF_NOCONFIRMMKDIR |
                                 kFofxAddUndoRecord);
    // Photos with a name that's taken get a number.
    std::map<std::wstring, std::set<std::wstring>> taken;
    std::vector<std::wstring> before;
    int queued = 0;
    for (const PhotoFile* file : moving) {
        if (inUse.count(file->path)) {
            continue;
        }
        std::wstring target = PhotoTarget(dialog, *file);
        std::wstring name = FileNameOf(file->path);
        std::set<std::wstring>& names = taken[LowerText(target)];
        std::wstring newName;
        if (names.count(LowerText(name)) ||
            GetFileAttributesW(JoinPath(target, name).c_str()) !=
                INVALID_FILE_ATTRIBUTES) {
            newName = NumberedName(target, name, false, names);
        } else {
            names.insert(LowerText(name));
        }
        ComPtr<IShellItem> item;
        if (SUCCEEDED(SHCreateItemFromParsingName(file->path.c_str(), nullptr,
                                                  IID_PPV_ARGS(item.Put()))) &&
            SUCCEEDED(operation->MoveItem(
                item.Get(), folders[LowerText(target)].Get(),
                newName.empty() ? nullptr : newName.c_str(), nullptr))) {
            queued++;
            if (before.size() < 20) {
                before.push_back(file->path);
            }
        }
    }
    if (queued > 0) {
        operation->PerformOperations();
    }
    // If it was stopped halfway, folders can be empty.
    RemoveEmptyFolders(made);
    // Only photos that moved can show that Undo put them back.
    std::erase_if(before, [](const std::wstring& path) {
        return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
    });
    g_sortedPhotos = {std::move(made), std::move(before), GetTickCount64()};
    std::erase_if(paths, [&](const std::wstring& path) {
        return inUse.count(path) != 0;
    });
    OfferWhatsUsing(paths, nullptr);
    FocusView(pane);
}

// Sorts these files, or with none, the photos in the folder.
void SortPhotos(Pane* pane,
                const std::vector<std::wstring>& files,
                const std::wstring& folder) {
    struct State {
        std::vector<PhotoFile> files;
    };
    auto state = std::make_shared<State>();
    auto add = [&](const std::wstring& path) {
        PhotoFile file;
        file.kind = photodates::KindOf(
            LowerText(PathFindExtensionW(path.c_str())));
        if (file.kind != photodates::Kind::Other) {
            file.path = path;
            state->files.push_back(std::move(file));
        }
    };
    if (!files.empty()) {
        for (const std::wstring& path : files) {
            add(path);
        }
    } else if (!folder.empty()) {
        WIN32_FIND_DATAW data;
        HANDLE find = FindFirstFileExW(JoinPath(folder, L"*").c_str(),
                                       FindExInfoBasic, &data,
                                       FindExSearchNameMatch, nullptr,
                                       FIND_FIRST_EX_LARGE_FETCH);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if (!(data.dwFileAttributes &
                      (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN |
                       FILE_ATTRIBUTE_SYSTEM))) {
                    add(JoinPath(folder, data.cFileName));
                }
            } while (FindNextFileW(find, &data));
            FindClose(find);
        }
    }
    if (folder.empty() || state->files.empty()) {
        ShowMessage(L"No photos or videos here",
                    L"DualPane sorts the photos and videos that are in the "
                    L"open folder itself, not in the folders inside it.",
                    {{kGlyphClose, L"Close"}});
        return;
    }
    bool finished = RunFileTask(
        L"Looking at the photos", state->files.size(),
        [state](FileTask& task) {
            HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            for (PhotoFile& file : state->files) {
                if (task.cancel) {
                    break;
                }
                ReadPhotoDate(file);
                task.Add(1);
            }
            if (SUCCEEDED(com)) {
                CoUninitialize();
            }
        },
        L"Reading when they were taken...");
    if (!finished) {
        return;
    }
    PhotosDialog dialog;
    dialog.files = std::move(state->files);
    std::erase_if(dialog.files,
                  [](const PhotoFile& file) { return file.path.empty(); });
    if (dialog.files.empty()) {
        return;
    }
    std::stable_sort(dialog.files.begin(), dialog.files.end(),
                     [](const PhotoFile& a, const PhotoFile& b) {
                         auto key = [](const photodates::Date& d) {
                             return std::make_tuple(d.year, d.month, d.day,
                                                    d.hour, d.minute, d.second);
                         };
                         return key(a.date) > key(b.date);
                     });
    dialog.here = folder;
    dialog.there = TerminalFolder(g.panes[1 - pane->index]);
    if (_wcsicmp(dialog.there.c_str(), folder.c_str()) == 0) {
        dialog.there.clear();
    }
    dialog.useFileDates = ReadIniInt(L"PhotoFileDates", 1) != 0;
    int layout = ReadIniInt(L"PhotoFolders", 0);
    if (layout > 0 && layout < static_cast<int>(photodates::Layout::Count)) {
        dialog.layout = static_cast<photodates::Layout>(layout);
    }
    if (ShowPhotosWindow(dialog)) {
        MovePhotos(pane, dialog);
    } else {
        FocusView(pane);
    }
}

// From the ... menu, or the menu for an empty spot.
void SortOpenFolderPhotos() {
    Pane* pane = ActivePane();
    SortPhotos(pane, {}, TerminalFolder(pane));
}

void AddPhotosMenu(HMENU menu, const std::vector<std::wstring>& paths) {
    if (paths.size() == 1 && IsFolderPath(paths[0])) {
        AddCompactCommand(menu, kPhotosSort, L"Sort photos in it by date",
                          kGlyphCalendar);
        return;
    }
    size_t photos = 0;
    for (const std::wstring& path : paths) {
        if (photodates::KindOf(LowerText(PathFindExtensionW(path.c_str()))) !=
            photodates::Kind::Other) {
            photos++;
        }
    }
    if (photos >= 2) {
        AddCompactCommand(menu, kPhotosSort, L"Sort photos by date",
                          kGlyphCalendar);
    }
}

bool HandlePhotosCommand(UINT command,
                         Pane* pane,
                         const std::vector<std::wstring>& paths) {
    if (command != kPhotosSort || paths.empty()) {
        return false;
    }
    if (paths.size() == 1 && IsFolderPath(paths[0])) {
        SortPhotos(pane, {}, paths[0]);
        return true;
    }
    std::vector<std::wstring> files = paths;
    std::erase_if(files, IsFolderPath);
    std::wstring folder = TerminalFolder(pane);
    SortPhotos(pane, files,
               folder.empty() && !files.empty() ? FolderOf(files[0]) : folder);
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// Finding similar photos (comparing them is in similar_photos.h)
//
// Shows photos that look alike next to each other, and moves those the user
// picks to the Recycle Bin. At least one photo of each group always stays, and
// nothing is picked until the user does.

constexpr UINT kSimilarFind = 0x7B00;
constexpr WCHAR kSimilarClass[] = L"DualPaneSimilar";
constexpr WCHAR kSimilarGridClass[] = L"DualPaneSimilarGrid";
constexpr UINT kThumbReady = WM_APP + 1;  // To the grid
constexpr int kLookSide = 512;            // Pictures are compared at this size

enum : int {
    ID_SIMILAR_MATCH = 4501,
    ID_SIMILAR_SELECT,
    ID_SIMILAR_DELETE,
    ID_SIMILAR_CLOSE,
};

struct SimilarPhoto {
    duplicates::Item file;
    UINT width = 0;
    UINT height = 0;
    photodates::Date date;
};

using PhotoGroups = std::vector<std::vector<size_t>>;

struct SimilarSearch {
    DuplicateSearch places;
    std::vector<SimilarPhoto> photos;
    std::vector<similar::Photo> looks;  // Of the same photos
    PhotoGroups groups[static_cast<int>(similar::Match::Count)];
    size_t looked = 0;
    size_t unreadable = 0;
    size_t onlineOnly = 0;
};

// Reads a picture the right way up, at most `maxSide` pixels wide and high, on
// white. Pixels are blue, green, red and one unused byte. `width` and `height`
// are the picture's own.
bool ReadSmallPicture(IWICImagingFactory* factory,
                      const std::wstring& path,
                      int maxSide,
                      std::vector<BYTE>& pixels,
                      SIZE& size,
                      UINT& width,
                      UINT& height) {
    // Opened here so that others can still move or delete the file meanwhile.
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    std::unique_ptr<void, decltype(&CloseHandle)> closer(file, CloseHandle);
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(factory->CreateDecoderFromFileHandle(
            reinterpret_cast<ULONG_PTR>(file), nullptr,
            WICDecodeMetadataCacheOnDemand, decoder.Put())) ||
        FAILED(decoder->GetFrame(0, frame.Put())) ||
        FAILED(frame->GetSize(&width, &height)) || !width || !height) {
        return false;
    }
    double scale = std::min(
        1.0, static_cast<double>(maxSide) / std::max(width, height));
    UINT newWidth = std::max(1u, static_cast<UINT>(width * scale + 0.5));
    UINT newHeight = std::max(1u, static_cast<UINT>(height * scale + 0.5));

    ComPtr<IWICBitmapSource> source;
    frame->QueryInterface(IID_PPV_ARGS(source.Put()));
    auto convert = [&] {
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(factory->CreateFormatConverter(converter.Put())) ||
            FAILED(converter->Initialize(
                source.Get(), GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone, nullptr, 0,
                WICBitmapPaletteTypeCustom))) {
            return false;
        }
        source.Reset();
        return SUCCEEDED(converter->QueryInterface(IID_PPV_ARGS(source.Put())));
    };
    auto shrink = [&] {
        if (scale >= 1) {
            return true;
        }
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(factory->CreateBitmapScaler(scaler.Put())) ||
            FAILED(scaler->Initialize(source.Get(), newWidth, newHeight,
                                      WICBitmapInterpolationModeFant))) {
            return false;
        }
        source.Reset();
        return SUCCEEDED(scaler->QueryInterface(IID_PPV_ARGS(source.Put())));
    };
    // JPEGs can be read at a smaller size, which is much faster, but only if
    // they're made smaller first. Pictures with a palette need it after.
    WICPixelFormatGUID format = {};
    frame->GetPixelFormat(&format);
    bool plain = IsEqualGUID(format, GUID_WICPixelFormat24bppBGR);
    if (plain ? !shrink() || !convert() : !convert() || !shrink()) {
        return false;
    }
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(factory->CreateBitmapFromSource(
            source.Get(), WICBitmapCacheOnLoad, bitmap.Put()))) {
        return false;
    }
    TurnUpright(factory, PictureOrientation(frame.Get()), bitmap);
    UINT finalWidth = 0;
    UINT finalHeight = 0;
    bitmap->GetSize(&finalWidth, &finalHeight);
    pixels.resize(static_cast<size_t>(finalWidth) * finalHeight * 4);
    if (!finalWidth || !finalHeight ||
        FAILED(bitmap->CopyPixels(nullptr, finalWidth * 4,
                                  static_cast<UINT>(pixels.size()),
                                  pixels.data()))) {
        return false;
    }
    for (size_t i = 0; i < pixels.size(); i += 4) {
        int behind = 255 - pixels[i + 3];
        if (behind) {
            for (int c = 0; c < 3; c++) {
                pixels[i + c] = static_cast<BYTE>(
                    std::min(255, pixels[i + c] + behind));
            }
        }
        pixels[i + 3] = 255;
    }
    size = {static_cast<LONG>(finalWidth), static_cast<LONG>(finalHeight)};
    if ((finalWidth > finalHeight) != (newWidth > newHeight)) {
        std::swap(width, height);
    }
    return true;
}

// Whether two pictures can be compared by how they look. Cameras' raw files
// aren't: they usually have a JPEG beside them that the user wants to keep.
bool IsComparablePhoto(const std::wstring& path) {
    std::wstring extension = LowerText(PathFindExtensionW(path.c_str()));
    for (PCWSTR raw : {L".dng", L".cr2", L".cr3", L".nef", L".arw", L".orf",
                       L".rw2", L".raf"}) {
        if (extension == raw) {
            return false;
        }
    }
    return photodates::KindOf(extension) == photodates::Kind::Picture;
}

// Runs in the background.
void LookAtPhotos(SimilarSearch& search, FileTask& task) {
    using Identity = duplicates::detail::Identity;
    struct Found {
        SimilarPhoto photo;
        similar::Photo look;
        Identity identity = {};
        bool hasIdentity = false;
        bool ok = false;
    };
    std::vector<Found> found;
    for (duplicates::Item& item :
         ListForDuplicates(search.places, task.cancel)) {
        if (!IsComparablePhoto(item.path) || item.size == 0) {
            continue;
        }
        if (item.attributes & filecheck::kOnlineOnlyAttributes) {
            search.onlineOnly++;  // Looking would download it
            continue;
        }
        Found entry;
        entry.photo.file = std::move(item);
        found.push_back(std::move(entry));
    }
    search.looked = found.size();
    task.total = found.size();

    std::atomic<size_t> next{0};
    auto work = [&] {
        HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        {
            ComPtr<IWICImagingFactory> factory;
            CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                             CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.Put()));
            std::vector<BYTE> pixels;
            for (size_t i; !task.cancel && (i = next++) < found.size();) {
                Found& entry = found[i];
                const duplicates::Item& file = entry.photo.file;
                SIZE size = {};
                if (factory &&
                    ReadSmallPicture(factory.Get(), file.path, kLookSide,
                                     pixels, size, entry.photo.width,
                                     entry.photo.height)) {
                    entry.look.look =
                        similar::LookAt(pixels.data(), size.cx, size.cy,
                                        static_cast<size_t>(size.cx) * 4);
                    entry.look.pixels =
                        static_cast<uint64_t>(entry.photo.width) *
                        entry.photo.height;
                    entry.look.size = file.size;
                    PhotoFile dated;
                    dated.path = file.path;
                    ReadPhotoDate(dated);
                    entry.ok = !dated.path.empty();
                    entry.photo.date = dated.date;
                    // Copying files can give them all the same file date, and
                    // some names only have the day.
                    const photodates::Date& date = dated.date;
                    if (dated.source != DateSource::File &&
                        (date.hour || date.minute || date.second)) {
                        entry.look.taken =
                            photodates::DaysFromDate(date.year, date.month,
                                                     date.day) *
                                86400 +
                            date.hour * 3600 + date.minute * 60 + date.second;
                    }
                    filecheck::File opened(file.path);
                    BY_HANDLE_FILE_INFORMATION info = {};
                    if (opened.Ok() &&
                        GetFileInformationByHandle(opened.Get(), &info)) {
                        entry.identity = {info.dwVolumeSerialNumber,
                                          info.nFileIndexHigh,
                                          info.nFileIndexLow};
                        entry.hasIdentity =
                            info.nFileIndexHigh || info.nFileIndexLow;
                    }
                }
                task.Add(1);
            }
        }
        if (SUCCEEDED(com)) {
            CoUninitialize();
        }
    };
    std::vector<std::thread> threads;
    unsigned count = std::clamp(std::thread::hardware_concurrency(), 2u, 6u);
    for (unsigned i = 1; i < count && i < found.size(); i++) {
        threads.emplace_back(work);
    }
    work();
    for (std::thread& thread : threads) {
        thread.join();
    }
    if (task.cancel) {
        return;
    }

    // Newest first
    std::stable_sort(found.begin(), found.end(),
                     [](const Found& a, const Found& b) {
                         auto key = [](const photodates::Date& d) {
                             return std::make_tuple(d.year, d.month, d.day,
                                                    d.hour, d.minute, d.second);
                         };
                         return key(a.photo.date) > key(b.photo.date);
                     });
    std::set<Identity> seen;
    size_t target = SIZE_MAX;
    // The target first, so another name for it isn't what stays in the list.
    for (const Found& entry : found) {
        if (entry.ok && entry.hasIdentity &&
            entry.photo.file.path == search.places.target) {
            seen.insert(entry.identity);
        }
    }
    for (Found& entry : found) {
        bool isTarget = !search.places.target.empty() &&
                        entry.photo.file.path == search.places.target;
        if (!entry.ok) {
            search.unreadable++;
            continue;
        }
        if (entry.hasIdentity && !isTarget &&
            !seen.insert(entry.identity).second) {
            continue;  // Another name for a file that is already there
        }
        if (isTarget) {
            target = search.photos.size();
        }
        search.photos.push_back(std::move(entry.photo));
        search.looks.push_back(entry.look);
    }
    for (int i = 0; i < static_cast<int>(similar::Match::Count); i++) {
        auto match = static_cast<similar::Match>(i);
        if (search.places.target.empty()) {
            search.groups[i] = similar::Group(
                search.looks, match, [&] { return task.cancel.load(); });
        } else if (target != SIZE_MAX) {
            auto like = similar::Like(search.looks, target, match);
            if (like.size() > 1) {
                search.groups[i] = {std::move(like)};
            }
        }
    }
}

// Reads the pictures that are in view, in the background.
class ThumbLoader {
   public:
    struct Thumb {
        HBITMAP bitmap = nullptr;  // None if it can't be read
        SIZE size = {};
        ~Thumb() {
            if (bitmap) {
                DeleteObject(bitmap);
            }
        }
    };

    ThumbLoader(HWND window, const std::vector<SimilarPhoto>& photos, int side)
        : window_(window), photos_(photos), side_(side) {
        for (int i = 0; i < 3; i++) {
            threads_.emplace_back([this] { Work(); });
        }
    }
    ~ThumbLoader() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        for (std::thread& thread : threads_) {
            thread.join();
        }
        MSG msg;
        while (PeekMessageW(&msg, window_, kThumbReady, kThumbReady,
                            PM_REMOVE)) {
            delete reinterpret_cast<Thumb*>(msg.lParam);
        }
    }
    ThumbLoader(const ThumbLoader&) = delete;
    ThumbLoader& operator=(const ThumbLoader&) = delete;

    // Forgets what was wanted before: it may be out of view by now.
    void Want(std::vector<size_t> photos) {
        {
            std::lock_guard lock(mutex_);
            std::erase_if(photos, [&](size_t i) { return busy_.count(i); });
            wanted_.assign(photos.begin(), photos.end());
        }
        wake_.notify_all();
    }
    // The window has what was sent.
    void Received(size_t photo) {
        std::lock_guard lock(mutex_);
        busy_.erase(photo);
    }

   private:
    void Work() {
        HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        {
            ComPtr<IWICImagingFactory> factory;
            CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                             CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.Put()));
            std::vector<BYTE> pixels;
            for (;;) {
                size_t photo;
                {
                    std::unique_lock lock(mutex_);
                    wake_.wait(lock,
                               [this] { return stop_ || !wanted_.empty(); });
                    if (stop_) {
                        break;
                    }
                    photo = wanted_.front();
                    wanted_.pop_front();
                    busy_.insert(photo);
                }
                auto thumb = std::make_unique<Thumb>();
                UINT width, height;
                if (factory &&
                    ReadSmallPicture(factory.Get(), photos_[photo].file.path,
                                     side_, pixels, thumb->size, width,
                                     height)) {
                    BITMAPINFO info = {};
                    info.bmiHeader.biSize = sizeof(info.bmiHeader);
                    info.bmiHeader.biWidth = thumb->size.cx;
                    info.bmiHeader.biHeight = -thumb->size.cy;
                    info.bmiHeader.biPlanes = 1;
                    info.bmiHeader.biBitCount = 32;
                    void* bits = nullptr;
                    thumb->bitmap = CreateDIBSection(
                        nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
                    if (thumb->bitmap) {
                        memcpy(bits, pixels.data(), pixels.size());
                    }
                }
                if (PostMessageW(window_, kThumbReady, photo,
                                 reinterpret_cast<LPARAM>(thumb.get()))) {
                    thumb.release();
                }
            }
        }
        if (SUCCEEDED(com)) {
            CoUninitialize();
        }
    }

    HWND window_;
    const std::vector<SimilarPhoto>& photos_;
    int side_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<size_t> wanted_;
    std::set<size_t> busy_;
    bool stop_ = false;
    std::vector<std::thread> threads_;
};

struct SimilarDialog {
    struct Tile {
        RECT rc;  // In the whole list, before scrolling
        size_t photo;
        size_t group;
    };
    struct Title {
        RECT rc;
        RECT link;
        std::wstring text;
        size_t group;
    };
    HWND window = nullptr;
    HWND grid = nullptr;
    HWND matchButton = nullptr;
    HWND select = nullptr;
    HWND remove = nullptr;
    HWND close = nullptr;
    HFONT headingFont = nullptr;
    RECT headingRect = {};
    RECT hintRect = {};
    RECT summaryRect = {};
    std::wstring heading;
    std::wstring summary;
    std::wstring leftOut;
    SimilarSearch* search = nullptr;
    similar::Match match = similar::Match::Normal;
    std::vector<bool> chosen;  // By photo
    std::vector<size_t> best;  // By group
    std::vector<Tile> tiles;
    std::vector<Title> titles;
    std::map<size_t, std::unique_ptr<ThumbLoader::Thumb>> thumbs;
    std::unique_ptr<ThumbLoader> loader;
    int contentHeight = 0;
    int scroll = 0;
    int wheel = 0;
    int focus = 0;       // A tile
    int hotTitle = -1;   // The one whose link the mouse is on
    bool clickChanged = false;
    bool done = false;
    bool apply = false;

    const PhotoGroups& Groups() const {
        return search->groups[static_cast<int>(match)];
    }
};

PCWSTR kMatchNames[] = {L"Same picture", L"Similar shots", L"Loosely alike"};

int SimilarPictureHeight() { return S(140); }

void ScrollSimilar(SimilarDialog& dialog, int to) {
    RECT rc;
    GetClientRect(dialog.grid, &rc);
    int most = std::max(0, dialog.contentHeight - static_cast<int>(rc.bottom));
    dialog.scroll = std::clamp(to, 0, most);
    SCROLLINFO info = {sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS |
                                         SIF_DISABLENOSCROLL};
    info.nMax = std::max(0, dialog.contentHeight - 1);
    info.nPage = rc.bottom;
    info.nPos = dialog.scroll;
    SetScrollInfo(dialog.grid, SB_VERT, &info, TRUE);
    InvalidateRect(dialog.grid, nullptr, FALSE);
}

// Places the groups below each other, and each one's photos in rows.
void LayoutSimilar(SimilarDialog& dialog) {
    RECT rc;
    GetClientRect(dialog.grid, &rc);
    dialog.tiles.clear();
    dialog.titles.clear();
    int pad = S(12);
    int gap = S(10);
    int width = std::max(static_cast<int>(rc.right), S(300)) - 2 * pad;
    int columns = std::max(1, (width + gap) / (S(180) + gap));
    int tileWidth = (width + gap) / columns - gap;
    int tileHeight = SimilarPictureHeight() + S(68);
    int y = pad;
    const PhotoGroups& groups = dialog.Groups();
    for (size_t i = 0; i < groups.size(); i++) {
        const auto& photos = dialog.search->photos;
        auto dated = [&](size_t photo) {
            return PhotoDateText(photos[photo].date);
        };
        std::wstring first = dated(groups[i].front());
        std::wstring last = dated(groups[i].back());
        SimilarDialog::Title title = {};
        title.group = i;
        title.rc = {pad, y, pad + width, y + S(30)};
        title.link = {pad + width - S(150), y, pad + width, y + S(30)};
        title.text = CountLarge(groups[i].size(), L"photo", L"photos") +
                     L"  \u00B7  " + first;
        if (first != last && dialog.search->places.target.empty()) {
            title.text += L" and " + last;
            if (groups[i].size() > 2) {
                title.text = CountLarge(groups[i].size(), L"photo", L"photos") +
                             L"  \u00B7  " + last + L" to " + first;
            }
        }
        dialog.titles.push_back(std::move(title));
        y += S(34);
        for (size_t j = 0; j < groups[i].size(); j++) {
            int column = static_cast<int>(j % columns);
            if (j && column == 0) {
                y += tileHeight + gap;
            }
            int x = pad + column * (tileWidth + gap);
            dialog.tiles.push_back(
                {{x, y, x + tileWidth, y + tileHeight}, groups[i][j], i});
        }
        y += tileHeight + S(20);
    }
    dialog.contentHeight = y;
    dialog.focus = std::clamp(dialog.focus, 0,
                              std::max(0, static_cast<int>(dialog.tiles.size()) - 1));
}

void UpdateSimilar(SimilarDialog& dialog, bool lastOne = false) {
    int count = 0;
    ULONGLONG bytes = 0;
    for (size_t i = 0; i < dialog.chosen.size(); i++) {
        if (dialog.chosen[i]) {
            count++;
            bytes += dialog.search->photos[i].file.size;
        }
    }
    if (count == 0) {
        dialog.summary = dialog.leftOut.empty()
                             ? L"Nothing is selected yet."
                             : L"Nothing is selected yet. " + dialog.leftOut;
    } else {
        dialog.summary = CountText(count, L"photo", L"photos") +
                         L" selected, " + FormatBytes(bytes) + L".";
    }
    if (lastOne) {
        dialog.summary = L"One photo of each group always stays. " +
                         (count ? dialog.summary : L"");
        MessageBeep(MB_ICONINFORMATION);
    }
    EnableWindow(dialog.remove, count > 0);
    InvalidateRect(dialog.grid, nullptr, FALSE);
    InvalidateRect(dialog.window, &dialog.summaryRect, FALSE);
}

// For the groups at the current match.
void RefreshSimilar(SimilarDialog& dialog) {
    const PhotoGroups& groups = dialog.Groups();
    size_t count = 0;
    dialog.best.clear();
    for (const auto& group : groups) {
        count += group.size();
        dialog.best.push_back(similar::Best(dialog.search->looks, group));
    }
    const std::wstring& target = dialog.search->places.target;
    if (groups.empty()) {
        dialog.heading = L"No photos are this much alike";
    } else if (!target.empty()) {
        dialog.heading =
            CountLarge(count - 1, L"photo looks", L"photos look") +
            L" like \"" + ShortName(FileNameOf(target), 40) + L"\"";
    } else {
        dialog.heading = CountLarge(count, L"photo", L"photos") + L" in " +
                         CountLarge(groups.size(), L"group", L"groups") +
                         L" look alike";
    }
    dialog.chosen.assign(dialog.search->photos.size(), false);
    SetWindowTextW(dialog.matchButton,
                   (std::wstring(L"Match: ") +
                    kMatchNames[static_cast<int>(dialog.match)])
                       .c_str());
    EnableWindow(dialog.select, !groups.empty());
    dialog.focus = 0;
    dialog.hotTitle = -1;
    LayoutSimilar(dialog);
    ScrollSimilar(dialog, 0);
    InvalidateRect(dialog.window, nullptr, FALSE);
    InvalidateRect(dialog.matchButton, nullptr, FALSE);
    InvalidateRect(dialog.select, nullptr, FALSE);
    UpdateSimilar(dialog);
}

// What screen readers read out for the photo that has the focus.
void DescribeSimilar(SimilarDialog& dialog) {
    std::wstring text = L"No photos";
    if (dialog.focus < static_cast<int>(dialog.tiles.size())) {
        const auto& tile = dialog.tiles[dialog.focus];
        text = FileNameOf(dialog.search->photos[tile.photo].file.path) +
               (dialog.chosen[tile.photo] ? L", selected" : L", not selected") +
               (dialog.best[tile.group] == tile.photo ? L", best" : L"") +
               L", group " + std::to_wstring(tile.group + 1);
    }
    SetWindowTextW(dialog.grid, text.c_str());
}

bool ToggleSimilar(SimilarDialog& dialog, int index) {
    if (index < 0 || index >= static_cast<int>(dialog.tiles.size())) {
        return false;
    }
    const auto& tile = dialog.tiles[index];
    const std::vector<size_t>& group = dialog.Groups()[tile.group];
    dialog.chosen[tile.photo] = !dialog.chosen[tile.photo];
    bool all = std::all_of(group.begin(), group.end(),
                           [&](size_t photo) { return dialog.chosen[photo]; });
    if (all) {
        dialog.chosen[tile.photo] = false;
    }
    UpdateSimilar(dialog, all);
    return !all;
}

void KeepOnly(SimilarDialog& dialog, size_t group, size_t keep) {
    for (size_t photo : dialog.Groups()[group]) {
        dialog.chosen[photo] = photo != keep;
    }
}

bool OnlyBestIsKept(const SimilarDialog& dialog, size_t group) {
    const auto& photos = dialog.Groups()[group];
    return std::all_of(photos.begin(), photos.end(), [&](size_t photo) {
        return dialog.chosen[photo] == (photo != dialog.best[group]);
    });
}

// The link above a group
void ToggleKeepBest(SimilarDialog& dialog, size_t group) {
    if (OnlyBestIsKept(dialog, group)) {
        for (size_t photo : dialog.Groups()[group]) {
            dialog.chosen[photo] = false;
        }
    } else {
        KeepOnly(dialog, group, dialog.best[group]);
    }
    UpdateSimilar(dialog);
}

void OpenSimilar(SimilarDialog& dialog, int index) {
    if (index >= 0 && index < static_cast<int>(dialog.tiles.size())) {
        ShellExecuteW(
            dialog.window, nullptr,
            dialog.search->photos[dialog.tiles[index].photo].file.path.c_str(),
            nullptr, nullptr, SW_SHOWNORMAL);
    }
}

// Asks for the pictures in view and just below, and lets go of others when
// there are many.
void LoadSimilarThumbs(SimilarDialog& dialog) {
    RECT rc;
    GetClientRect(dialog.grid, &rc);
    std::vector<size_t> wanted;
    std::set<size_t> near_;
    for (const auto& tile : dialog.tiles) {
        int top = tile.rc.top - dialog.scroll;
        int bottom = tile.rc.bottom - dialog.scroll;
        if (bottom > -2 * rc.bottom && top < 3 * rc.bottom) {
            near_.insert(tile.photo);
        }
        if (bottom > 0 && top < rc.bottom * 3 / 2 &&
            !dialog.thumbs.count(tile.photo)) {
            wanted.push_back(tile.photo);
        }
    }
    if (dialog.thumbs.size() > 300) {
        std::erase_if(dialog.thumbs, [&](const auto& entry) {
            return !near_.count(entry.first);
        });
    }
    if (dialog.loader) {
        dialog.loader->Want(std::move(wanted));
    }
}

void FrameTile(HDC dc, RECT rc, COLORREF color, int thickness) {
    HBRUSH brush = CreateSolidBrush(color);
    for (int i = 0; i < thickness; i++) {
        FrameRect(dc, &rc, brush);
        InflateRect(&rc, -1, -1);
    }
    DeleteObject(brush);
}

void PaintSimilarTile(SimilarDialog& dialog, HDC dc, int index) {
    const auto& tile = dialog.tiles[index];
    const SimilarPhoto& photo = dialog.search->photos[tile.photo];
    bool chosen = dialog.chosen[tile.photo];
    RECT rc = tile.rc;
    OffsetRect(&rc, 0, -dialog.scroll);
    RECT picture = {rc.left, rc.top, rc.right,
                    rc.top + SimilarPictureHeight()};
    FillRect(dc, &picture, g.barBrush);
    auto thumb = dialog.thumbs.find(tile.photo);
    if (thumb != dialog.thumbs.end() && !thumb->second->bitmap) {
        DrawGlyph(dc, kGlyphPicture, g.iconFont, picture, g.colors.subtle);
    } else if (thumb != dialog.thumbs.end()) {
        SIZE size = thumb->second->size;
        int width = picture.right - picture.left;
        int height = picture.bottom - picture.top;
        double scale = std::min({1.0, static_cast<double>(width) / size.cx,
                                 static_cast<double>(height) / size.cy});
        int w = std::max(1, static_cast<int>(size.cx * scale));
        int h = std::max(1, static_cast<int>(size.cy * scale));
        HDC memory = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(memory, thumb->second->bitmap);
        BLENDFUNCTION blend = {AC_SRC_OVER, 0,
                               static_cast<BYTE>(chosen ? 90 : 255), 0};
        AlphaBlend(dc, picture.left + (width - w) / 2,
                   picture.top + (height - h) / 2, w, h, memory, 0, 0, size.cx,
                   size.cy, blend);
        SelectObject(memory, old);
        DeleteDC(memory);
    }

    RECT box = {picture.left + S(6), picture.top + S(6), picture.left + S(32),
                picture.top + S(32)};
    FillRect(dc, &box, g.editBrush);
    DrawGlyph(dc, chosen ? kGlyphCheckboxChecked : kGlyphCheckbox, g.iconFont,
              box, chosen ? g.colors.accent : g.colors.text);
    HGDIOBJ oldFont = SelectObject(dc, g.textFont);
    if (dialog.best[tile.group] == tile.photo) {
        SIZE size = {};
        GetTextExtentPoint32W(dc, L"Best", 4, &size);
        RECT badge = {picture.right - S(6) - size.cx - S(16),
                      picture.top + S(6), picture.right - S(6),
                      picture.top + S(30)};
        HBRUSH brush = CreateSolidBrush(g.colors.accent);
        FillRect(dc, &badge, brush);
        DeleteObject(brush);
        SetTextColor(dc, g.colors.onAccent);
        DrawTextW(dc, L"Best", -1, &badge,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    std::wstring folder = FolderOf(photo.file.path);
    std::wstring lines[] = {
        FileNameOf(photo.file.path),
        std::to_wstring(photo.width) + L" \u00D7 " +
            std::to_wstring(photo.height) + L"  \u00B7  " +
            FormatBytes(photo.file.size),
        folder.size() <= 3 ? folder : FileNameOf(folder)};
    RECT line = {rc.left + S(2), picture.bottom + S(4), rc.right - S(2),
                 picture.bottom + S(24)};
    for (int i = 0; i < 3; i++) {
        SetTextColor(dc, i == 0 && !chosen ? g.colors.text : g.colors.subtle);
        DrawTextW(dc, lines[i].c_str(), -1, &line,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
        OffsetRect(&line, 0, S(20));
    }
    SelectObject(dc, oldFont);
    if (index == dialog.focus && GetFocus() == dialog.grid) {
        InflateRect(&rc, S(3), S(3));
        FrameTile(dc, rc, g.colors.accent, S(2));
    }
}

void PaintSimilar(SimilarDialog& dialog, HDC target) {
    RECT rc;
    GetClientRect(dialog.grid, &rc);
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, std::max(1L, rc.right),
                                            std::max(1L, rc.bottom));
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    FillRect(dc, &rc, g.editBrush);
    SetBkMode(dc, TRANSPARENT);
    SetStretchBltMode(dc, HALFTONE);
    UINT format = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS;
    if (dialog.tiles.empty()) {
        SetTextColor(dc, g.colors.subtle);
        HGDIOBJ old = SelectObject(dc, g.textFont);
        DrawTextW(dc, L"Choose a looser match below to see more.", -1, &rc,
                  format | DT_CENTER);
        SelectObject(dc, old);
    }
    for (size_t i = 0; i < dialog.titles.size(); i++) {
        const auto& title = dialog.titles[i];
        RECT line = title.rc;
        RECT link = title.link;
        OffsetRect(&line, 0, -dialog.scroll);
        OffsetRect(&link, 0, -dialog.scroll);
        if (line.bottom <= 0 || line.top >= rc.bottom) {
            continue;
        }
        line.right = link.left;
        HGDIOBJ old = SelectObject(dc, g.boldFont);
        SetTextColor(dc, g.colors.text);
        DrawTextW(dc, title.text.c_str(), -1, &line, format | DT_LEFT);
        SelectObject(dc, g.textFont);
        if (static_cast<int>(i) == dialog.hotTitle) {
            HBRUSH brush = CreateSolidBrush(g.colors.hover);
            FillRect(dc, &link, brush);
            DeleteObject(brush);
        }
        SetTextColor(dc, g.colors.accent);
        link.right -= S(8);
        DrawTextW(dc,
                  OnlyBestIsKept(dialog, title.group) ? L"Keep all"
                                                      : L"Keep only the best",
                  -1, &link, format | DT_RIGHT);
        SelectObject(dc, old);
    }
    for (int i = 0; i < static_cast<int>(dialog.tiles.size()); i++) {
        const RECT& tile = dialog.tiles[i].rc;
        if (tile.bottom + S(4) > dialog.scroll &&
            tile.top - S(4) < dialog.scroll + rc.bottom) {
            PaintSimilarTile(dialog, dc, i);
        }
    }
    BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

// Moves the focus and brings that photo into view.
void FocusSimilar(SimilarDialog& dialog, int index) {
    if (dialog.tiles.empty()) {
        return;
    }
    dialog.focus =
        std::clamp(index, 0, static_cast<int>(dialog.tiles.size()) - 1);
    RECT rc;
    GetClientRect(dialog.grid, &rc);
    const auto& tile = dialog.tiles[dialog.focus];
    int top = static_cast<int>(tile.rc.top) - S(46);
    int to = dialog.scroll;
    if (tile.rc.bottom + S(12) > to + rc.bottom) {
        to = tile.rc.bottom + S(12) - rc.bottom;
    }
    if (top < to) {
        to = top;
    }
    ScrollSimilar(dialog, to);
    DescribeSimilar(dialog);
}

// The photo above or below: the closest one in the next row of that direction.
int SimilarRowFrom(const SimilarDialog& dialog, int index, int direction) {
    const auto& tiles = dialog.tiles;
    int count = static_cast<int>(tiles.size());
    int row = -1;
    int best = index;
    for (int i = index + direction; i >= 0 && i < count; i += direction) {
        if (tiles[i].rc.top == tiles[index].rc.top) {
            continue;
        }
        if (row >= 0 && tiles[i].rc.top != row) {
            break;
        }
        if (row < 0 || std::abs(tiles[i].rc.left - tiles[index].rc.left) <
                           std::abs(tiles[best].rc.left - tiles[index].rc.left)) {
            best = i;
        }
        row = tiles[i].rc.top;
    }
    return best;
}

LRESULT CALLBACK SimilarGridProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                                 LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog =
        reinterpret_cast<SimilarDialog*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog || !dialog->grid) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    POINT at = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) + dialog->scroll};
    auto tileAt = [&] {
        for (int i = 0; i < static_cast<int>(dialog->tiles.size()); i++) {
            if (PtInRect(&dialog->tiles[i].rc, at)) {
                return i;
            }
        }
        return -1;
    };
    auto linkAt = [&] {
        for (int i = 0; i < static_cast<int>(dialog->titles.size()); i++) {
            if (PtInRect(&dialog->titles[i].link, at)) {
                return i;
            }
        }
        return -1;
    };
    RECT rc;
    GetClientRect(hWnd, &rc);
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            PaintSimilar(*dialog, dc);
            EndPaint(hWnd, &ps);
            LoadSimilarThumbs(*dialog);
            return 0;
        }
        case kThumbReady:
            dialog->thumbs[wParam].reset(
                reinterpret_cast<ThumbLoader::Thumb*>(lParam));
            if (dialog->loader) {
                dialog->loader->Received(wParam);
            }
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            DescribeSimilar(*dialog);
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;
        case WM_GETDLGCODE: {
            auto* msg = reinterpret_cast<MSG*>(lParam);
            return DLGC_WANTARROWS |
                   (msg && msg->message == WM_KEYDOWN && msg->wParam == VK_RETURN
                        ? DLGC_WANTMESSAGE
                        : 0);
        }
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            SetFocus(hWnd);
            bool twice = uMsg == WM_LBUTTONDBLCLK;
            int link = linkAt();
            if (link >= 0) {
                ToggleKeepBest(*dialog, dialog->titles[link].group);
                return 0;
            }
            int tile = tileAt();
            if (tile < 0) {
                return 0;
            }
            const RECT& place = dialog->tiles[tile].rc;
            bool onBox = at.x < place.left + S(36) && at.y < place.top + S(36);
            if (twice && !onBox && tile == dialog->focus) {
                if (dialog->clickChanged) {
                    ToggleSimilar(*dialog, tile);  // As before the first click
                }
                OpenSimilar(*dialog, tile);
                return 0;
            }
            dialog->focus = tile;
            dialog->clickChanged = ToggleSimilar(*dialog, tile);
            DescribeSimilar(*dialog);
            return 0;
        }
        case WM_MOUSEMOVE: {
            int link = linkAt();
            if (link != dialog->hotTitle) {
                dialog->hotTitle = link;
                InvalidateRect(hWnd, nullptr, FALSE);
                TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hWnd, 0};
                TrackMouseEvent(&track);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (dialog->hotTitle >= 0) {
                dialog->hotTitle = -1;
                InvalidateRect(hWnd, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSEWHEEL: {
            dialog->wheel -= GET_WHEEL_DELTA_WPARAM(wParam) * S(120);
            int by = dialog->wheel / WHEEL_DELTA;
            dialog->wheel -= by * WHEEL_DELTA;
            ScrollSimilar(*dialog, dialog->scroll + by);
            return 0;
        }
        case WM_VSCROLL: {
            SCROLLINFO info = {sizeof(info), SIF_TRACKPOS};
            GetScrollInfo(hWnd, SB_VERT, &info);
            int to = dialog->scroll;
            switch (LOWORD(wParam)) {
                case SB_LINEUP: to -= S(40); break;
                case SB_LINEDOWN: to += S(40); break;
                case SB_PAGEUP: to -= rc.bottom - S(40); break;
                case SB_PAGEDOWN: to += rc.bottom - S(40); break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: to = info.nTrackPos; break;
                case SB_TOP: to = 0; break;
                case SB_BOTTOM: to = dialog->contentHeight; break;
            }
            ScrollSimilar(*dialog, to);
            return 0;
        }
        case WM_KEYDOWN: {
            int last = static_cast<int>(dialog->tiles.size()) - 1;
            int focus = dialog->focus;
            if (last < 0) {
                return 0;
            }
            switch (wParam) {
                case VK_LEFT: FocusSimilar(*dialog, focus - 1); break;
                case VK_RIGHT: FocusSimilar(*dialog, focus + 1); break;
                case VK_UP:
                    FocusSimilar(*dialog, SimilarRowFrom(*dialog, focus, -1));
                    break;
                case VK_DOWN:
                    FocusSimilar(*dialog, SimilarRowFrom(*dialog, focus, 1));
                    break;
                case VK_PRIOR:
                    for (int i = 0; i < 3; i++) {
                        focus = SimilarRowFrom(*dialog, focus, -1);
                    }
                    FocusSimilar(*dialog, focus);
                    break;
                case VK_NEXT:
                    for (int i = 0; i < 3; i++) {
                        focus = SimilarRowFrom(*dialog, focus, 1);
                    }
                    FocusSimilar(*dialog, focus);
                    break;
                case VK_HOME: FocusSimilar(*dialog, 0); break;
                case VK_END: FocusSimilar(*dialog, last); break;
                case VK_SPACE:
                    ToggleSimilar(*dialog, focus);
                    DescribeSimilar(*dialog);
                    break;
                case VK_RETURN: OpenSimilar(*dialog, focus); break;
            }
            return 0;
        }
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

void ChooseSimilarMatch(SimilarDialog& dialog) {
    HMENU menu = CreatePopupMenu();
    PCWSTR notes[] = {L"Smaller, edited or saved again",
                      L"Also shots of the same thing", L"May include others"};
    for (int i = 0; i < static_cast<int>(similar::Match::Count); i++) {
        AppendMenuItem(menu, 1 + i,
                       (std::wstring(kMatchNames[i]) + L"\t" + notes[i]).c_str(),
                       i == static_cast<int>(dialog.match), true);
    }
    if (int command =
            ShowPhotosMenu(menu, dialog.matchButton, dialog.window)) {
        auto match = static_cast<similar::Match>(command - 1);
        if (match != dialog.match) {
            dialog.match = match;
            WriteIniInt(L"SimilarMatch", command - 1);
            RefreshSimilar(dialog);
        }
    }
}

void ShowSimilarSelectMenu(SimilarDialog& dialog) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 1, L"All but the best of each group");
    AppendMenuW(menu, MF_STRING, 2, L"All but the newest");
    AppendMenuW(menu, MF_STRING, 3, L"All but the oldest");
    const std::wstring& target = dialog.search->places.target;
    if (!target.empty()) {
        AppendMenuW(menu, MF_STRING, 4, L"All but the photo you right-clicked");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 5, L"None");
    int command = ShowPhotosMenu(menu, dialog.select, dialog.window);
    if (command == 0) {
        return;
    }
    const PhotoGroups& groups = dialog.Groups();
    for (size_t i = 0; i < groups.size(); i++) {
        // Photos are numbered from new to old.
        size_t keep = dialog.best[i];
        if (command == 2) {
            keep = *std::min_element(groups[i].begin(), groups[i].end());
        } else if (command == 3) {
            keep = *std::max_element(groups[i].begin(), groups[i].end());
        } else if (command == 4) {
            keep = groups[i].front();
        }
        KeepOnly(dialog, i, keep);
    }
    if (command == 5) {
        dialog.chosen.assign(dialog.chosen.size(), false);
    }
    UpdateSimilar(dialog);
}

LRESULT CALLBACK SimilarWndProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                                LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog =
        reinterpret_cast<SimilarDialog*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            FillRect(dc, &rc, g.barBrush);
            SetBkMode(dc, TRANSPARENT);
            UINT line = DT_LEFT | DT_SINGLELINE | DT_VCENTER |
                        DT_END_ELLIPSIS | DT_NOPREFIX;
            SetTextColor(dc, g.colors.text);
            HGDIOBJ oldFont = SelectObject(dc, dialog->headingFont);
            DrawTextW(dc, dialog->heading.c_str(), -1, &dialog->headingRect,
                      line);
            SelectObject(dc, g.textFont);
            DrawTextW(dc, dialog->summary.c_str(), -1, &dialog->summaryRect,
                      line);
            SetTextColor(dc, g.colors.subtle);
            DrawTextW(dc,
                      L"Click the photos you don't need. Double-click one to "
                      L"see it at full size.",
                      -1, &dialog->hintRect, line);
            SelectObject(dc, oldFont);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_DRAWITEM:
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED) {
                switch (LOWORD(wParam)) {
                    case ID_SIMILAR_MATCH:
                        ChooseSimilarMatch(*dialog);
                        break;
                    case ID_SIMILAR_SELECT:
                        ShowSimilarSelectMenu(*dialog);
                        break;
                    case ID_SIMILAR_DELETE:
                        dialog->apply = true;
                        dialog->done = true;
                        break;
                    case ID_SIMILAR_CLOSE:
                        dialog->done = true;
                        break;
                }
                return 0;
            }
            break;
        case WM_CLOSE:
            dialog->done = true;
            return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// Shows the photos. Returns true if the picked ones should go.
bool ShowSimilarWindow(SimilarDialog& dialog) {
    LOGFONTW headingFont = {};
    GetObjectW(g.textFont, sizeof(headingFont), &headingFont);
    headingFont.lfHeight = headingFont.lfHeight * 4 / 3;
    headingFont.lfWeight = FW_SEMIBOLD;
    dialog.headingFont = CreateFontIndirectW(&headingFont);

    RECT owner;
    GetWindowRect(g.main, &owner);
    int margin = S(24);
    int buttonHeight = S(34);
    int width = std::max(
        S(760),
        std::min(S(1280), static_cast<int>(owner.right - owner.left) - S(80)));
    int inner = width - 2 * margin;
    int y = margin;
    dialog.headingRect = {margin, y, width - margin, y + S(32)};
    y += S(34);
    dialog.hintRect = {margin, y, width - margin, y + S(24)};
    y += S(34);
    int gridTop = y;
    int gridHeight = std::max(
        S(280),
        std::min(S(760), static_cast<int>(owner.bottom - owner.top) - S(280)));
    y += gridHeight + S(10);
    dialog.summaryRect = {margin, y, width - margin, y + S(24)};
    y += S(36);
    int buttonsTop = y;
    y += buttonHeight + margin;

    RECT frame = {0, 0, width, y};
    AdjustWindowRectExForDpi(&frame, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE,
                             WS_EX_DLGMODALFRAME, g.dpi);
    int frameWidth = frame.right - frame.left;
    int frameHeight = frame.bottom - frame.top;
    int x = owner.left + (owner.right - owner.left - frameWidth) / 2;
    int top = owner.top + (owner.bottom - owner.top - frameHeight) / 3;
    dialog.window = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kSimilarClass,
        L"Similar photos",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, x,
        std::max(static_cast<int>(owner.top), top), frameWidth, frameHeight,
        g.main, nullptr, g.instance, &dialog);
    if (!dialog.window) {
        DeleteObject(dialog.headingFont);
        return false;
    }
    StyleDialogWindow(dialog.window, false);

    dialog.grid = CreateWindowExW(
        0, kSimilarGridClass, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL, margin, gridTop, inner,
        gridHeight, dialog.window, nullptr, g.instance, &dialog);
    if (g.dark) {
        SetWindowTheme(dialog.grid, L"DarkMode_Explorer", nullptr);
    }

    // As wide as its longest name.
    dialog.matchButton =
        CreateButton(dialog.window, ID_SIMILAR_MATCH, kGlyphPicture,
                     L"Match: Loosely alike", nullptr);
    dialog.select = CreateButton(dialog.window, ID_SIMILAR_SELECT,
                                 kGlyphCheckboxChecked, L"Select...", nullptr);
    dialog.remove = CreateButton(dialog.window, ID_SIMILAR_DELETE, kGlyphDelete,
                                 L"Move to Recycle Bin", nullptr);
    dialog.close = CreateButton(dialog.window, ID_SIMILAR_CLOSE, kGlyphClose,
                                L"Close", nullptr);
    SetPropW(dialog.remove, L"primary", reinterpret_cast<HANDLE>(1));
    int matchWidth = LabelButtonWidth(dialog.matchButton) + S(10);
    int selectWidth = std::max(LabelButtonWidth(dialog.select), S(90));
    int removeWidth = LabelButtonWidth(dialog.remove);
    int closeWidth = std::max(LabelButtonWidth(dialog.close), S(90));
    int right = width - margin;
    struct {
        HWND button;
        int x;
        int width;
    } places[] = {
        {dialog.matchButton, margin, matchWidth},
        {dialog.select, margin + matchWidth + S(8), selectWidth},
        {dialog.remove, right - closeWidth - S(8) - removeWidth, removeWidth},
        {dialog.close, right - closeWidth, closeWidth},
    };
    HWND after = dialog.grid;
    for (const auto& place : places) {
        SetWindowPos(place.button, after, place.x, buttonsTop, place.width,
                     buttonHeight, SWP_NOACTIVATE);
        SetWindowLongPtrW(place.button, GWL_STYLE,
                          GetWindowLongPtrW(place.button, GWL_STYLE) |
                              WS_TABSTOP);
        after = place.button;
    }
    dialog.loader = std::make_unique<ThumbLoader>(
        dialog.grid, dialog.search->photos, S(260));
    RefreshSimilar(dialog);

    EnableWindow(g.main, FALSE);
    ShowWindow(dialog.window, SW_SHOW);
    SetFocus(dialog.grid);

    MSG msg = {};
    bool quit = false;
    while (!dialog.done) {
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {
            quit = true;
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            dialog.done = true;
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            GetParent(msg.hwnd) == dialog.window && msg.hwnd != dialog.grid) {
            SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
            continue;
        }
        if (IsDialogMessageW(dialog.window, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    dialog.loader.reset();  // It mustn't have files open when they're deleted
    dialog.thumbs.clear();
    EnableWindow(g.main, TRUE);
    DestroyWindow(dialog.window);
    DeleteObject(dialog.headingFont);
    SetActiveWindow(g.main);
    if (quit) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        return false;
    }
    return dialog.apply;
}

// Moves the picked photos to the Recycle Bin and takes them out of the groups.
// Returns false to stop there.
bool RemoveSimilar(SimilarSearch& search, similar::Match match,
                   const std::vector<bool>& picked) {
    std::vector<duplicates::Group> groups;
    std::vector<std::vector<bool>> chosen;
    for (const auto& photos : search.groups[static_cast<int>(match)]) {
        duplicates::Group group;
        std::vector<bool> ticks;
        for (size_t photo : photos) {
            group.files.push_back(search.photos[photo].file);
            ticks.push_back(picked[photo]);
        }
        groups.push_back(std::move(group));
        chosen.push_back(std::move(ticks));
    }
    bool again = RemoveDuplicates(groups, chosen, true);
    if (!again) {
        return false;
    }
    for (PhotoGroups& level : search.groups) {
        for (auto& group : level) {
            std::erase_if(group, [&](size_t photo) {
                return duplicates::IsGone(search.photos[photo].file.path);
            });
        }
        std::erase_if(level, [](const auto& group) { return group.size() < 2; });
    }
    return true;
}

void FindSimilarIn(const std::vector<std::wstring>& folders,
                   const std::vector<std::wstring>& files = {},
                   const std::wstring& target = L"") {
    auto search = std::make_shared<SimilarSearch>();
    search->places.folders = duplicates::SeparateFolders(folders);
    search->places.single = files;
    search->places.target = target;
    search->places.avoid = ProgramFolders();
    if (RefuseProgramFolders(search->places,
                             L"DualPane doesn't look for photos there")) {
        return;
    }
    if (!RunFileTask(
            L"Looking for similar photos", 0,
            [search](FileTask& task) { LookAtPhotos(*search, task); },
            L"Looking at each photo. Many photos can take a few minutes...")) {
        return;
    }

    std::wstring leftOut;
    if (search->onlineOnly) {
        leftOut = CountText(static_cast<int>(search->onlineOnly),
                            L"online-only photo was",
                            L"online-only photos were") +
                  L" left out.";
    }
    if (search->unreadable) {
        leftOut += (leftOut.empty() ? L"" : L" ") +
                   CountText(static_cast<int>(search->unreadable), L"photo",
                             L"photos") +
                   L" couldn't be read.";
    }
    auto nothing = [&] {
        return std::all_of(std::begin(search->groups), std::end(search->groups),
                           [](const PhotoGroups& groups) {
                               return groups.empty();
                           });
    };
    if (nothing()) {
        std::wstring body = L"DualPane looked at " +
                            CountText(static_cast<int>(search->looked),
                                      L"photo", L"photos") +
                            L", also in the folders inside.";
        ShowMessage(target.empty() ? L"No similar photos found"
                                   : L"No photos like \"" +
                                         ShortName(FileNameOf(target), 50) +
                                         L"\" found",
                    leftOut.empty() ? body : body + L" " + leftOut,
                    {{kGlyphCheck, L"Done"}});
        return;
    }
    int level = std::clamp(
        ReadIniInt(L"SimilarMatch", static_cast<int>(similar::Match::Normal)),
        0, static_cast<int>(similar::Match::Count) - 1);
    do {
        SimilarDialog dialog;
        dialog.search = search.get();
        dialog.match = static_cast<similar::Match>(level);
        dialog.leftOut = leftOut;
        if (!ShowSimilarWindow(dialog)) {
            return;
        }
        level = static_cast<int>(dialog.match);
        if (!RemoveSimilar(*search, dialog.match, dialog.chosen)) {
            return;
        }
        leftOut.clear();
    } while (!nothing());
}

// From the ... menu: asks where to look.
void ShowFindSimilar() {
    Pane* pane = ActivePane();
    std::vector<std::wstring> folders;
    if (AskWhereToLook(L"Find similar photos", L"photos", folders)) {
        FindSimilarIn(folders);
    }
    FocusView(pane);
}

void AddSimilarMenu(HMENU menu, const std::vector<std::wstring>& paths) {
    if (paths.size() == 1 && IsFolderPath(paths[0])) {
        AddCompactCommand(menu, kSimilarFind, L"Find similar photos in it",
                          kGlyphPicture);
        return;
    }
    auto photos = std::count_if(paths.begin(), paths.end(), IsComparablePhoto);
    if (photos >= 1) {
        AddCompactCommand(menu, kSimilarFind,
                          paths.size() == 1 ? L"Find photos like this"
                                            : L"Find similar photos in these",
                          kGlyphPicture);
    }
}

bool HandleSimilarCommand(UINT command,
                          Pane* pane,
                          const std::vector<std::wstring>& paths) {
    if (command != kSimilarFind || paths.empty()) {
        return false;
    }
    std::vector<std::wstring> folders;
    std::vector<std::wstring> files;
    SplitSelection(paths, folders, files);
    if (paths.size() == 1 && files.size() == 1) {
        // Look for photos like it in the open folder.
        std::wstring open = TerminalFolder(pane);
        FindSimilarIn({open.empty() ? FolderOf(files[0]) : open}, files,
                      files[0]);
    } else {
        FindSimilarIn(folders, files);
    }
    FocusView(pane);
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// Trimming and editing videos and making them smaller (how is worked out in
// video_trim.h, and the player is in video_player.h)
//
// Shows the video with a timeline to pick the part to keep, and a box to crop
// it. Pictures are drawn here, as they're turned. Always saves a new
// file, through the same work list as "Convert to".

constexpr UINT kVideoTrim = 0x7C00;
constexpr WCHAR kGlyphPlay = 0xE768;
constexpr WCHAR kGlyphPause = 0xE769;
constexpr WCHAR kTrimClass[] = L"DualPaneTrim";
constexpr WCHAR kTimelineClass[] = L"DualPaneTimeline";
constexpr WCHAR kTrimViewClass[] = L"DualPaneTrimView";
constexpr WCHAR kGlyphRotate = 0xE7AD;
constexpr WCHAR kGlyphFlip = 0xE8AB;
constexpr WCHAR kGlyphCrop = 0xE7A8;
constexpr WCHAR kGlyphSpeed = 0xEC4A;
constexpr WCHAR kGlyphVolume = 0xE767;
constexpr WCHAR kGlyphCamera = 0xE722;
constexpr WCHAR kGlyphStartOver = 0xE72C;

// To the trim window
constexpr UINT kTrimPlayer = WM_APP + 1;  // A player::Event
constexpr UINT kTrimStill = WM_APP + 2;   // A TrimPicture
constexpr UINT kTrimStrip = WM_APP + 3;   // Which one, and a TrimPicture
constexpr UINT kTrimKey = WM_APP + 4;     // Two times in ms: asked, and found
constexpr UINT kTrimProxy = WM_APP + 5;   // Percent, 1000 if done, -1 if failed

constexpr UINT kTrimSaved = WM_APP + 6;   // 1 if the picture was saved

constexpr UINT_PTR kPlayTimer = 1;
constexpr UINT_PTR kFrameTimer = 2;
constexpr double kShortestTrim = 0.2;
constexpr double kShortestCut = 0.1;

enum : int {
    ID_TRIM_PLAY = 4601,
    ID_TRIM_START,
    ID_TRIM_END,
    ID_TRIM_SIZE,
    ID_TRIM_SOUND,
    ID_TRIM_PLACE,
    ID_TRIM_SAVE,
    ID_TRIM_CLOSE,
    ID_TRIM_ROTATE,
    ID_TRIM_FLIP,
    ID_TRIM_CROP,
    ID_TRIM_SPEED,
    ID_TRIM_VOLUME,
    ID_TRIM_UNDO,
    ID_TRIM_RESET,
    ID_TRIM_PICTURE,
};

struct TrimPicture {
    HBITMAP bitmap = nullptr;
    SIZE size = {};
    uint32_t* pixels = nullptr;  // In rows from the top
    ~TrimPicture() {
        if (bitmap) {
            DeleteObject(bitmap);
        }
    }
};

std::unique_ptr<TrimPicture> NewTrimPicture(SIZE size) {
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size.cx;
    info.bmiHeader.biHeight = -size.cy;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    auto picture = std::make_unique<TrimPicture>();
    picture->size = size;
    picture->bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits,
                                       nullptr, 0);
    picture->pixels = static_cast<uint32_t*>(bits);
    return picture->bitmap ? std::move(picture) : nullptr;
}

std::unique_ptr<TrimPicture> TurnPicture(const TrimPicture& picture,
                                         const trim::Turn& turn) {
    int width = picture.size.cx;
    int height = picture.size.cy;
    auto result = NewTrimPicture(turn.Sideways() ? SIZE{height, width}
                                                 : picture.size);
    if (!result) {
        return nullptr;
    }
    GdiFlush();
    int stride = result->size.cx;
    for (int y = 0; y < height; y++) {
        const uint32_t* row = picture.pixels + static_cast<size_t>(y) * width;
        // Where the row starts, and how far apart its pixels go
        ptrdiff_t start = 0;
        ptrdiff_t step = 0;
        switch (turn.quarters) {
            case 0:
                start = static_cast<ptrdiff_t>(y) * stride;
                step = 1;
                break;
            case 1:
                start = height - 1 - y;
                step = stride;
                break;
            case 2:
                start = static_cast<ptrdiff_t>(height - y) * stride - 1;
                step = -1;
                break;
            case 3:
                start = static_cast<ptrdiff_t>(width - 1) * stride + y;
                step = -stride;
                break;
        }
        if (turn.mirrored) {
            start += step * (width - 1);
            step = -step;
        }
        uint32_t* to = result->pixels + start;
        for (int x = 0; x < width; x++) {
            to[x * step] = row[x];
        }
    }
    return result;
}

// One frame, exactly this large: with black around it, or filling it.
std::unique_ptr<TrimPicture> ReadFrame(ToolRun& tool,
                                       const std::wstring& ffmpeg,
                                       const std::wstring& video,
                                       double at,
                                       SIZE size,
                                       bool fill) {
    std::wstring w = std::to_wstring(size.cx);
    std::wstring h = std::to_wstring(size.cy);
    std::wstring filter =
        L"scale=" + w + L":" + h + L":force_original_aspect_ratio=" +
        (fill ? L"increase,crop=" + w + L":" + h
              : L"decrease,pad=" + w + L":" + h + L":(ow-iw)/2:(oh-ih)/2");
    std::vector<std::wstring> arguments = {L"-hide_banner", L"-nostdin", L"-v",
                                           L"error"};
    if (fill) {
        arguments.push_back(L"-noaccurate_seek");  // Much faster
    }
    arguments.insert(arguments.end(),
                     {L"-ss", trim::Seconds(at), L"-i", video, L"-map",
                      L"0:v:0", L"-frames:v", L"1", L"-vf", filter, L"-pix_fmt",
                      L"bgr0", L"-f", L"rawvideo", L"-"});
    std::string data;
    size_t wanted = static_cast<size_t>(size.cx) * size.cy * 4;
    if (!tool.Run(ffmpeg, arguments, false, data) || data.size() < wanted) {
        return nullptr;
    }
    auto picture = NewTrimPicture(size);
    if (picture) {
        memcpy(picture->pixels, data.data(), wanted);
    }
    return picture;
}

// Runs FFmpeg for the window in the background: for pictures along the
// timeline, stills of videos Windows can't play, where quick cuts can start,
// and copies Windows can play.
class TrimWorker {
   public:
    TrimWorker(HWND window, std::wstring ffmpeg, std::wstring video,
               double seconds, SIZE still, SIZE strip, int strips)
        : window_(window),
          ffmpeg_(std::move(ffmpeg)),
          video_(std::move(video)),
          seconds_(seconds),
          stillSize_(still),
          stripSize_(strip),
          strips_(strips) {
        thread_ = std::thread([this] { Work(); });
    }
    ~TrimWorker() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        tool_.Stop();
        proxyTool_.Stop();
        thread_.join();
        if (proxyThread_.joinable()) {
            proxyThread_.join();
        }
        MSG msg;
        while (PeekMessageW(&msg, window_, kTrimStill, kTrimStrip, PM_REMOVE)) {
            delete reinterpret_cast<TrimPicture*>(msg.lParam);
        }
    }
    TrimWorker(const TrimWorker&) = delete;
    TrimWorker& operator=(const TrimWorker&) = delete;

    void WantStill(double at) {
        std::lock_guard lock(mutex_);
        still_ = at;
        wake_.notify_all();
    }
    // Saves the picture at this time as a file.
    void SavePicture(const std::wstring& path, const trim::Edit& edit,
                     const trim::Info& info, double at) {
        std::lock_guard lock(mutex_);
        saveTo_ = path;
        saveEdit_ = edit;
        saveInfo_ = info;
        saveAt_ = at;
        wake_.notify_all();
    }
    // Instead of the ones asked before
    void WantKeys(std::vector<double> times) {
        std::lock_guard lock(mutex_);
        std::erase(times, keyNow_);  // Already on its way
        keys_ = std::move(times);
        wake_.notify_all();
    }
    // Makes a small copy that Windows can play.
    void MakeProxy(const std::wstring& path) {
        if (proxyThread_.joinable()) {
            return;
        }
        proxyThread_ = std::thread([this, path] {
            int last = -1;
            std::string pending;
            std::string output;
            bool ok = proxyTool_.Run(
                ffmpeg_,
                {L"-hide_banner", L"-nostdin", L"-y", L"-i", video_, L"-map",
                 L"0:v:0", L"-map", L"0:a:0?", L"-vf", trim::ScaleFilter(480),
                 L"-fpsmax", L"30", L"-c:v", L"libx264", L"-preset",
                 L"ultrafast", L"-crf", L"27", L"-g", L"30", L"-pix_fmt",
                 L"yuv420p", L"-c:a", L"aac", L"-ac", L"2", L"-progress",
                 L"pipe:1", L"-nostats", path},
                false, output, [&](const std::string& data) {
                    pending += data;
                    size_t at = pending.rfind("out_time_us=");
                    if (at != std::string::npos &&
                        pending.find('\n', at) != std::string::npos) {
                        double done = atof(pending.c_str() + at + 12) / 1e6;
                        int percent = std::clamp(
                            static_cast<int>(done * 100 / seconds_), 0, 99);
                        pending.clear();
                        if (percent != last) {
                            last = percent;
                            PostMessageW(window_, kTrimProxy, percent, 0);
                        }
                    }
                });
            PostMessageW(window_, kTrimProxy,
                         ok ? 1000 : static_cast<WPARAM>(-1), 0);
        });
    }

   private:
    void Send(UINT message, WPARAM number,
              std::unique_ptr<TrimPicture> picture) {
        if (picture && PostMessageW(window_, message, number,
                                    reinterpret_cast<LPARAM>(picture.get()))) {
            picture.release();
        }
    }
    bool WritePicture(const std::wstring& path, const trim::Edit& edit,
                      const trim::Info& info, double at) {
        for (double back : {0.0, 0.1, 0.5, 2.0}) {
            std::string output;
            if (tool_.Run(ffmpeg_,
                          trim::PictureArguments(video_, path, edit, info,
                                                 at - back),
                          false, output) &&
                FileSizeOf(path) > 0) {
                return true;
            }
        }
        DeleteFileW(path.c_str());
        return false;
    }
    void Work() {
        int strip = 0;
        for (;;) {
            double still = -1;
            double key = -1;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] {
                    return stop_ || !saveTo_.empty() || still_ >= 0 ||
                           !keys_.empty() || strip < strips_;
                });
                if (stop_) {
                    return;
                }
                if (!saveTo_.empty()) {
                    std::wstring path;
                    path.swap(saveTo_);
                    trim::Edit edit = saveEdit_;
                    trim::Info info = saveInfo_;
                    double at = saveAt_;
                    lock.unlock();
                    PostMessageW(window_, kTrimSaved,
                                 WritePicture(path, edit, info, at), 0);
                    continue;
                }
                if (still_ >= 0) {
                    std::swap(still, still_);
                } else if (!keys_.empty()) {
                    key = keyNow_ = keys_.front();
                    keys_.erase(keys_.begin());
                }
            }
            if (still >= 0) {
                // There's no picture right at the end.
                for (double back : {0.0, 0.1, 0.5, 2.0}) {
                    auto picture =
                        ReadFrame(tool_, ffmpeg_, video_,
                                  std::max(0.0, still - back), stillSize_, false);
                    if (picture) {
                        Send(kTrimStill, 0, std::move(picture));
                        break;
                    }
                }
            } else if (key >= 0) {
                double found = FindKeyTime(tool_, ffmpeg_, video_, key);
                {
                    std::lock_guard lock(mutex_);
                    keyNow_ = -1;
                }
                PostMessageW(window_, kTrimKey,
                             static_cast<WPARAM>(key * 1000 + 0.5),
                             found < 0 ? -1
                                       : static_cast<LPARAM>(found * 1000 + 0.5));
            } else {
                int number = strip++;
                Send(kTrimStrip, number,
                     ReadFrame(tool_, ffmpeg_, video_,
                               seconds_ * (number + 0.5) / strips_, stripSize_,
                               true));
            }
        }
    }

    HWND window_;
    std::wstring ffmpeg_;
    std::wstring video_;
    double seconds_;
    SIZE stillSize_;
    SIZE stripSize_;
    int strips_;
    std::mutex mutex_;
    std::condition_variable wake_;
    double still_ = -1;
    std::vector<double> keys_;
    double keyNow_ = -1;
    std::wstring saveTo_;
    trim::Edit saveEdit_;
    trim::Info saveInfo_;
    double saveAt_ = 0;
    bool stop_ = false;
    ToolRun tool_;
    ToolRun proxyTool_;
    std::thread thread_;
    std::thread proxyThread_;
};

struct TrimDialog {
    enum class Playing { Opening, Ready, NeedsProxy, MakingProxy, Never };
    enum class Part { Start, End, Cut, Playhead };

    HWND window = nullptr;
    HWND view = nullptr;
    HWND timeline = nullptr;
    HWND play = nullptr;
    HWND startHere = nullptr;
    HWND endHere = nullptr;
    HWND undo = nullptr;
    HWND reset = nullptr;
    HWND photo = nullptr;
    HWND rotate = nullptr;
    HWND flip = nullptr;
    HWND crop = nullptr;
    HWND speed = nullptr;
    HWND volume = nullptr;
    HWND size = nullptr;
    HWND sound = nullptr;
    HWND place = nullptr;
    HWND save = nullptr;
    HWND close = nullptr;
    HFONT headingFont = nullptr;
    RECT headingRect = {};
    RECT hintRect = {};
    RECT timesRect = {};
    RECT noteRect = {};
    std::wstring hint;
    std::wstring note;
    std::wstring photoPath;  // The picture being saved, or saved last
    bool savingPhoto = false;
    std::wstring photoNote;  // Instead of `note`, until something changes

    std::wstring path;
    std::wstring ffmpeg;
    uint64_t bytes = 0;
    trim::Info info;
    trim::Edit edit;
    double playhead = 0;
    // Where quick cuts can start, for times in milliseconds; -1 if nowhere
    std::map<int, double> keys;
    Part active = Part::Start;
    bool dragging = false;
    bool pressed = false;  // On the timeline, but not dragged yet
    int pressedAt = 0;
    int hotCut = -1;  // Whose cross the mouse is on
    // For Part::Cut: the side that stays, the one that moves, and other cuts
    double cutAnchor = 0;
    double cutEdge = 0;
    std::vector<trim::Range> cutOthers;

    struct Before {
        trim::Edit edit;
        int shape = 0;

        bool operator==(const Before&) const = default;
    };
    Before original;
    Before last;  // To notice changes, for undoing them
    std::vector<Before> history;
    bool byKey = false;  // Several of these in a row are undone at once
    ULONGLONG keyAt = 0;

    player::Player player;
    Playing playing = Playing::Opening;
    bool hardware = true;
    std::wstring playerPath;
    std::wstring proxy;
    int proxyPercent = 0;
    bool isPlaying = false;
    bool wantPlay = false;  // As soon as it can
    bool seekAgain = false;
    double stopAt = 0;

    SIZE frameSize = {};
    std::unique_ptr<TrimPicture> picture;  // As it is in the file
    std::unique_ptr<TrimPicture> turned;   // As it's shown, if not the same
    bool fromPlayer = false;               // Rather than from FFmpeg
    bool frameWaiting = false;

    int shape = 0;  // Of the crop box, from kCropShapes
    int cropPart = 0;  // Being dragged
    POINT cropFrom = {};
    trim::Box cropBefore;

    std::vector<std::unique_ptr<TrimPicture>> strip;
    std::unique_ptr<TrimWorker> worker;
    bool done = false;
    bool apply = false;

    double Length() const { return info.seconds; }
    bool Trimmed() const {
        return !edit.cuts.empty() || edit.start > 0.05 || edit.end < Length() - 0.05;
    }
    // Some changes need the pictures to be saved again.
    trim::Mode Mode() const {
        return edit.mode == trim::Mode::Copy && !trim::CanCopy(path, edit)
                   ? trim::Mode::Exact
                   : edit.mode;
    }
    static int KeyNumber(double at) { return static_cast<int>(at * 1000 + 0.5); }
    // Where quick cuts go, if that's known already
    bool Quick(std::vector<trim::Range>& pieces) const {
        std::vector<double> found;
        for (const trim::Range& piece : edit.Pieces()) {
            auto key = keys.find(KeyNumber(piece.from));
            if (piece.from > 0.05 && key == keys.end()) {
                return false;
            }
            found.push_back(piece.from > 0.05 ? key->second : 0);
        }
        pieces = trim::QuickPieces(edit, found);
        return true;
    }
    bool KeepsSound() const { return info.sound && edit.sound; }
    bool Edited() const {
        return edit.ChangesPicture() || (KeepsSound() && edit.ChangesSound());
    }
};

struct CropShape {
    double shape;  // Width / height, 0 for any
    PCWSTR name;
    PCWSTR note;
};

const CropShape kCropShapes[] = {
    {0, L"Off", L"Whole picture"},
    {0, L"Free", L"Any shape"},
    {1, L"Square", L"1:1"},
    {16.0 / 9, L"Wide", L"16:9"},
    {9.0 / 16, L"Tall", L"9:16, for phones"},
    {4.0 / 3, L"Photo", L"4:3"},
};

struct TrimChoice {
    double value;
    PCWSTR name;
    PCWSTR note;
};

const TrimChoice kTrimSpeeds[] = {
    {0.25, L"\u00BC\u00D7", L"Slow motion"}, {0.5, L"\u00BD\u00D7", L"Slow motion"},
    {0.75, L"\u00BE\u00D7", L""},            {1, L"Normal", L""},
    {1.25, L"1.25\u00D7", L""},              {1.5, L"1.5\u00D7", L""},
    {2, L"2\u00D7", L"Fast forward"},        {4, L"4\u00D7", L"Fast forward"},
};

const TrimChoice kTrimVolumes[] = {
    {0.25, L"25%", L""},      {0.5, L"50%", L"Softer"},
    {0.75, L"75%", L""},      {1, L"100%", L"As it is"},
    {1.5, L"150%", L""},      {2, L"200%", L"Louder"},
    {3, L"300%", L"Loudest"},
};

struct TrimSize {
    trim::Mode mode;
    int side;
    int megabytes;
    PCWSTR name;
    PCWSTR note;
};

const TrimSize kTrimSizes[] = {
    {trim::Mode::Copy, 0, 0, L"Same quality", L"Quick"},
    {trim::Mode::Exact, 0, 0, L"Exact cut", L"Slower, starts right on time"},
    {trim::Mode::Side, 1080, 0, L"1080p", L"Smaller"},
    {trim::Mode::Side, 720, 0, L"720p", L"Smaller"},
    {trim::Mode::Side, 480, 0, L"480p", L"Smallest"},
    {trim::Mode::Fit, 0, 100, L"Fit in 100 MB", L""},
    {trim::Mode::Fit, 0, 50, L"Fit in 50 MB", L""},
    {trim::Mode::Fit, 0, 20, L"Fit in 20 MB", L"For most email"},
    {trim::Mode::Fit, 0, 10, L"Fit in 10 MB", L""},
};

bool OfferTrimSize(const TrimDialog& dialog, const TrimSize& size) {
    switch (size.mode) {
        case trim::Mode::Copy:
            return trim::CanCopy(dialog.path, dialog.edit);
        case trim::Mode::Side:
            return size.side <=
                   trim::EditedSize(dialog.info, dialog.edit).Side();
        case trim::Mode::Fit:
            return size.megabytes * 1000000ull < dialog.bytes;
        default:
            return true;
    }
}

bool IsTrimSize(const TrimDialog& dialog, const TrimSize& size) {
    return size.mode == dialog.Mode() && size.side == dialog.edit.side &&
           size.megabytes * 1000000ull == dialog.edit.bytes;
}

// "Exact cut" only means something next to "Same quality".
std::pair<PCWSTR, PCWSTR> TrimSizeName(const TrimDialog& dialog,
                                       const TrimSize& size) {
    if (size.mode == trim::Mode::Exact &&
        !trim::CanCopy(dialog.path, dialog.edit)) {
        return {L"Original size", L"Best quality"};
    }
    return {size.name, size.note};
}

// The line at the bottom: what saving will do. Returns whether it can.
bool DescribeTrim(TrimDialog& dialog) {
    const trim::Edit& edit = dialog.edit;
    trim::Mode mode = dialog.Mode();
    bool other = dialog.Edited() || (dialog.info.sound && !edit.sound);
    trim::Size size = trim::EditedSize(dialog.info, edit);
    if (edit.Seconds() < kShortestTrim) {
        dialog.note = L"This would cut out the whole video. Click Undo, or the "
                      L"cross on a cut to put it back.";
        return false;
    }
    std::wstring louder =
        dialog.KeepsSound() && edit.volume > 1
            ? L" You'll hear the louder sound in the saved copy."
            : L"";
    if ((mode == trim::Mode::Copy || mode == trim::Mode::Exact) && !other &&
        !dialog.Trimmed()) {
        dialog.note = L"Drag across the timeline to cut out a part, or drag "
                      L"its ends to make the video shorter.";
        return false;
    }
    switch (mode) {
        case trim::Mode::Exact:
            dialog.note = L"Saves it at " + std::to_wstring(size.width) +
                          L" \u00D7 " + std::to_wstring(size.height) +
                          L". This takes longer than a quick cut.";
            break;
        case trim::Mode::Copy:
        {
            std::vector<trim::Range> quick;
            std::vector<trim::Range> pieces = edit.Pieces();
            bool known = dialog.Quick(quick);
            if (known &&
                (quick.empty() ||
                 (quick.size() == 1 && !other && quick[0].from < 0.05 &&
                  quick[0].to > dialog.Length() - 0.05))) {
                dialog.note = L"This can't be cut out in the same quality. "
                              L"Choose Exact cut under Size.";
                return false;
            }
            std::vector<size_t> moved;
            for (size_t i = 0; i < quick.size(); i++) {
                if (pieces[i].from - quick[i].from > 0.05) {
                    moved.push_back(i);
                }
            }
            if (moved.size() == 1) {
                dialog.note =
                    (moved[0] == 0 ? L"Will start at " : L"Will go on from ") +
                    trim::ClockText(quick[moved[0]].from) +
                    L", the closest point for a quick cut. To cut exactly, "
                    L"choose Exact cut.";
            } else if (moved.size() > 1) {
                dialog.note = L"Parts after a cut will start a little earlier, "
                              L"where quick cuts are possible. To cut exactly, "
                              L"choose Exact cut.";
            } else {
                dialog.note =
                    L"About " +
                    FormatBytes(static_cast<ULONGLONG>(
                        static_cast<double>(dialog.bytes) * edit.Seconds() /
                        dialog.Length())) +
                    L". The picture keeps its quality.";
            }
        }
            break;
        case trim::Mode::Side:
            dialog.note = L"Saves it at " +
                          std::to_wstring(std::min(edit.side, size.Side())) +
                          L"p. How large it gets depends on the video.";
            break;
        case trim::Mode::Fit: {
            trim::Plan plan = trim::PlanFit(
                edit, dialog.info,
                static_cast<double>(dialog.bytes) * 8 / dialog.Length());
            std::wstring limit =
                std::to_wstring(edit.bytes / 1000000) + L" MB";
            if (!plan.possible) {
                dialog.note = L"This is too long to fit in " + limit +
                              L". Pick a shorter part or a larger size.";
                return false;
            }
            dialog.note = L"At most " + limit + L", at " +
                          std::to_wstring(plan.side) +
                          L"p. A shorter part looks better.";
            break;
        }
    }
    dialog.note += louder;
    return true;
}

void SetGlyph(HWND button, WCHAR glyph) {
    SetPropW(button, L"glyph",
             reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(glyph)));
    InvalidateRect(button, nullptr, FALSE);
}

// Asks where quick cuts can start, for the pieces where that isn't known.
void AskKeyTimes(TrimDialog& dialog) {
    std::vector<double> times;
    if (dialog.Mode() == trim::Mode::Copy) {
        for (const trim::Range& piece : dialog.edit.Pieces()) {
            if (piece.from > 0.05 &&
                !dialog.keys.contains(TrimDialog::KeyNumber(piece.from))) {
                times.push_back(piece.from);
            }
        }
    }
    dialog.worker->WantKeys(std::move(times));
}

// After any change, once it's done: remembers what was there before.
void NoteTrimChange(TrimDialog& dialog) {
    TrimDialog::Before now = {dialog.edit, dialog.shape};
    bool byKey = std::exchange(dialog.byKey, false);
    if (now == dialog.last) {
        return;
    }
    ULONGLONG time = GetTickCount64();
    bool more = byKey && dialog.keyAt && time - dialog.keyAt < 1000;
    dialog.keyAt = byKey ? time : 0;
    if (!more) {
        dialog.history.push_back(dialog.last);
    }
    dialog.last = now;
}

void UpdateTrim(TrimDialog& dialog) {
    HWND focus = GetFocus();
    if (!dialog.dragging && !dialog.cropPart) {
        NoteTrimChange(dialog);
        AskKeyTimes(dialog);
    }
    EnableWindow(dialog.undo, !dialog.history.empty());
    EnableWindow(dialog.reset, dialog.last != dialog.original);
    EnableWindow(dialog.save, DescribeTrim(dialog));
    for (const TrimSize& size : kTrimSizes) {
        if (IsTrimSize(dialog, size)) {
            SetWindowTextW(dialog.size,
                           (std::wstring(L"Size: ") +
                            TrimSizeName(dialog, size).first)
                               .c_str());
        }
    }
    SetWindowTextW(dialog.crop, (std::wstring(L"Crop: ") +
                                 kCropShapes[dialog.shape].name)
                                    .c_str());
    for (const TrimChoice& speed : kTrimSpeeds) {
        if (speed.value == dialog.edit.speed) {
            SetWindowTextW(dialog.speed,
                           (std::wstring(L"Speed: ") + speed.name).c_str());
        }
    }
    for (const TrimChoice& volume : kTrimVolumes) {
        if (volume.value == dialog.edit.volume) {
            SetWindowTextW(dialog.volume,
                           (std::wstring(L"Volume: ") + volume.name +
                            (dialog.edit.fade ? L", fades" : L""))
                               .c_str());
        }
    }
    EnableWindow(dialog.volume, dialog.KeepsSound());
    EnableWindow(dialog.photo, !dialog.savingPhoto);
    for (HWND button : {dialog.crop, dialog.speed, dialog.volume}) {
        InvalidateRect(button, nullptr, FALSE);
    }
    SetGlyph(dialog.sound, dialog.info.sound && dialog.edit.sound
                               ? kGlyphCheckboxChecked
                               : kGlyphCheckbox);
    SetGlyph(dialog.place, g_convertOptions.toOtherPane ? kGlyphCheckboxChecked
                                                        : kGlyphCheckbox);
    std::wstring play =
        dialog.playing == TrimDialog::Playing::MakingProxy
            ? L"Getting ready " + std::to_wstring(dialog.proxyPercent) + L"%"
        : dialog.isPlaying ? L"Pause"
                           : L"Play";
    SetWindowTextW(dialog.play, play.c_str());
    SetGlyph(dialog.play, dialog.isPlaying ? kGlyphPause : kGlyphPlay);
    EnableWindow(dialog.play,
                 dialog.playing != TrimDialog::Playing::Never &&
                     dialog.playing != TrimDialog::Playing::MakingProxy);
    InvalidateRect(dialog.size, nullptr, FALSE);
    InvalidateRect(dialog.save, nullptr, FALSE);
    InvalidateRect(dialog.timeline, nullptr, FALSE);
    InvalidateRect(dialog.window, &dialog.timesRect, FALSE);
    InvalidateRect(dialog.window, &dialog.noteRect, FALSE);
    // A button that's turned off can't have the keyboard.
    if (focus && GetParent(focus) == dialog.window && !IsWindowEnabled(focus)) {
        SetFocus(dialog.timeline);
    }
}

// Sound for the preview, which can't be louder than it is.
double TrimVolumeAt(const TrimDialog& dialog, double at) {
    const trim::Edit& edit = dialog.edit;
    double volume = std::min(1.0, edit.volume);
    if (edit.fade) {
        double length = std::min(1.0, edit.SavedSeconds() / 4);
        double nearest = std::min(at - edit.start, edit.end - at) / edit.speed;
        volume *= std::clamp(nearest / length, 0.0, 1.0);
    }
    return volume;
}

// Shows the picture at this time.
void ShowTrimTime(TrimDialog& dialog, double at) {
    if (dialog.playing == TrimDialog::Playing::Ready) {
        if (dialog.player.IsSeeking()) {
            dialog.seekAgain = true;  // When it's there
        } else {
            dialog.player.Seek(at);
        }
    } else if (dialog.worker) {
        dialog.worker->WantStill(at);
    }
}

void PauseTrim(TrimDialog& dialog) {
    dialog.wantPlay = false;
    if (dialog.isPlaying) {
        dialog.isPlaying = false;
        dialog.player.Pause();
        KillTimer(dialog.window, kPlayTimer);
    }
}

// Plays from the playhead to the end of the part to keep, or from its start if
// it's there already. Past the end, plays on.
void PlayTrim(TrimDialog& dialog) {
    if (dialog.playing == TrimDialog::Playing::NeedsProxy) {
        dialog.wantPlay = true;
        dialog.playing = TrimDialog::Playing::MakingProxy;
        dialog.proxyPercent = 0;
        WCHAR folder[MAX_PATH] = {};
        GetTempPathW(ARRAYSIZE(folder), folder);
        dialog.proxy = std::wstring(folder) + L"DualPane-preview-" +
                       std::to_wstring(GetCurrentProcessId()) + L".mp4";
        dialog.worker->MakeProxy(dialog.proxy);
    } else if (dialog.playing == TrimDialog::Playing::Opening) {
        dialog.wantPlay = true;
    } else if (dialog.playing == TrimDialog::Playing::Ready) {
        // At a cut: from a little before it, to show how it goes on.
        for (const trim::Range& cut : dialog.edit.cuts) {
            if (dialog.playhead > cut.from - 0.05 &&
                dialog.playhead < cut.to + 0.05) {
                dialog.playhead = std::max(dialog.edit.start, cut.from - 2);
                break;
            }
        }
        double end = dialog.edit.end;
        bool past = dialog.playhead > end + 0.1 &&
                    dialog.playhead < dialog.Length() - 0.1;
        if (!past && dialog.playhead > end - 0.1) {
            dialog.playhead = dialog.edit.start;
        }
        dialog.stopAt = past ? dialog.Length() : end;
        dialog.wantPlay = false;
        dialog.isPlaying = true;
        dialog.seekAgain = false;
        dialog.player.SetSpeed(dialog.edit.speed);
        dialog.player.SetVolume(TrimVolumeAt(dialog, dialog.playhead));
        dialog.player.Seek(dialog.playhead);
        dialog.player.Play();
        SetTimer(dialog.window, kPlayTimer, 30, nullptr);
    }
    UpdateTrim(dialog);
}

// What's cut off isn't part of it: shows the last picture before that.
double TrimShownTime(const TrimDialog& dialog) {
    bool before = dialog.active == TrimDialog::Part::End ||
                  (dialog.active == TrimDialog::Part::Cut &&
                   dialog.cutEdge < dialog.cutAnchor);
    return before ? std::max(0.0, dialog.playhead - 0.04) : dialog.playhead;
}

void MoveTrimPart(TrimDialog& dialog, double to) {
    PauseTrim(dialog);
    dialog.photoNote.clear();
    trim::Edit& edit = dialog.edit;
    double length = dialog.Length();
    double shortest = std::min(kShortestTrim, length);
    switch (dialog.active) {
        case TrimDialog::Part::Start:
            edit.start = std::clamp(to, 0.0, edit.end - shortest);
            dialog.playhead = edit.start;
            break;
        case TrimDialog::Part::End:
            edit.end = std::clamp(to, edit.start + shortest, length);
            dialog.playhead = edit.end;
            break;
        case TrimDialog::Part::Cut:
            dialog.cutEdge = std::clamp(to, edit.start, edit.end);
            dialog.playhead = dialog.cutEdge;
            edit.cuts = dialog.cutOthers;
            if (std::fabs(dialog.cutEdge - dialog.cutAnchor) >= kShortestCut) {
                edit.cuts = trim::AddCut(edit.cuts,
                                         {dialog.cutAnchor, dialog.cutEdge});
            }
            break;
        case TrimDialog::Part::Playhead:
            dialog.playhead = std::clamp(to, 0.0, length);
            break;
    }
    ShowTrimTime(dialog, TrimShownTime(dialog));
    UpdateTrim(dialog);
}

// "Start here" and "End here"
void SetTrimHere(TrimDialog& dialog, bool start) {
    double at = dialog.isPlaying ? dialog.player.Time() : dialog.playhead;
    trim::Edit& edit = dialog.edit;
    double length = dialog.Length();
    double shortest = std::min(kShortestTrim, length);
    PauseTrim(dialog);
    dialog.photoNote.clear();
    if (start) {
        edit.start = std::clamp(at, 0.0, length - shortest);
        if (edit.end < edit.start + shortest) {
            edit.end = length;
        }
        dialog.active = TrimDialog::Part::Start;
        dialog.playhead = edit.start;
    } else {
        edit.end = std::clamp(at, shortest, length);
        if (edit.start > edit.end - shortest) {
            edit.start = 0;
        }
        dialog.active = TrimDialog::Part::End;
        dialog.playhead = edit.end;
    }
    UpdateTrim(dialog);
}

// Puts back what was cut out.
void RemoveTrimCut(TrimDialog& dialog, size_t index) {
    PauseTrim(dialog);
    dialog.photoNote.clear();
    if (index < dialog.edit.cuts.size()) {
        dialog.edit.cuts.erase(dialog.edit.cuts.begin() + index);
    }
    dialog.hotCut = -1;
    dialog.active = TrimDialog::Part::Playhead;
    UpdateTrim(dialog);
}

// Saves the picture that's shown as a photo.
void SaveTrimPicture(TrimDialog& dialog) {
    double at = dialog.isPlaying ? dialog.player.Time() : TrimShownTime(dialog);
    if (dialog.isPlaying) {
        dialog.playhead = at;
        dialog.active = TrimDialog::Part::Playhead;
        PauseTrim(dialog);
        ShowTrimTime(dialog, at);
    }
    std::wstring folder = FolderOf(dialog.path);
    if (g_convertOptions.toOtherPane) {
        std::wstring other = TerminalFolder(OtherPane());
        if (!other.empty()) {
            folder = other;
        }
    }
    dialog.photoPath =
        ConvertOutputPath(dialog.path, folder, L"jpg", L" (picture)");
    dialog.photoNote = L"Saving the picture...";
    dialog.savingPhoto = true;
    dialog.worker->SavePicture(dialog.photoPath, dialog.edit, dialog.info, at);
    UpdateTrim(dialog);
}

RECT TimelineTrack(HWND timeline) {
    RECT rc;
    GetClientRect(timeline, &rc);
    InflateRect(&rc, -S(12), -S(3));
    return rc;
}

int TimelineX(const TrimDialog& dialog, const RECT& track, double at) {
    return track.left + static_cast<int>((track.right - track.left) * at /
                                             dialog.Length() +
                                         0.5);
}

constexpr COLORREF kCutColor = RGB(209, 52, 56);

// The part of a cut that shows: none if the ends have passed it.
RECT TimelineCut(const TrimDialog& dialog, const RECT& track, size_t index) {
    const trim::Range& cut = dialog.edit.cuts[index];
    double from = std::max(cut.from, dialog.edit.start);
    double to = std::max(from, std::min(cut.to, dialog.edit.end));
    return {TimelineX(dialog, track, from), track.top,
            TimelineX(dialog, track, to), track.bottom};
}

// Where its cross is, if there's room.
RECT TimelineCross(const RECT& cut) {
    if (cut.right - cut.left < S(32)) {
        return {};
    }
    int x = (cut.left + cut.right) / 2;
    int y = (cut.top + cut.bottom) / 2;
    return {x - S(10), y - S(10), x + S(10), y + S(10)};
}

void PaintTimeline(TrimDialog& dialog, HDC target) {
    RECT rc;
    GetClientRect(dialog.timeline, &rc);
    RECT track = TimelineTrack(dialog.timeline);
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, std::max(1L, rc.right),
                                            std::max(1L, rc.bottom));
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    FillRect(dc, &rc, g.barBrush);
    FillRect(dc, &track, g.editBrush);
    int count = static_cast<int>(dialog.strip.size());
    int width = track.right - track.left;
    HDC memory = CreateCompatibleDC(dc);
    SetStretchBltMode(dc, HALFTONE);
    for (int i = 0; i < count; i++) {
        if (!dialog.strip[i]) {
            continue;
        }
        int left = track.left + width * i / count;
        int right = track.left + width * (i + 1) / count;
        HGDIOBJ old = SelectObject(memory, dialog.strip[i]->bitmap);
        StretchBlt(dc, left, track.top, right - left, track.bottom - track.top,
                   memory, 0, 0, dialog.strip[i]->size.cx,
                   dialog.strip[i]->size.cy, SRCCOPY);
        SelectObject(memory, old);
    }

    // What isn't kept is dimmed.
    int start = TimelineX(dialog, track, dialog.edit.start);
    int end = TimelineX(dialog, track, dialog.edit.end);
    HBITMAP shade = CreateCompatibleBitmap(dc, 1, 1);
    HGDIOBJ old = SelectObject(memory, shade);
    SetPixel(memory, 0, 0, g.colors.bar);
    int height = track.bottom - track.top;
    auto dim = [&](int left, int right, BYTE strength) {
        if (right > left) {
            BLENDFUNCTION blend = {AC_SRC_OVER, 0, strength, 0};
            AlphaBlend(dc, left, track.top, right - left, height, memory, 0, 0,
                       1, 1, blend);
        }
    };
    dim(track.left, start, 190);
    dim(end, track.right, 190);
    std::vector<RECT> cuts;
    for (size_t i = 0; i < dialog.edit.cuts.size(); i++) {
        cuts.push_back(TimelineCut(dialog, track, i));
        dim(cuts.back().left, cuts.back().right, 150);
    }
    SetPixel(memory, 0, 0, kCutColor);
    for (const RECT& cut : cuts) {
        dim(cut.left, cut.right, 90);
    }
    SelectObject(memory, old);
    DeleteObject(shade);
    DeleteDC(memory);

    HBRUSH accent = CreateSolidBrush(g.colors.accent);
    RECT edges[] = {
        {start, track.top - S(3), end, track.top},
        {start, track.bottom, end, track.bottom + S(3)},
        {start - S(10), track.top - S(3), start, track.bottom + S(3)},
        {end, track.top - S(3), end + S(10), track.bottom + S(3)},
    };
    for (const RECT& edge : edges) {
        FillRect(dc, &edge, accent);
    }
    DeleteObject(accent);
    HBRUSH grip = CreateSolidBrush(g.colors.onAccent);
    int middle = (track.top + track.bottom) / 2;
    for (int x : {start - S(6), end + S(4)}) {
        RECT line = {x, middle - S(8), x + S(2), middle + S(8)};
        FillRect(dc, &line, grip);
    }
    DeleteObject(grip);

    // Cuts, each with a cross to put it back
    HBRUSH red = CreateSolidBrush(kCutColor);
    HBRUSH white = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    for (size_t i = 0; i < cuts.size(); i++) {
        RECT cut = cuts[i];
        if (cut.right <= cut.left) {
            continue;
        }
        RECT lines[] = {
            {cut.left, track.top - S(3), cut.right, track.top},
            {cut.left, track.bottom, cut.right, track.bottom + S(3)},
            {cut.left, track.top, cut.left + S(2), track.bottom},
            {cut.right - S(2), track.top, cut.right, track.bottom},
        };
        for (const RECT& line : lines) {
            FillRect(dc, &line, red);
        }
        RECT cross = TimelineCross(cut);
        if (cross.right > cross.left) {
            bool hot = dialog.hotCut == static_cast<int>(i);
            FillRoundRect(dc, cross, hot ? RGB(255, 255, 255) : kCutColor);
            DrawGlyph(dc, kGlyphClose, g.smallIconFont, cross,
                      hot ? kCutColor : RGB(255, 255, 255));
        }
    }
    DeleteObject(red);
    int head = TimelineX(dialog, track, dialog.playhead);
    RECT line = {head - S(2), rc.top, head + S(2), rc.bottom};
    FillRect(dc, &line, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    InflateRect(&line, -S(1), 0);
    FillRect(dc, &line, white);

    BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

LRESULT CALLBACK TimelineProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                              LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog =
        reinterpret_cast<TrimDialog*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog || !dialog->timeline) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    RECT track = TimelineTrack(hWnd);
    int x = GET_X_LPARAM(lParam);
    static int grabbed = 0;  // Where in the handle the mouse took it
    auto timeAt = [&](int at) {
        return dialog->Length() * (at - track.left) /
               std::max<LONG>(1, track.right - track.left);
    };
    struct Hit {
        TrimDialog::Part part = TrimDialog::Part::Playhead;
        bool grabs = false;  // Something that can be dragged
        int at = 0;          // Where that is
        int cut = -1;
        bool left = false;  // Side of the cut
        bool cross = false;
    };
    // Things are easier to grab than they look.
    auto hitAt = [&](int at, int y) {
        Hit hit;
        for (size_t i = 0; i < dialog->edit.cuts.size(); i++) {
            RECT cross = TimelineCross(TimelineCut(*dialog, track, i));
            if (PtInRect(&cross, {at, y})) {
                hit.cut = static_cast<int>(i);
                hit.cross = true;
                return hit;
            }
        }
        int start = TimelineX(*dialog, track, dialog->edit.start);
        int end = TimelineX(*dialog, track, dialog->edit.end);
        if (at >= start - S(14) && at <= start + S(3)) {
            return Hit{TrimDialog::Part::Start, true, start};
        }
        if (at >= end - S(3) && at <= end + S(14)) {
            return Hit{TrimDialog::Part::End, true, end};
        }
        int nearest = S(6);
        for (size_t i = 0; i < dialog->edit.cuts.size(); i++) {
            RECT cut = TimelineCut(*dialog, track, i);
            for (bool left : {true, false}) {
                int edge = left ? cut.left : cut.right;
                if (cut.right > cut.left && std::abs(at - edge) < nearest) {
                    nearest = std::abs(at - edge);
                    hit = {TrimDialog::Part::Cut, true, edge,
                           static_cast<int>(i), left};
                }
            }
        }
        int head = TimelineX(*dialog, track, dialog->playhead);
        if (!hit.grabs && std::abs(at - head) < S(6)) {
            hit.grabs = true;
            hit.at = head;
        }
        return hit;
    };
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            PaintTimeline(*dialog, dc);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_GETDLGCODE:
            return DLGC_WANTARROWS;
        case WM_SETCURSOR: {
            POINT at;
            GetCursorPos(&at);
            ScreenToClient(hWnd, &at);
            Hit hit = hitAt(at.x, at.y);
            SetCursor(LoadCursorW(nullptr, hit.cross        ? IDC_HAND
                                           : hit.grabs      ? IDC_SIZEWE
                                           : dialog->dragging ? IDC_SIZEWE
                                                            : IDC_IBEAM));
            return TRUE;
        }
        case WM_LBUTTONDOWN: {
            SetFocus(hWnd);
            Hit hit = hitAt(x, GET_Y_LPARAM(lParam));
            if (hit.cross) {
                RemoveTrimCut(*dialog, hit.cut);
                return 0;
            }
            SetCapture(hWnd);
            dialog->active = hit.part;
            dialog->dragging = true;
            grabbed = hit.grabs ? x - hit.at : 0;
            if (hit.part == TrimDialog::Part::Cut) {
                trim::Range cut = dialog->edit.cuts[hit.cut];
                dialog->cutAnchor = hit.left ? cut.to : cut.from;
                dialog->cutEdge = hit.left ? cut.from : cut.to;
                dialog->cutOthers = dialog->edit.cuts;
                dialog->cutOthers.erase(dialog->cutOthers.begin() + hit.cut);
            }
            // Elsewhere, a click shows that moment and dragging makes a cut.
            dialog->pressed = !hit.grabs;
            dialog->pressedAt = x;
            MoveTrimPart(*dialog, timeAt(x - grabbed));
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (dialog->pressed && std::abs(x - dialog->pressedAt) > S(5)) {
                dialog->pressed = false;
                dialog->active = TrimDialog::Part::Cut;
                dialog->cutAnchor =
                    std::clamp(timeAt(dialog->pressedAt), dialog->edit.start,
                               dialog->edit.end);
                dialog->cutOthers = dialog->edit.cuts;
            }
            if (dialog->dragging && !dialog->pressed) {
                MoveTrimPart(*dialog, timeAt(x - grabbed));
            }
            Hit hit = dialog->dragging ? Hit{}
                                       : hitAt(x, GET_Y_LPARAM(lParam));
            int hot = hit.cross ? hit.cut : -1;
            if (hot != dialog->hotCut) {
                dialog->hotCut = hot;
                InvalidateRect(hWnd, nullptr, FALSE);
                TRACKMOUSEEVENT track_ = {sizeof(track_), TME_LEAVE, hWnd, 0};
                TrackMouseEvent(&track_);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (dialog->hotCut >= 0) {
                dialog->hotCut = -1;
                InvalidateRect(hWnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP:
            if (dialog->dragging) {
                ReleaseCapture();
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (dialog->dragging) {
                dialog->dragging = dialog->pressed = false;
                UpdateTrim(*dialog);
            }
            return 0;
        case WM_KEYDOWN: {
            double by = IsKeyDown(VK_SHIFT) ? 1.0 : 0.1;
            double now = dialog->active == TrimDialog::Part::Start
                             ? dialog->edit.start
                         : dialog->active == TrimDialog::Part::End
                             ? dialog->edit.end
                         : dialog->active == TrimDialog::Part::Cut
                             ? dialog->cutEdge
                             : dialog->playhead;
            dialog->byKey = wParam == VK_LEFT || wParam == VK_RIGHT;
            switch (wParam) {
                case VK_DELETE:
                case VK_BACK:
                    for (size_t i = 0; i < dialog->edit.cuts.size(); i++) {
                        const trim::Range& cut = dialog->edit.cuts[i];
                        if (dialog->playhead > cut.from - 0.05 &&
                            dialog->playhead < cut.to + 0.05) {
                            RemoveTrimCut(*dialog, i);
                            break;
                        }
                    }
                    break;
                case VK_LEFT: MoveTrimPart(*dialog, now - by); break;
                case VK_RIGHT: MoveTrimPart(*dialog, now + by); break;
                case VK_HOME: MoveTrimPart(*dialog, 0); break;
                case VK_END: MoveTrimPart(*dialog, dialog->Length()); break;
                case VK_SPACE:
                    if (dialog->isPlaying) {
                        PauseTrim(*dialog);
                        UpdateTrim(*dialog);
                    } else if (IsWindowEnabled(dialog->play)) {
                        PlayTrim(*dialog);
                    }
                    break;
            }
            return 0;
        }
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// Where the picture is in the view.
RECT TrimPictureRect(const TrimDialog& dialog) {
    RECT rc;
    GetClientRect(dialog.view, &rc);
    trim::Size size = trim::TurnedSize(dialog.info, dialog.edit.turn);
    double scale = std::min(static_cast<double>(rc.right) / size.width,
                            static_cast<double>(rc.bottom) / size.height);
    int width = std::max(1, static_cast<int>(size.width * scale + 0.5));
    int height = std::max(1, static_cast<int>(size.height * scale + 0.5));
    int left = (rc.right - width) / 2;
    int top = (rc.bottom - height) / 2;
    return {left, top, left + width, top + height};
}

RECT TrimCropRect(const TrimDialog& dialog, const RECT& picture) {
    trim::Size size = trim::TurnedSize(dialog.info, dialog.edit.turn);
    double scale = static_cast<double>(picture.right - picture.left) /
                   size.width;
    const trim::Box& box = dialog.edit.crop;
    return {picture.left + static_cast<int>(box.x * scale + 0.5),
            picture.top + static_cast<int>(box.y * scale + 0.5),
            picture.left + static_cast<int>((box.x + box.width) * scale + 0.5),
            picture.top + static_cast<int>((box.y + box.height) * scale + 0.5)};
}

int TrimCropPartAt(const TrimDialog& dialog, POINT at) {
    if (!dialog.edit.cropped) {
        return 0;
    }
    RECT box = TrimCropRect(dialog, TrimPictureRect(dialog));
    int near_ = S(9);
    RECT around = box;
    InflateRect(&around, near_, near_);
    if (!PtInRect(&around, at)) {
        return 0;
    }
    int part = 0;
    if (at.x < box.left + near_) {
        part |= trim::kLeft;
    } else if (at.x > box.right - near_) {
        part |= trim::kRight;
    }
    if (at.y < box.top + near_) {
        part |= trim::kTop;
    } else if (at.y > box.bottom - near_) {
        part |= trim::kBottom;
    }
    return part ? part : trim::kAll;
}

void PaintTrimView(TrimDialog& dialog, HDC target) {
    RECT rc;
    GetClientRect(dialog.view, &rc);
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, std::max(1L, rc.right),
                                            std::max(1L, rc.bottom));
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    FillRect(dc, &rc, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    HDC memory = CreateCompatibleDC(dc);
    RECT area = TrimPictureRect(dialog);
    if (dialog.edit.turn.Any() && dialog.picture && !dialog.turned) {
        dialog.turned = TurnPicture(*dialog.picture, dialog.edit.turn);
    }
    const TrimPicture* picture = dialog.edit.turn.Any() ? dialog.turned.get()
                                                        : dialog.picture.get();
    if (picture) {
        HGDIOBJ old = SelectObject(memory, picture->bitmap);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchBlt(dc, area.left, area.top, area.right - area.left,
                   area.bottom - area.top, memory, 0, 0, picture->size.cx,
                   picture->size.cy, SRCCOPY);
        SelectObject(memory, old);
    }
    if (dialog.edit.cropped) {
        RECT box = TrimCropRect(dialog, area);
        HBITMAP shade = CreateCompatibleBitmap(dc, 1, 1);
        HGDIOBJ old = SelectObject(memory, shade);
        SetPixel(memory, 0, 0, RGB(0, 0, 0));
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 165, 0};
        RECT outside[] = {
            {area.left, area.top, area.right, box.top},
            {area.left, box.bottom, area.right, area.bottom},
            {area.left, box.top, box.left, box.bottom},
            {box.right, box.top, area.right, box.bottom},
        };
        for (const RECT& part : outside) {
            if (part.right > part.left && part.bottom > part.top) {
                AlphaBlend(dc, part.left, part.top, part.right - part.left,
                           part.bottom - part.top, memory, 0, 0, 1, 1, blend);
            }
        }
        SelectObject(memory, old);
        DeleteObject(shade);

        HBRUSH accent = CreateSolidBrush(g.colors.accent);
        HBRUSH white = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
        HBRUSH line = GetFocus() == dialog.view ? accent : white;
        int thin = std::max(1, S(1));
        RECT frame = box;
        for (int i = 0; i < S(2); i++) {
            FrameRect(dc, &frame, line);
            InflateRect(&frame, -1, -1);
        }
        int length = std::min({S(18), static_cast<int>(box.right - box.left) / 3,
                               static_cast<int>(box.bottom - box.top) / 3});
        int thick = S(4) + thin;
        for (int x : {0, 1}) {
            for (int y : {0, 1}) {
                RECT across = {x ? box.right - length : box.left,
                               y ? box.bottom - thick : box.top,
                               x ? box.right : box.left + length,
                               y ? box.bottom : box.top + thick};
                RECT down = {x ? box.right - thick : box.left,
                             y ? box.bottom - length : box.top,
                             x ? box.right : box.left + thick,
                             y ? box.bottom : box.top + length};
                FillRect(dc, &across, line);
                FillRect(dc, &down, line);
            }
        }
        DeleteObject(accent);
    }
    DeleteDC(memory);
    BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

// A smaller box than this isn't worth saving.
double SmallestCrop(const trim::Size& size) {
    return std::min(64.0, size.Side() / 2.0);
}

LRESULT CALLBACK TrimViewProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                              LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog =
        reinterpret_cast<TrimDialog*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog || !dialog->view) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            PaintTrimView(*dialog, dc);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;
        case WM_GETDLGCODE:
            return DLGC_WANTARROWS;
        case WM_SETCURSOR: {
            POINT at;
            GetCursorPos(&at);
            ScreenToClient(hWnd, &at);
            int part = dialog->cropPart ? dialog->cropPart
                                        : TrimCropPartAt(*dialog, at);
            PCWSTR cursor = IDC_ARROW;
            switch (part) {
                case trim::kLeft | trim::kTop:
                case trim::kRight | trim::kBottom: cursor = IDC_SIZENWSE; break;
                case trim::kRight | trim::kTop:
                case trim::kLeft | trim::kBottom: cursor = IDC_SIZENESW; break;
                case trim::kLeft:
                case trim::kRight: cursor = IDC_SIZEWE; break;
                case trim::kTop:
                case trim::kBottom: cursor = IDC_SIZENS; break;
                case trim::kAll: cursor = IDC_SIZEALL; break;
            }
            SetCursor(LoadCursorW(nullptr, cursor));
            return TRUE;
        }
        case WM_LBUTTONDOWN: {
            POINT at = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            dialog->cropPart = TrimCropPartAt(*dialog, at);
            if (dialog->cropPart) {
                SetFocus(hWnd);
                SetCapture(hWnd);
                dialog->cropFrom = at;
                dialog->cropBefore = dialog->edit.crop;
            }
            return 0;
        }
        case WM_MOUSEMOVE:
            if (dialog->cropPart) {
                RECT area = TrimPictureRect(*dialog);
                trim::Size size =
                    trim::TurnedSize(dialog->info, dialog->edit.turn);
                double scale = static_cast<double>(size.width) /
                               (area.right - area.left);
                dialog->edit.crop = trim::DragBox(
                    dialog->cropBefore, dialog->cropPart,
                    (GET_X_LPARAM(lParam) - dialog->cropFrom.x) * scale,
                    (GET_Y_LPARAM(lParam) - dialog->cropFrom.y) * scale,
                    kCropShapes[dialog->shape].shape, size, SmallestCrop(size));
                InvalidateRect(hWnd, nullptr, FALSE);
                UpdateTrim(*dialog);
            }
            return 0;
        case WM_LBUTTONUP:
            if (dialog->cropPart) {
                ReleaseCapture();
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (dialog->cropPart) {
                dialog->cropPart = 0;
                UpdateTrim(*dialog);
            }
            return 0;
        case WM_KEYDOWN: {
            int x = (wParam == VK_RIGHT) - (wParam == VK_LEFT);
            int y = (wParam == VK_DOWN) - (wParam == VK_UP);
            if (dialog->edit.cropped && (x || y)) {
                dialog->byKey = true;
                // Shift makes it larger or smaller instead of moving it.
                trim::Size size =
                    trim::TurnedSize(dialog->info, dialog->edit.turn);
                double by = std::max(2.0, size.Side() / 100.0);
                int part = !IsKeyDown(VK_SHIFT) ? trim::kAll
                           : x                  ? trim::kRight
                                                : trim::kBottom;
                dialog->edit.crop = trim::DragBox(
                    dialog->edit.crop, part, x * by, y * by,
                    kCropShapes[dialog->shape].shape, size, SmallestCrop(size));
                InvalidateRect(hWnd, nullptr, FALSE);
                UpdateTrim(*dialog);
            }
            return 0;
        }
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

void ShowTrimPicture(TrimDialog& dialog) {
    dialog.turned.reset();
    InvalidateRect(dialog.view, nullptr, FALSE);
}

// "Rotate" and "Flip"
void TurnTrim(TrimDialog& dialog, bool rotate) {
    trim::Edit& edit = dialog.edit;
    trim::Size before = trim::TurnedSize(dialog.info, edit.turn);
    if (rotate) {
        edit.turn.Right();
    } else {
        edit.turn.Mirror();
    }
    if (edit.cropped) {
        double shape = kCropShapes[dialog.shape].shape;
        edit.crop =
            !rotate     ? trim::MirrorBox(edit.crop, before)
            : shape > 0 ? trim::FitShape(
                              shape, trim::TurnedSize(dialog.info, edit.turn))
                        : trim::TurnBox(edit.crop, before);
    }
    ShowTrimPicture(dialog);
    UpdateTrim(dialog);
}

// The picture takes the keyboard only while there's a box to move.
void AllowCropKeys(TrimDialog& dialog) {
    SetWindowLongPtrW(
        dialog.view, GWL_STYLE,
        (GetWindowLongPtrW(dialog.view, GWL_STYLE) & ~WS_TABSTOP) |
            (dialog.edit.cropped ? WS_TABSTOP : 0));
}

// Goes back to how things were.
void RestoreTrim(TrimDialog& dialog, const TrimDialog::Before& before) {
    PauseTrim(dialog);
    dialog.photoNote.clear();
    dialog.edit = before.edit;
    dialog.shape = before.shape;
    dialog.active = TrimDialog::Part::Playhead;
    dialog.hotCut = -1;
    AllowCropKeys(dialog);
    dialog.player.SetSpeed(dialog.edit.speed);
    dialog.player.Mute(!dialog.edit.sound);
    dialog.player.SetVolume(TrimVolumeAt(dialog, dialog.playhead));
    ShowTrimPicture(dialog);
    ShowTrimTime(dialog, dialog.playhead);
}

void UndoTrim(TrimDialog& dialog) {
    if (!dialog.history.empty()) {
        dialog.last = dialog.history.back();
        dialog.history.pop_back();
        dialog.keyAt = 0;
        RestoreTrim(dialog, dialog.last);
        UpdateTrim(dialog);
    }
}

void ChooseTrimCrop(TrimDialog& dialog) {
    HMENU menu = CreatePopupMenu();
    for (int i = 0; i < static_cast<int>(ARRAYSIZE(kCropShapes)); i++) {
        AppendMenuItem(menu, 1 + i,
                       (std::wstring(kCropShapes[i].name) + L"\t" +
                        kCropShapes[i].note)
                           .c_str(),
                       i == dialog.shape, true);
        if (i == 0) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
    }
    int command = ShowPhotosMenu(menu, dialog.crop, dialog.window);
    if (!command) {
        return;
    }
    trim::Edit& edit = dialog.edit;
    trim::Size size = trim::TurnedSize(dialog.info, edit.turn);
    bool was = edit.cropped;
    dialog.shape = command - 1;
    edit.cropped = dialog.shape > 0;
    double shape = kCropShapes[dialog.shape].shape;
    if (shape > 0) {
        edit.crop = trim::FitShape(shape, size);
    } else if (edit.cropped && !was) {
        edit.crop = {size.width * 0.1, size.height * 0.1, size.width * 0.8,
                     size.height * 0.8};
    }
    AllowCropKeys(dialog);
    ShowTrimPicture(dialog);
    UpdateTrim(dialog);
}

void ChooseTrimSpeed(TrimDialog& dialog) {
    HMENU menu = CreatePopupMenu();
    for (int i = 0; i < static_cast<int>(ARRAYSIZE(kTrimSpeeds)); i++) {
        AppendMenuItem(menu, 1 + i,
                       (std::wstring(kTrimSpeeds[i].name) + L"\t" +
                        kTrimSpeeds[i].note)
                           .c_str(),
                       kTrimSpeeds[i].value == dialog.edit.speed, true);
    }
    if (int command = ShowPhotosMenu(menu, dialog.speed, dialog.window)) {
        dialog.edit.speed = kTrimSpeeds[command - 1].value;
        dialog.player.SetSpeed(dialog.edit.speed);
        UpdateTrim(dialog);
    }
}

void ChooseTrimVolume(TrimDialog& dialog) {
    constexpr int kFade = 100;
    HMENU menu = CreatePopupMenu();
    for (int i = 0; i < static_cast<int>(ARRAYSIZE(kTrimVolumes)); i++) {
        AppendMenuItem(menu, 1 + i,
                       (std::wstring(kTrimVolumes[i].name) + L"\t" +
                        kTrimVolumes[i].note)
                           .c_str(),
                       kTrimVolumes[i].value == dialog.edit.volume, true);
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuItem(menu, kFade, L"Fade in and out", dialog.edit.fade, false);
    if (int command = ShowPhotosMenu(menu, dialog.volume, dialog.window)) {
        if (command == kFade) {
            dialog.edit.fade = !dialog.edit.fade;
        } else {
            dialog.edit.volume = kTrimVolumes[command - 1].value;
        }
        dialog.player.SetVolume(TrimVolumeAt(
            dialog, dialog.isPlaying ? dialog.player.Time() : dialog.playhead));
        UpdateTrim(dialog);
    }
}

void OpenTrimPlayer(TrimDialog& dialog, const std::wstring& path) {
    dialog.playerPath = path;
    dialog.playing = TrimDialog::Playing::Opening;
    dialog.frameWaiting = false;
    if (!dialog.player.Open(path, dialog.window, kTrimPlayer,
                            dialog.hardware)) {
        dialog.playing = TrimDialog::Playing::Never;
    }
}

void ChooseTrimSize(TrimDialog& dialog) {
    HMENU menu = CreatePopupMenu();
    trim::Mode last = trim::Mode::Copy;
    for (int i = 0; i < static_cast<int>(ARRAYSIZE(kTrimSizes)); i++) {
        const TrimSize& size = kTrimSizes[i];
        if (!OfferTrimSize(dialog, size)) {
            continue;
        }
        if (size.mode != last && size.mode != trim::Mode::Exact) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
        last = size.mode;
        AppendMenuItem(menu, 1 + i,
                       (std::wstring(TrimSizeName(dialog, size).first) + L"\t" +
                        TrimSizeName(dialog, size).second)
                           .c_str(),
                       IsTrimSize(dialog, size), true);
    }
    if (int command = ShowPhotosMenu(menu, dialog.size, dialog.window)) {
        const TrimSize& size = kTrimSizes[command - 1];
        dialog.edit.mode = size.mode;
        dialog.edit.side = size.side;
        dialog.edit.bytes = size.megabytes * 1000000ull;
        UpdateTrim(dialog);
    }
}

void OnTrimPlayer(TrimDialog& dialog, DWORD event, LPARAM code) {
    switch (event) {
        case player::kCanPlay:
            if (dialog.playing == TrimDialog::Playing::Opening) {
                dialog.playing = TrimDialog::Playing::Ready;
                dialog.player.Mute(!dialog.edit.sound);
                if (dialog.wantPlay) {
                    PlayTrim(dialog);
                } else {
                    ShowTrimTime(dialog, dialog.playhead);
                    UpdateTrim(dialog);
                }
            }
            break;
        case player::kSeeked:
            if (dialog.seekAgain) {
                dialog.seekAgain = false;
                dialog.player.Seek(TrimShownTime(dialog));
            }
            break;
        case player::kEnded:
            if (dialog.isPlaying) {
                dialog.playhead = dialog.stopAt;
                PauseTrim(dialog);
                UpdateTrim(dialog);
            }
            break;
        case player::kError: {
            bool play = dialog.wantPlay || dialog.isPlaying;
            bool copied = dialog.playerPath == dialog.proxy;
            constexpr LPARAM kNotSupported = 4;
            PauseTrim(dialog);
            dialog.player.Close();
            dialog.fromPlayer = false;
            if (dialog.hardware && (copied || code != kNotSupported)) {
                // It may be the graphics card.
                dialog.hardware = false;
                OpenTrimPlayer(dialog, dialog.playerPath);
                dialog.wantPlay = play;
                UpdateTrim(dialog);
                break;
            }
            // Windows can't play this kind. A small copy will do, unless that
            // is what it couldn't play.
            dialog.playing = copied ? TrimDialog::Playing::Never
                                    : TrimDialog::Playing::NeedsProxy;
            if (play && !copied) {
                PlayTrim(dialog);
            }
        }
            ShowTrimTime(dialog, dialog.playhead);
            UpdateTrim(dialog);
            break;
    }
}

// Shows the player's picture if there's a new one.
void TakeTrimFrame(TrimDialog& dialog) {
    if (dialog.playing != TrimDialog::Playing::Ready) {
        return;
    }
    dialog.frameWaiting |= dialog.player.HasNewFrame();
    // While it's on its way to another time, it may give a black one.
    if (!dialog.frameWaiting || dialog.player.IsSeeking()) {
        return;
    }
    dialog.frameWaiting = false;
    if (!dialog.fromPlayer || !dialog.picture) {
        dialog.picture = NewTrimPicture(dialog.frameSize);
    }
    GdiFlush();
    if (!dialog.picture ||
        !dialog.player.CopyFrame(dialog.frameSize, dialog.picture->pixels)) {
        dialog.picture.reset();
        OnTrimPlayer(dialog, player::kError, 0);
        return;
    }
    dialog.fromPlayer = true;
    ShowTrimPicture(dialog);
}

LRESULT CALLBACK TrimWndProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                             LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog =
        reinterpret_cast<TrimDialog*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC target = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            // Drawn elsewhere first: the time changes all the time.
            HDC dc = CreateCompatibleDC(target);
            HBITMAP bitmap =
                CreateCompatibleBitmap(target, rc.right, rc.bottom);
            HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
            FillRect(dc, &rc, g.barBrush);
            SetBkMode(dc, TRANSPARENT);
            UINT line = DT_LEFT | DT_SINGLELINE | DT_VCENTER |
                        DT_END_ELLIPSIS | DT_NOPREFIX;
            SetTextColor(dc, g.colors.text);
            HGDIOBJ oldFont = SelectObject(dc, dialog->headingFont);
            DrawTextW(dc, FileNameOf(dialog->path).c_str(), -1,
                      &dialog->headingRect, line);
            SelectObject(dc, g.textFont);
            const trim::Edit& edit = dialog->edit;
            std::wstring kept = trim::ClockText(edit.Seconds());
            std::wstring times = trim::ClockText(dialog->playhead) + L"     ";
            if (dialog->active == TrimDialog::Part::Cut &&
                edit.cuts != dialog->cutOthers) {
                times += L"Cut out " +
                         trim::ClockText(std::min(dialog->cutAnchor,
                                                  dialog->cutEdge)) +
                         L" to " +
                         trim::ClockText(std::max(dialog->cutAnchor,
                                                  dialog->cutEdge)) +
                         L"  (" + kept + L" left";
            } else if (!edit.cuts.empty()) {
                times += L"Keep " + kept + L" of " +
                         trim::ClockText(dialog->Length()) + L"  (" +
                         std::to_wstring(edit.cuts.size()) +
                         (edit.cuts.size() == 1 ? L" cut" : L" cuts");
            } else {
                times += L"Keep " + trim::ClockText(edit.start) + L" to " +
                         trim::ClockText(edit.end) + L"  (" + kept;
            }
            if (edit.speed != 1) {
                times += L", saved as " + trim::ClockText(edit.SavedSeconds());
            }
            times += L")";
            DrawTextW(dc, times.c_str(), -1, &dialog->timesRect,
                      DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX |
                          DT_END_ELLIPSIS);
            SetTextColor(dc, g.colors.subtle);
            DrawTextW(dc, dialog->hint.c_str(), -1, &dialog->hintRect, line);
            const std::wstring& note = dialog->photoNote.empty()
                                           ? dialog->note
                                           : dialog->photoNote;
            DrawTextW(dc, note.c_str(), -1, &dialog->noteRect,
                      DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(dc, oldFont);
            BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
            SelectObject(dc, oldBitmap);
            DeleteObject(bitmap);
            DeleteDC(dc);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_DRAWITEM: {
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        }
        case WM_TIMER:
            if (wParam == kFrameTimer) {
                TakeTrimFrame(*dialog);
            } else if (wParam == kPlayTimer && dialog->isPlaying) {
                if (dialog->player.IsSeeking()) {
                    return 0;
                }
                dialog->playhead = dialog->player.Time();
                if (dialog->playhead >= dialog->stopAt) {
                    dialog->playhead = dialog->stopAt;
                    PauseTrim(*dialog);
                    UpdateTrim(*dialog);
                    return 0;
                }
                bool jumped = false;
                for (const trim::Range& cut : dialog->edit.cuts) {
                    if (dialog->playhead < cut.from ||
                        dialog->playhead >= cut.to - 0.05 ||
                        dialog->playhead >= dialog->edit.end) {
                        continue;
                    }
                    if (cut.to > dialog->edit.end - 0.05) {
                        dialog->playhead = cut.from;  // Nothing comes after
                        PauseTrim(*dialog);
                        UpdateTrim(*dialog);
                        return 0;
                    }
                    dialog->playhead = cut.to;
                    jumped = true;
                }
                if (jumped) {
                    dialog->player.Seek(dialog->playhead);
                }
                if (dialog->edit.fade) {
                    dialog->player.SetVolume(
                        TrimVolumeAt(*dialog, dialog->playhead));
                }
                InvalidateRect(dialog->timeline, nullptr, FALSE);
                InvalidateRect(hWnd, &dialog->timesRect, FALSE);
            }
            return 0;
        case kTrimPlayer:
            OnTrimPlayer(*dialog, static_cast<DWORD>(wParam), lParam);
            return 0;
        case kTrimStill: {
            std::unique_ptr<TrimPicture> still(
                reinterpret_cast<TrimPicture*>(lParam));
            if (!dialog->fromPlayer) {
                dialog->picture = std::move(still);
                ShowTrimPicture(*dialog);
            }
            return 0;
        }
        case kTrimStrip:
            dialog->strip[wParam].reset(reinterpret_cast<TrimPicture*>(lParam));
            InvalidateRect(dialog->timeline, nullptr, FALSE);
            return 0;
        case kTrimKey:
            dialog->keys[static_cast<int>(wParam)] =
                lParam < 0 ? -1 : lParam / 1000.0;
            UpdateTrim(*dialog);
            return 0;
        case kTrimSaved:
            dialog->savingPhoto = false;
            dialog->photoNote =
                wParam ? L"Saved the picture as \"" +
                             ShortName(FileNameOf(dialog->photoPath), 60) +
                             L"\" in " +
                             FileNameOf(FolderOf(dialog->photoPath)) + L"."
                       : std::wstring(L"The picture couldn't be saved.");
            UpdateTrim(*dialog);
            return 0;
        case kTrimProxy: {
            int percent = static_cast<int>(wParam);
            if (percent == 1000) {
                OpenTrimPlayer(*dialog, dialog->proxy);
            } else if (percent < 0) {
                dialog->playing = TrimDialog::Playing::Never;
            } else {
                dialog->proxyPercent = percent;
            }
            UpdateTrim(*dialog);
            return 0;
        }
        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED) {
                if (!dialog->savingPhoto) {
                    dialog->photoNote.clear();
                }
                switch (LOWORD(wParam)) {
                    case ID_TRIM_UNDO:
                        UndoTrim(*dialog);
                        break;
                    case ID_TRIM_RESET:
                        RestoreTrim(*dialog, dialog->original);
                        UpdateTrim(*dialog);
                        break;
                    case ID_TRIM_PICTURE:
                        SaveTrimPicture(*dialog);
                        break;
                    case ID_TRIM_PLAY:
                        if (dialog->isPlaying) {
                            PauseTrim(*dialog);
                            UpdateTrim(*dialog);
                        } else {
                            PlayTrim(*dialog);
                        }
                        break;
                    case ID_TRIM_START:
                    case ID_TRIM_END:
                        SetTrimHere(*dialog, LOWORD(wParam) == ID_TRIM_START);
                        break;
                    case ID_TRIM_ROTATE:
                    case ID_TRIM_FLIP:
                        TurnTrim(*dialog, LOWORD(wParam) == ID_TRIM_ROTATE);
                        break;
                    case ID_TRIM_CROP:
                        ChooseTrimCrop(*dialog);
                        break;
                    case ID_TRIM_SPEED:
                        ChooseTrimSpeed(*dialog);
                        break;
                    case ID_TRIM_VOLUME:
                        ChooseTrimVolume(*dialog);
                        break;
                    case ID_TRIM_SIZE:
                        ChooseTrimSize(*dialog);
                        break;
                    case ID_TRIM_SOUND:
                        dialog->edit.sound = !dialog->edit.sound;
                        dialog->player.Mute(!dialog->edit.sound);
                        UpdateTrim(*dialog);
                        break;
                    case ID_TRIM_PLACE:
                        g_convertOptions.toOtherPane =
                            !g_convertOptions.toOtherPane;
                        SaveConvertOptions();
                        UpdateTrim(*dialog);
                        break;
                    case ID_TRIM_SAVE:
                        dialog->apply = true;
                        dialog->done = true;
                        break;
                    case ID_TRIM_CLOSE:
                        dialog->done = true;
                        break;
                }
                return 0;
            }
            break;
        case WM_CLOSE:
            dialog->done = true;
            return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// Returns true to save it.
bool ShowTrimWindow(TrimDialog& dialog) {
    LOGFONTW headingFont = {};
    GetObjectW(g.textFont, sizeof(headingFont), &headingFont);
    headingFont.lfHeight = headingFont.lfHeight * 4 / 3;
    headingFont.lfWeight = FW_SEMIBOLD;
    dialog.headingFont = CreateFontIndirectW(&headingFont);

    RECT owner;
    GetWindowRect(g.main, &owner);
    int margin = S(24);
    int buttonHeight = S(34);
    int width = std::max(
        S(860),
        std::min(S(1000), static_cast<int>(owner.right - owner.left) - S(80)));
    int inner = width - 2 * margin;
    int y = S(16);
    dialog.headingRect = {margin, y, width - margin, y + S(30)};
    y += S(30);
    dialog.hintRect = {margin, y, width - margin, y + S(22)};
    y += S(30);
    int viewTop = y;
    int viewHeight = std::clamp(
        static_cast<int>(owner.bottom - owner.top) - S(422), S(220), S(540));
    y += viewHeight + S(10);
    int timelineTop = y;
    int timelineHeight = S(62);
    y += timelineHeight + S(8);
    int controlsTop = y;
    y += buttonHeight + S(8);
    int editsTop = y;
    y += buttonHeight + S(8);
    int optionsTop = y;
    y += buttonHeight + S(14);
    int buttonsTop = y;
    y += buttonHeight + S(20);

    RECT frame = {0, 0, width, y};
    AdjustWindowRectExForDpi(&frame, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE,
                             WS_EX_DLGMODALFRAME, g.dpi);
    int frameWidth = frame.right - frame.left;
    int frameHeight = frame.bottom - frame.top;
    int x = owner.left + (owner.right - owner.left - frameWidth) / 2;
    int top = owner.top + (owner.bottom - owner.top - frameHeight) / 3;
    dialog.window = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kTrimClass,
        L"Trim or edit video",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, x,
        std::max(static_cast<int>(owner.top), top), frameWidth, frameHeight,
        g.main, nullptr, g.instance, &dialog);
    if (!dialog.window) {
        DeleteObject(dialog.headingFont);
        return false;
    }
    StyleDialogWindow(dialog.window, false);

    dialog.view = CreateWindowExW(
        0, kTrimViewClass, L"Picture", WS_CHILD | WS_VISIBLE, margin, viewTop,
        inner, viewHeight, dialog.window, nullptr, g.instance, &dialog);
    // Large enough for how it's shown both upright and turned
    double scale = std::max(
        std::min(static_cast<double>(inner) / dialog.info.width,
                 static_cast<double>(viewHeight) / dialog.info.height),
        std::min(static_cast<double>(inner) / dialog.info.height,
                 static_cast<double>(viewHeight) / dialog.info.width));
    dialog.frameSize = {
        std::max(2, static_cast<int>(dialog.info.width * scale + 0.5)),
        std::max(2, static_cast<int>(dialog.info.height * scale + 0.5))};
    dialog.timeline = CreateWindowExW(
        0, kTimelineClass, L"Timeline", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        margin, timelineTop, inner, timelineHeight, dialog.window, nullptr,
        g.instance, &dialog);

    // As wide as what they say at most.
    auto button = [&](int id, WCHAR glyph, PCWSTR widest) {
        return CreateButton(dialog.window, id, glyph, widest, nullptr);
    };
    dialog.play = button(ID_TRIM_PLAY, kGlyphPlay, L"Getting ready 99%");
    dialog.startHere = button(ID_TRIM_START, 0, L"Start here");
    dialog.endHere = button(ID_TRIM_END, 0, L"End here");
    dialog.photo = button(ID_TRIM_PICTURE, kGlyphCamera, L"Save picture");
    dialog.rotate = button(ID_TRIM_ROTATE, kGlyphRotate, L"Rotate");
    dialog.flip = button(ID_TRIM_FLIP, kGlyphFlip, L"Flip");
    dialog.crop = button(ID_TRIM_CROP, kGlyphCrop, L"Crop: Square");
    dialog.speed = button(ID_TRIM_SPEED, kGlyphSpeed, L"Speed: Normal");
    dialog.volume =
        button(ID_TRIM_VOLUME, kGlyphVolume, L"Volume: 300%, fades");
    dialog.size = button(ID_TRIM_SIZE, kGlyphVideo, L"Size: Fit in 100 MB");
    dialog.sound = button(ID_TRIM_SOUND, kGlyphCheckbox, L"Keep the sound");
    dialog.undo = button(ID_TRIM_UNDO, kGlyphUndo, L"Undo");
    dialog.reset = button(ID_TRIM_RESET, kGlyphStartOver, L"Start over");
    dialog.place =
        button(ID_TRIM_PLACE, kGlyphCheckbox, L"Put it in the other pane");
    dialog.save = button(ID_TRIM_SAVE, kGlyphCheck, L"Save a copy");
    dialog.close = button(ID_TRIM_CLOSE, kGlyphClose, L"Close");
    SetPropW(dialog.save, L"primary", reinterpret_cast<HANDLE>(1));
    HWND after = dialog.timeline;
    int right = margin;
    auto placeRow = [&](std::initializer_list<HWND> buttons, int rowTop) {
        right = margin;
        for (HWND one : buttons) {
            int buttonWidth = std::max(LabelButtonWidth(one) + S(4), S(90));
            SetWindowPos(one, after, right, rowTop, buttonWidth, buttonHeight,
                         SWP_NOACTIVATE);
            right += buttonWidth + S(8);
            after = one;
        }
    };
    placeRow({dialog.play, dialog.startHere, dialog.endHere, dialog.photo},
             controlsTop);
    dialog.timesRect = {right, controlsTop, width - margin,
                        controlsTop + buttonHeight};
    placeRow({dialog.rotate, dialog.flip, dialog.crop, dialog.speed,
              dialog.volume},
             editsTop);
    placeRow({dialog.undo, dialog.reset, dialog.size, dialog.sound,
              dialog.place},
             optionsTop);
    int saveWidth = LabelButtonWidth(dialog.save) + S(4);
    int closeWidth = std::max(LabelButtonWidth(dialog.close), S(90));
    int saveLeft = width - margin - closeWidth - S(8) - saveWidth;
    SetWindowPos(dialog.save, after, saveLeft, buttonsTop, saveWidth,
                 buttonHeight, SWP_NOACTIVATE);
    SetWindowPos(dialog.close, dialog.save, width - margin - closeWidth,
                 buttonsTop, closeWidth, buttonHeight, SWP_NOACTIVATE);
    dialog.noteRect = {margin, buttonsTop - S(2), saveLeft - S(16),
                       buttonsTop + buttonHeight + S(8)};
    for (HWND one : {dialog.play, dialog.startHere, dialog.endHere,
                     dialog.photo, dialog.undo, dialog.reset,
                     dialog.rotate, dialog.flip, dialog.crop, dialog.speed,
                     dialog.volume, dialog.size, dialog.sound, dialog.place, dialog.save, dialog.close}) {
        SetWindowLongPtrW(one, GWL_STYLE,
                          GetWindowLongPtrW(one, GWL_STYLE) | WS_TABSTOP);
    }
    EnableWindow(dialog.sound, dialog.info.sound);
    std::wstring other = TerminalFolder(OtherPane());
    EnableWindow(dialog.place, !other.empty());

    RECT track = TimelineTrack(dialog.timeline);
    int stripHeight = track.bottom - track.top;
    double shape = static_cast<double>(dialog.info.width) / dialog.info.height;
    int count = std::clamp(static_cast<int>((track.right - track.left) /
                                            (stripHeight * shape)),
                           4, 20);
    dialog.strip.resize(count);
    dialog.worker = std::make_unique<TrimWorker>(
        dialog.window, dialog.ffmpeg, dialog.path, dialog.Length(),
        dialog.frameSize,
        SIZE{(track.right - track.left) / count, stripHeight}, count);
    dialog.worker->WantStill(0);
    dialog.original = dialog.last = {dialog.edit, dialog.shape};
    UpdateTrim(dialog);

    EnableWindow(g.main, FALSE);
    ShowWindow(dialog.window, SW_SHOW);
    SetFocus(dialog.timeline);
    OpenTrimPlayer(dialog, dialog.path);
    SetTimer(dialog.window, kFrameTimer, 15, nullptr);
    UpdateTrim(dialog);

    MSG msg = {};
    bool quit = false;
    while (!dialog.done || dialog.savingPhoto) {  // Not halfway a picture
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {
            quit = true;
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            if (dialog.dragging || dialog.cropPart) {
                RestoreTrim(dialog, dialog.last);  // Only cancels that
                ReleaseCapture();
            } else {
                dialog.done = true;
            }
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == L'Z' &&
            IsKeyDown(VK_CONTROL)) {
            if (!dialog.dragging && !dialog.cropPart) {
                UndoTrim(dialog);
            }
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            GetParent(msg.hwnd) == dialog.window &&
            msg.hwnd != dialog.timeline && msg.hwnd != dialog.view) {
            SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
            continue;
        }
        if (IsDialogMessageW(dialog.window, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    PauseTrim(dialog);
    dialog.player.Close();
    dialog.worker.reset();
    if (!dialog.proxy.empty()) {
        DeleteFileW(dialog.proxy.c_str());
    }
    EnableWindow(g.main, TRUE);
    DestroyWindow(dialog.window);
    DeleteObject(dialog.headingFont);
    SetActiveWindow(g.main);
    if (quit) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        return false;
    }
    return dialog.apply;
}

// Asks FFmpeg about a video, and finds out how long it is.
trim::Info ReadVideoInfo(ToolRun& tool,
                         const std::wstring& ffmpeg,
                         const std::wstring& path,
                         FileTask& task) {
    std::string text;
    tool.Run(ffmpeg, {L"-hide_banner", L"-nostdin", L"-i", path}, true, text);
    trim::Info info = trim::ReadInfo(text);
    if (!info.video || info.seconds > 0 || task.cancel) {
        return info;
    }
    // It doesn't say how long it is: read through it.
    text.clear();
    tool.Run(ffmpeg,
             {L"-hide_banner", L"-nostdin", L"-v", L"error", L"-i", path,
              L"-map", L"0:v:0", L"-c", L"copy", L"-f", L"null", L"-progress",
              L"pipe:1", L"-nostats", L"-"},
             false, text, [&](const std::string&) {
                 if (task.cancel) {
                     tool.Stop();
                 }
             });
    size_t at = text.rfind("out_time_us=");
    if (at != std::string::npos) {
        info.seconds = atof(text.c_str() + at + 12) / 1e6;
    }
    return info;
}

void TrimOneVideo(Pane* pane, const std::wstring& path) {
    TrimDialog dialog;
    dialog.path = path;
    dialog.bytes = FileSizeOf(path);
    dialog.ffmpeg = GetFfmpeg();
    if (dialog.ffmpeg.empty()) {
        return;
    }
    LoadConvertOptions();
    struct State {
        ToolRun tool;
        trim::Info info;
    };
    auto state = std::make_shared<State>();
    std::wstring ffmpeg = dialog.ffmpeg;
    bool finished = RunFileTask(
        L"Opening the video", 0,
        [state, ffmpeg, path](FileTask& task) {
            state->info = ReadVideoInfo(state->tool, ffmpeg, path, task);
        },
        L"Reading how long it is...");
    if (!finished) {
        return;
    }
    dialog.info = state->info;
    if (!dialog.info.video || dialog.info.seconds <= 0) {
        ShowMessage(L"This video can't be opened",
                    L"FFmpeg couldn't find a video in \"" +
                        ShortName(FileNameOf(path), 60) + L"\".",
                    {{kGlyphClose, L"Close"}});
        return;
    }
    dialog.edit.end = dialog.info.seconds;
    dialog.hint = std::to_wstring(dialog.info.width) + L" \u00D7 " +
                  std::to_wstring(dialog.info.height) + L"  \u00B7  " +
                  trim::ClockText(dialog.info.seconds) + L"  \u00B7  " +
                  FormatBytes(dialog.bytes) +
                  L"  \u00B7  The original stays as it is";
    if (!ShowTrimWindow(dialog)) {
        FocusView(pane);
        return;
    }
    dialog.edit.mode = dialog.Mode();
    ConvertJob job;
    job.kind = ConvertKind::Video;
    job.input = path;
    job.extension = trim::NewExtension(path, dialog.edit.mode);
    job.folder = FolderOf(path);
    if (g_convertOptions.toOtherPane) {
        std::wstring other = TerminalFolder(g.panes[1 - pane->index]);
        if (!other.empty()) {
            job.folder = other;
        }
    }
    job.ffmpeg = dialog.ffmpeg;
    dialog.edit = trim::Simpler(dialog.edit);
    job.suffix = dialog.Edited()    ? L" (edited)"
                 : dialog.Trimmed() ? L" (trimmed)"
                 : dialog.edit.mode == trim::Mode::Copy ||
                         dialog.edit.mode == trim::Mode::Exact
                     ? L" (no sound)"
                     : L" (smaller)";
    auto work = std::make_shared<TrimWork>();
    work->edit = dialog.edit;
    work->info = dialog.info;
    work->rate = static_cast<double>(dialog.bytes) * 8 / dialog.info.seconds;
    job.trim = work;
    QueueConversions({job});
    FocusView(pane);
}

////////////////////////////////////////////////////////////////////////////////
// Joining videos (how is worked out in video_join.h)
//
// Shows the clips in a list, to put them in order. Saves one new file through
// the same work list as "Convert to".

constexpr UINT kVideoJoin = 0x7C01;
constexpr WCHAR kGlyphJoin = 0xEA3C;
constexpr WCHAR kGlyphDown = 0xE74B;
constexpr WCHAR kGlyphGrip = 0xE76F;
constexpr WCHAR kJoinClass[] = L"DualPaneJoin";
constexpr WCHAR kJoinListClass[] = L"DualPaneJoinList";
constexpr UINT kJoinPicture = WM_APP + 1;  // A clip's id, and a TrimPicture

enum : int {
    ID_JOIN_UP = 4701,
    ID_JOIN_DOWN,
    ID_JOIN_REMOVE,
    ID_JOIN_ORDER,
    ID_JOIN_SIZE,
    ID_JOIN_SOUND,
    ID_JOIN_PLACE,
    ID_JOIN_SAVE,
    ID_JOIN_CLOSE,
};

struct JoinDialog {
    HWND window = nullptr;
    HWND list = nullptr;
    HWND up = nullptr;
    HWND down = nullptr;
    HWND remove = nullptr;
    HWND order = nullptr;
    HWND size = nullptr;
    HWND sound = nullptr;
    HWND place = nullptr;
    HWND save = nullptr;
    HWND close = nullptr;
    HFONT headingFont = nullptr;
    RECT headingRect = {};
    RECT hintRect = {};
    RECT noteRect = {};
    std::wstring heading;
    std::wstring note;

    std::wstring ffmpeg;
    join::Plan plan;       // With the clips in order
    std::vector<int> ids;  // Which picture each of them has
    std::vector<std::unique_ptr<TrimPicture>> pictures;
    int focus = 0;
    int scroll = 0;
    int wheel = 0;
    bool pressed = false;
    bool dragging = false;
    POINT pressedAt = {};
    bool done = false;
    bool apply = false;

    // The clips may have to be saved again.
    trim::Mode Mode() const {
        return plan.mode == trim::Mode::Copy && !join::CanCopy(plan.clips)
                   ? trim::Mode::Exact
                   : plan.mode;
    }
    int Count() const { return static_cast<int>(plan.clips.size()); }
};

int JoinRowHeight() { return S(66); }
SIZE JoinPictureSize() { return {S(92), S(52)}; }

bool OfferJoinSize(const JoinDialog& dialog, const TrimSize& size) {
    bool copy = join::CanCopy(dialog.plan.clips);
    switch (size.mode) {
        case trim::Mode::Copy:
            return copy;
        case trim::Mode::Exact:
            return !copy;
        case trim::Mode::Side:
            return size.side <= join::FrameSize(dialog.plan.clips, 0).Side();
        case trim::Mode::Fit:
            return size.megabytes * 1000000ull < dialog.plan.Bytes();
    }
    return false;
}

bool IsJoinSize(const JoinDialog& dialog, const TrimSize& size) {
    return size.mode == dialog.Mode() && size.side == dialog.plan.side &&
           size.megabytes * 1000000ull == dialog.plan.bytes;
}

std::pair<PCWSTR, PCWSTR> JoinSizeName(const TrimSize& size) {
    if (size.mode == trim::Mode::Exact) {
        return {L"Original size", L"Best quality"};
    }
    return {size.name, size.note};
}

// The line at the bottom: what saving will do. Returns whether it can.
bool DescribeJoin(JoinDialog& dialog) {
    const join::Plan& plan = dialog.plan;
    if (dialog.Count() < 2) {
        dialog.note = L"There have to be at least two videos to join.";
        return false;
    }
    trim::Mode mode = dialog.Mode();
    if (mode == trim::Mode::Copy) {
        dialog.note = L"About " + FormatBytes(plan.Bytes()) +
                      L". Joins them quickly, without losing quality.";
        return true;
    }
    std::wstring bars = join::ShapesDiffer(plan.clips)
                            ? L" Clips of another shape than the first get "
                              L"black bars."
                            : L"";
    if (mode == trim::Mode::Fit) {
        trim::Plan fit = join::PlanFit(plan);
        std::wstring limit = std::to_wstring(plan.bytes / 1000000) + L" MB";
        if (!fit.possible) {
            dialog.note = L"Together they're too long to fit in " + limit +
                          L". Remove some or pick a larger size.";
            return false;
        }
        dialog.note = L"At most " + limit + L", at " +
                      std::to_wstring(fit.side) + L"p." + bars;
        return true;
    }
    trim::Size size = join::FrameSize(
        plan.clips, mode == trim::Mode::Side ? plan.side : 0);
    dialog.note = (mode == trim::Mode::Exact
                       ? L"They weren't all saved the same way, so this takes "
                         L"longer. Saves them at "
                       : std::wstring(L"Saves them at ")) +
                  std::to_wstring(size.width) + L" \u00D7 " +
                  std::to_wstring(size.height) + L"." + bars;
    return true;
}

void UpdateJoin(JoinDialog& dialog) {
    HWND focus = GetFocus();
    bool can = DescribeJoin(dialog);
    EnableWindow(dialog.save, can);
    EnableWindow(dialog.up, dialog.focus > 0);
    EnableWindow(dialog.down, dialog.focus + 1 < dialog.Count());
    EnableWindow(dialog.remove, dialog.Count() > 0);
    EnableWindow(dialog.order, dialog.Count() > 1);
    EnableWindow(dialog.size, dialog.Count() > 1);
    EnableWindow(dialog.sound, dialog.plan.HasSound());
    dialog.heading = std::to_wstring(dialog.Count()) +
                     (dialog.Count() == 1 ? L" video, " : L" videos, ") +
                     trim::ClockText(dialog.plan.Seconds()) + L" together";
    for (const TrimSize& size : kTrimSizes) {
        if (IsJoinSize(dialog, size)) {
            SetWindowTextW(dialog.size, (std::wstring(L"Size: ") +
                                         JoinSizeName(size).first)
                                            .c_str());
        }
    }
    SetGlyph(dialog.sound, dialog.plan.KeepsSound() ? kGlyphCheckboxChecked
                                                    : kGlyphCheckbox);
    SetGlyph(dialog.place, g_convertOptions.toOtherPane ? kGlyphCheckboxChecked
                                                        : kGlyphCheckbox);
    InvalidateRect(dialog.size, nullptr, FALSE);
    InvalidateRect(dialog.save, nullptr, FALSE);
    InvalidateRect(dialog.list, nullptr, FALSE);
    InvalidateRect(dialog.window, &dialog.headingRect, FALSE);
    InvalidateRect(dialog.window, &dialog.noteRect, FALSE);
    // A button that's turned off can't have the keyboard.
    if (focus && GetParent(focus) == dialog.window && !IsWindowEnabled(focus)) {
        SetFocus(dialog.list);
    }
}

void ScrollJoin(JoinDialog& dialog, int to) {
    RECT rc;
    GetClientRect(dialog.list, &rc);
    int height = dialog.Count() * JoinRowHeight();
    dialog.scroll =
        std::clamp(to, 0, std::max(0, height - static_cast<int>(rc.bottom)));
    SCROLLINFO info = {sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS |
                                         SIF_DISABLENOSCROLL};
    info.nMax = std::max(0, height - 1);
    info.nPage = rc.bottom;
    info.nPos = dialog.scroll;
    SetScrollInfo(dialog.list, SB_VERT, &info, TRUE);
    InvalidateRect(dialog.list, nullptr, FALSE);
}

void FocusJoin(JoinDialog& dialog, int row) {
    dialog.focus = std::clamp(row, 0, std::max(0, dialog.Count() - 1));
    RECT rc;
    GetClientRect(dialog.list, &rc);
    int top = dialog.focus * JoinRowHeight();
    int bottom = top + JoinRowHeight();
    ScrollJoin(dialog, top < dialog.scroll ? top
                       : bottom > dialog.scroll + rc.bottom
                           ? bottom - static_cast<int>(rc.bottom)
                           : dialog.scroll);
    UpdateJoin(dialog);
}

// Moves the focused clip to another place.
void MoveJoin(JoinDialog& dialog, int to) {
    to = std::clamp(to, 0, std::max(0, dialog.Count() - 1));
    int from = dialog.focus;
    if (from == to || dialog.Count() == 0) {
        return;
    }
    auto move = [&](auto& items) {
        auto one = items.begin() + from;
        if (from < to) {
            std::rotate(one, one + 1, items.begin() + to + 1);
        } else {
            std::rotate(items.begin() + to, one, one + 1);
        }
    };
    move(dialog.plan.clips);
    move(dialog.ids);
    FocusJoin(dialog, to);
}

void RemoveJoin(JoinDialog& dialog) {
    if (dialog.Count() == 0) {
        return;
    }
    dialog.plan.clips.erase(dialog.plan.clips.begin() + dialog.focus);
    dialog.ids.erase(dialog.ids.begin() + dialog.focus);
    FocusJoin(dialog, dialog.focus);
}

void PaintJoinList(JoinDialog& dialog, HDC target) {
    RECT rc;
    GetClientRect(dialog.list, &rc);
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, std::max(1L, rc.right),
                                            std::max(1L, rc.bottom));
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    FillRect(dc, &rc, g.editBrush);
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(dc, g.textFont);
    HDC memory = CreateCompatibleDC(dc);
    HBRUSH hover = CreateSolidBrush(g.colors.hover);
    HBRUSH accent = CreateSolidBrush(g.colors.accent);
    int height = JoinRowHeight();
    SIZE size = JoinPictureSize();
    UINT line = DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
                DT_NOPREFIX;
    for (int i = 0; i < dialog.Count(); i++) {
        RECT row = {0, i * height - dialog.scroll, rc.right,
                    (i + 1) * height - dialog.scroll};
        if (row.bottom <= 0 || row.top >= rc.bottom) {
            continue;
        }
        const join::Clip& clip = dialog.plan.clips[i];
        if (i == dialog.focus) {
            FillRect(dc, &row, hover);
            RECT edge = {0, row.top, S(3), row.bottom};
            FillRect(dc, &edge, accent);
            if (GetFocus() == dialog.list) {
                FrameRect(dc, &row, accent);
            }
        }
        RECT number = {S(8), row.top, S(40), row.bottom};
        SetTextColor(dc, g.colors.subtle);
        DrawTextW(dc, std::to_wstring(i + 1).c_str(), -1, &number,
                  DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        RECT place = {S(46), row.top + (height - size.cy) / 2, S(46) + size.cx,
                      row.top + (height - size.cy) / 2 + size.cy};
        if (const TrimPicture* picture = dialog.pictures[dialog.ids[i]].get()) {
            HGDIOBJ old = SelectObject(memory, picture->bitmap);
            BitBlt(dc, place.left, place.top, size.cx, size.cy, memory, 0, 0,
                   SRCCOPY);
            SelectObject(memory, old);
        } else {
            FillRect(dc, &place, g.barBrush);
        }
        RECT grip = {rc.right - S(40), row.top, rc.right - S(8), row.bottom};
        DrawGlyph(dc, kGlyphGrip, g.iconFont, grip, g.colors.subtle);
        RECT name = {place.right + S(14), row.top + S(10), grip.left - S(8),
                     row.top + height / 2 + S(1)};
        SetTextColor(dc, g.colors.text);
        DrawTextW(dc, FileNameOf(clip.path).c_str(), -1, &name, line);
        RECT about = {name.left, name.bottom, name.right, row.bottom - S(9)};
        SetTextColor(dc, g.colors.subtle);
        std::wstring text = trim::ClockText(clip.info.seconds) +
                            L"  \u00B7  " + std::to_wstring(clip.info.width) +
                            L" \u00D7 " + std::to_wstring(clip.info.height) +
                            L"  \u00B7  " + FormatBytes(clip.bytes) +
                            (clip.info.sound ? L"" : L"  \u00B7  No sound");
        DrawTextW(dc, text.c_str(), -1, &about, line);
    }
    DeleteObject(hover);
    DeleteObject(accent);
    DeleteDC(memory);
    BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

// Puts the dragged clip where the mouse is, scrolling at the edges.
void DragJoin(JoinDialog& dialog) {
    POINT at;
    GetCursorPos(&at);
    ScreenToClient(dialog.list, &at);
    RECT rc;
    GetClientRect(dialog.list, &rc);
    if (at.y < 0) {
        ScrollJoin(dialog, dialog.scroll - S(14));
    } else if (at.y > rc.bottom) {
        ScrollJoin(dialog, dialog.scroll + S(14));
    }
    int y = std::clamp(static_cast<int>(at.y), 0,
                       std::max(0, static_cast<int>(rc.bottom) - 1));
    MoveJoin(dialog, (y + dialog.scroll) / JoinRowHeight());
}

LRESULT CALLBACK JoinListProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                              LPARAM lParam) {
    constexpr UINT_PTR kDragTimer = 1;
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog =
        reinterpret_cast<JoinDialog*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog || !dialog->list) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    auto rowAt = [&] {
        int row = (GET_Y_LPARAM(lParam) + dialog->scroll) / JoinRowHeight();
        return row < dialog->Count() ? row : -1;
    };
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            PaintJoinList(*dialog, dc);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;
        case WM_GETDLGCODE:
            return DLGC_WANTARROWS;
        case WM_LBUTTONDOWN: {
            SetFocus(hWnd);
            int row = rowAt();
            if (row >= 0) {
                FocusJoin(*dialog, row);
                dialog->pressed = true;
                dialog->pressedAt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                SetCapture(hWnd);
            }
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            int row = rowAt();
            if (row >= 0) {
                ShellExecuteW(dialog->window, nullptr,
                              dialog->plan.clips[row].path.c_str(), nullptr,
                              nullptr, SW_SHOWNORMAL);
            }
            return 0;
        }
        case WM_MOUSEMOVE:
            if (dialog->pressed && !dialog->dragging &&
                std::abs(GET_Y_LPARAM(lParam) - dialog->pressedAt.y) > S(5)) {
                dialog->dragging = true;
                SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                SetTimer(hWnd, kDragTimer, 40, nullptr);
            }
            if (dialog->dragging) {
                DragJoin(*dialog);
            }
            return 0;
        case WM_TIMER:
            if (dialog->dragging) {
                DragJoin(*dialog);
            }
            return 0;
        case WM_LBUTTONUP:
            if (dialog->pressed) {
                ReleaseCapture();
            }
            return 0;
        case WM_CAPTURECHANGED:
            dialog->pressed = dialog->dragging = false;
            KillTimer(hWnd, kDragTimer);
            return 0;
        case WM_MOUSEWHEEL: {
            dialog->wheel -= GET_WHEEL_DELTA_WPARAM(wParam) * JoinRowHeight();
            int by = dialog->wheel / WHEEL_DELTA;
            dialog->wheel -= by * WHEEL_DELTA;
            ScrollJoin(*dialog, dialog->scroll + by);
            return 0;
        }
        case WM_VSCROLL: {
            RECT rc;
            GetClientRect(hWnd, &rc);
            SCROLLINFO info = {sizeof(info), SIF_TRACKPOS};
            GetScrollInfo(hWnd, SB_VERT, &info);
            int to = dialog->scroll;
            switch (LOWORD(wParam)) {
                case SB_LINEUP: to -= S(30); break;
                case SB_LINEDOWN: to += S(30); break;
                case SB_PAGEUP: to -= rc.bottom; break;
                case SB_PAGEDOWN: to += rc.bottom; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: to = info.nTrackPos; break;
                case SB_TOP: to = 0; break;
                case SB_BOTTOM: to = dialog->Count() * JoinRowHeight(); break;
            }
            ScrollJoin(*dialog, to);
            return 0;
        }
        case WM_KEYDOWN: {
            bool move = IsKeyDown(VK_CONTROL);
            int to = dialog->focus;
            switch (wParam) {
                case VK_UP: to--; break;
                case VK_DOWN: to++; break;
                case VK_HOME: to = 0; break;
                case VK_END: to = dialog->Count() - 1; break;
                case VK_DELETE: RemoveJoin(*dialog); return 0;
                default: return 0;
            }
            if (move) {
                MoveJoin(*dialog, to);
            } else {
                FocusJoin(*dialog, to);
            }
            return 0;
        }
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

void ChooseJoinOrder(JoinDialog& dialog) {
    HMENU menu = CreatePopupMenu();
    AppendMenuItem(menu, 1, L"By name", false, false);
    AppendMenuItem(menu, 2, L"Oldest first", false, false);
    AppendMenuItem(menu, 3, L"Reverse order", false, false);
    int command = ShowPhotosMenu(menu, dialog.order, dialog.window);
    if (!command) {
        return;
    }
    // When it was filmed if they all say, or else when the files were saved.
    const auto& clips = dialog.plan.clips;
    bool filmed = std::all_of(clips.begin(), clips.end(), [](const auto& clip) {
        return !clip.info.created.empty();
    });
    std::vector<uint64_t> saved(clips.size());
    std::vector<int> places(clips.size());
    for (size_t i = 0; i < clips.size(); i++) {
        places[i] = static_cast<int>(i);
        WIN32_FILE_ATTRIBUTE_DATA data = {};
        GetFileAttributesExW(clips[i].path.c_str(), GetFileExInfoStandard,
                             &data);
        saved[i] = static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime)
                       << 32 |
                   data.ftLastWriteTime.dwLowDateTime;
    }
    if (command == 3) {
        std::reverse(places.begin(), places.end());
    } else {
        std::stable_sort(places.begin(), places.end(), [&](int a, int b) {
            if (command == 1) {
                return StrCmpLogicalW(FileNameOf(clips[a].path).c_str(),
                                      FileNameOf(clips[b].path).c_str()) < 0;
            }
            return filmed ? clips[a].info.created < clips[b].info.created
                          : saved[a] < saved[b];
        });
    }
    std::vector<join::Clip> ordered;
    std::vector<int> ids;
    for (int place : places) {
        ordered.push_back(clips[place]);
        ids.push_back(dialog.ids[place]);
    }
    dialog.plan.clips = std::move(ordered);
    dialog.ids = std::move(ids);
    FocusJoin(dialog, 0);
}

void ChooseJoinSize(JoinDialog& dialog) {
    HMENU menu = CreatePopupMenu();
    trim::Mode last = trim::Mode::Copy;
    for (int i = 0; i < static_cast<int>(ARRAYSIZE(kTrimSizes)); i++) {
        const TrimSize& size = kTrimSizes[i];
        if (!OfferJoinSize(dialog, size)) {
            continue;
        }
        if (size.mode != last && size.mode != trim::Mode::Exact) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
        last = size.mode;
        AppendMenuItem(menu, 1 + i,
                       (std::wstring(JoinSizeName(size).first) + L"\t" +
                        JoinSizeName(size).second)
                           .c_str(),
                       IsJoinSize(dialog, size), true);
    }
    if (int command = ShowPhotosMenu(menu, dialog.size, dialog.window)) {
        const TrimSize& size = kTrimSizes[command - 1];
        // The best there is, whether or not that's possible without saving
        // them again after more changes.
        dialog.plan.mode = size.mode == trim::Mode::Exact ? trim::Mode::Copy
                                                          : size.mode;
        dialog.plan.side = size.side;
        dialog.plan.bytes = size.megabytes * 1000000ull;
        UpdateJoin(dialog);
    }
}

LRESULT CALLBACK JoinWndProc(HWND hWnd, UINT uMsg, WPARAM wParam,
                             LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* dialog =
        reinterpret_cast<JoinDialog*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!dialog) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    switch (uMsg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            FillRect(dc, &ps.rcPaint, g.barBrush);
            SetBkMode(dc, TRANSPARENT);
            UINT line = DT_LEFT | DT_SINGLELINE | DT_VCENTER |
                        DT_END_ELLIPSIS | DT_NOPREFIX;
            SetTextColor(dc, g.colors.text);
            HGDIOBJ oldFont = SelectObject(dc, dialog->headingFont);
            DrawTextW(dc, dialog->heading.c_str(), -1, &dialog->headingRect,
                      line);
            SelectObject(dc, g.textFont);
            SetTextColor(dc, g.colors.subtle);
            DrawTextW(dc,
                      L"Drag them into the order you want. The originals stay "
                      L"as they are.",
                      -1, &dialog->hintRect, line);
            DrawTextW(dc, dialog->note.c_str(), -1, &dialog->noteRect,
                      DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(dc, oldFont);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_DRAWITEM:
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        case kJoinPicture:
            dialog->pictures[wParam].reset(
                reinterpret_cast<TrimPicture*>(lParam));
            InvalidateRect(dialog->list, nullptr, FALSE);
            return 0;
        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED) {
                switch (LOWORD(wParam)) {
                    case ID_JOIN_UP:
                        MoveJoin(*dialog, dialog->focus - 1);
                        break;
                    case ID_JOIN_DOWN:
                        MoveJoin(*dialog, dialog->focus + 1);
                        break;
                    case ID_JOIN_REMOVE:
                        RemoveJoin(*dialog);
                        break;
                    case ID_JOIN_ORDER:
                        ChooseJoinOrder(*dialog);
                        break;
                    case ID_JOIN_SIZE:
                        ChooseJoinSize(*dialog);
                        break;
                    case ID_JOIN_SOUND:
                        dialog->plan.sound = !dialog->plan.sound;
                        UpdateJoin(*dialog);
                        break;
                    case ID_JOIN_PLACE:
                        g_convertOptions.toOtherPane =
                            !g_convertOptions.toOtherPane;
                        SaveConvertOptions();
                        UpdateJoin(*dialog);
                        break;
                    case ID_JOIN_SAVE:
                        dialog->apply = true;
                        dialog->done = true;
                        break;
                    case ID_JOIN_CLOSE:
                        dialog->done = true;
                        break;
                }
                return 0;
            }
            break;
        case WM_CLOSE:
            dialog->done = true;
            return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// Returns true to join them.
bool ShowJoinWindow(JoinDialog& dialog) {
    LOGFONTW headingFont = {};
    GetObjectW(g.textFont, sizeof(headingFont), &headingFont);
    headingFont.lfHeight = headingFont.lfHeight * 4 / 3;
    headingFont.lfWeight = FW_SEMIBOLD;
    dialog.headingFont = CreateFontIndirectW(&headingFont);

    RECT owner;
    GetWindowRect(g.main, &owner);
    int margin = S(24);
    int buttonHeight = S(34);
    int width = S(720);
    int inner = width - 2 * margin;
    int y = S(16);
    dialog.headingRect = {margin, y, width - margin, y + S(30)};
    y += S(30);
    dialog.hintRect = {margin, y, width - margin, y + S(22)};
    y += S(32);
    int listTop = y;
    int most = std::max(3 * JoinRowHeight(),
                        static_cast<int>(owner.bottom - owner.top) - S(310));
    int listHeight = std::clamp(dialog.Count(), 3,
                                std::max(3, most / JoinRowHeight())) *
                     JoinRowHeight();
    y += listHeight + S(10);
    int movesTop = y;
    y += buttonHeight + S(8);
    int optionsTop = y;
    y += buttonHeight + S(14);
    int buttonsTop = y;
    y += buttonHeight + S(20);

    RECT frame = {0, 0, width, y};
    AdjustWindowRectExForDpi(&frame, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE,
                             WS_EX_DLGMODALFRAME, g.dpi);
    int frameWidth = frame.right - frame.left;
    int frameHeight = frame.bottom - frame.top;
    int x = owner.left + (owner.right - owner.left - frameWidth) / 2;
    int top = owner.top + (owner.bottom - owner.top - frameHeight) / 3;
    dialog.window = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kJoinClass, L"Join videos",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, x,
        std::max(static_cast<int>(owner.top), top), frameWidth, frameHeight,
        g.main, nullptr, g.instance, &dialog);
    if (!dialog.window) {
        DeleteObject(dialog.headingFont);
        return false;
    }
    StyleDialogWindow(dialog.window, false);
    dialog.list = CreateWindowExW(
        0, kJoinListClass, L"Videos",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL, margin, listTop, inner,
        listHeight, dialog.window, nullptr, g.instance, &dialog);
    SetWindowTheme(dialog.list, g.dark ? L"DarkMode_Explorer" : L"Explorer",
                   nullptr);

    auto button = [&](int id, WCHAR glyph, PCWSTR widest) {
        return CreateButton(dialog.window, id, glyph, widest, nullptr);
    };
    dialog.up = button(ID_JOIN_UP, kGlyphUp, L"Move up");
    dialog.down = button(ID_JOIN_DOWN, kGlyphDown, L"Move down");
    dialog.remove = button(ID_JOIN_REMOVE, kGlyphClose, L"Leave out");
    dialog.order = button(ID_JOIN_ORDER, kGlyphSort, L"Order");
    dialog.size = button(ID_JOIN_SIZE, kGlyphVideo, L"Size: Fit in 100 MB");
    dialog.sound = button(ID_JOIN_SOUND, kGlyphCheckbox, L"Keep the sound");
    dialog.place =
        button(ID_JOIN_PLACE, kGlyphCheckbox, L"Put it in the other pane");
    dialog.save = button(ID_JOIN_SAVE, kGlyphCheck, L"Join");
    dialog.close = button(ID_JOIN_CLOSE, kGlyphClose, L"Close");
    SetPropW(dialog.save, L"primary", reinterpret_cast<HANDLE>(1));
    HWND after = dialog.list;
    auto placeRow = [&](std::initializer_list<HWND> buttons, int rowTop) {
        int left = margin;
        for (HWND one : buttons) {
            int buttonWidth = std::max(LabelButtonWidth(one) + S(4), S(90));
            SetWindowPos(one, after, left, rowTop, buttonWidth, buttonHeight,
                         SWP_NOACTIVATE);
            left += buttonWidth + S(8);
            after = one;
        }
    };
    placeRow({dialog.up, dialog.down, dialog.remove, dialog.order}, movesTop);
    placeRow({dialog.size, dialog.sound, dialog.place}, optionsTop);
    int saveWidth = std::max(LabelButtonWidth(dialog.save) + S(4), S(90));
    int closeWidth = std::max(LabelButtonWidth(dialog.close), S(90));
    int saveLeft = width - margin - closeWidth - S(8) - saveWidth;
    SetWindowPos(dialog.save, after, saveLeft, buttonsTop, saveWidth,
                 buttonHeight, SWP_NOACTIVATE);
    SetWindowPos(dialog.close, dialog.save, width - margin - closeWidth,
                 buttonsTop, closeWidth, buttonHeight, SWP_NOACTIVATE);
    dialog.noteRect = {margin, buttonsTop - S(2), saveLeft - S(16),
                       buttonsTop + buttonHeight + S(8)};
    for (HWND one : {dialog.up, dialog.down, dialog.remove, dialog.order,
                     dialog.size, dialog.sound, dialog.place, dialog.save,
                     dialog.close}) {
        SetWindowLongPtrW(one, GWL_STYLE,
                          GetWindowLongPtrW(one, GWL_STYLE) | WS_TABSTOP);
    }
    EnableWindow(dialog.place, !TerminalFolder(OtherPane()).empty());
    FocusJoin(dialog, 0);

    // Pictures of the clips, in the background
    ToolRun tool;
    std::atomic<bool> stop{false};
    HWND window = dialog.window;
    std::thread pictures([&tool, &stop, window, ffmpeg = dialog.ffmpeg,
                          clips = dialog.plan.clips, ids = dialog.ids] {
        for (size_t i = 0; i < clips.size() && !stop; i++) {
            auto picture =
                ReadFrame(tool, ffmpeg, clips[i].path,
                          std::min(1.0, clips[i].info.seconds / 2),
                          JoinPictureSize(), true);
            if (picture && PostMessageW(window, kJoinPicture, ids[i],
                                        reinterpret_cast<LPARAM>(
                                            picture.get()))) {
                picture.release();
            }
        }
    });

    EnableWindow(g.main, FALSE);
    ShowWindow(dialog.window, SW_SHOW);
    SetFocus(dialog.list);
    MSG msg = {};
    bool quit = false;
    while (!dialog.done) {
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {
            quit = true;
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            dialog.done = true;
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            GetParent(msg.hwnd) == dialog.window && msg.hwnd != dialog.list) {
            SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
            continue;
        }
        if (IsDialogMessageW(dialog.window, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    stop = true;
    tool.Stop();
    pictures.join();
    MSG left;
    while (PeekMessageW(&left, dialog.window, kJoinPicture, kJoinPicture,
                        PM_REMOVE)) {
        delete reinterpret_cast<TrimPicture*>(left.lParam);
    }
    EnableWindow(g.main, TRUE);
    DestroyWindow(dialog.window);
    DeleteObject(dialog.headingFont);
    SetActiveWindow(g.main);
    if (quit) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        return false;
    }
    return dialog.apply;
}

void JoinVideos(Pane* pane, const std::vector<std::wstring>& files) {
    JoinDialog dialog;
    dialog.ffmpeg = GetFfmpeg();
    if (dialog.ffmpeg.empty()) {
        return;
    }
    LoadConvertOptions();
    struct State {
        ToolRun tool;
        std::vector<join::Clip> clips;
        std::vector<std::wstring> broken;
    };
    auto state = std::make_shared<State>();
    std::vector<std::wstring> paths = files;
    std::stable_sort(paths.begin(), paths.end(),
                     [](const std::wstring& a, const std::wstring& b) {
                         return StrCmpLogicalW(FileNameOf(a).c_str(),
                                               FileNameOf(b).c_str()) < 0;
                     });
    std::wstring ffmpeg = dialog.ffmpeg;
    bool finished = RunFileTask(
        L"Opening the videos", paths.size(),
        [state, ffmpeg, paths](FileTask& task) {
            for (const std::wstring& path : paths) {
                if (task.cancel) {
                    return;
                }
                join::Clip clip;
                clip.path = path;
                clip.bytes = FileSizeOf(path);
                clip.info = ReadVideoInfo(state->tool, ffmpeg, path, task);
                std::string text;
                if (clip.info.video && clip.info.seconds > 0) {
                    state->tool.Run(ffmpeg, join::KindArguments(path), false,
                                    text);
                    clip.kind = join::Kind(text);
                    state->clips.push_back(clip);
                } else {
                    state->broken.push_back(FileNameOf(path));
                }
                task.Add(1);
            }
        },
        L"Reading how they were saved...");
    if (!finished) {
        return;
    }
    if (!state->broken.empty()) {
        std::wstring names;
        for (size_t i = 0; i < state->broken.size() && i < 6; i++) {
            names += L"\n" + ShortName(state->broken[i], 60);
        }
        ShowMessage(state->broken.size() == 1 ? L"One video can't be opened"
                                              : L"Some videos can't be opened",
                    L"FFmpeg couldn't find a video in:" + names,
                    {{kGlyphClose, state->clips.size() < 2
                                       ? L"Close"
                                       : L"Go on without"}});
    }
    if (state->clips.size() < 2) {
        return;
    }
    dialog.plan.clips = state->clips;
    for (int i = 0; i < dialog.Count(); i++) {
        dialog.ids.push_back(i);
    }
    dialog.pictures.resize(dialog.plan.clips.size());
    if (!ShowJoinWindow(dialog)) {
        FocusView(pane);
        return;
    }
    dialog.plan.mode = dialog.Mode();
    const std::wstring& first = dialog.plan.clips[0].path;
    ConvertJob job;
    job.kind = ConvertKind::Video;
    job.input = first;
    job.extension = trim::NewExtension(first, dialog.plan.mode);
    job.folder = FolderOf(first);
    if (g_convertOptions.toOtherPane) {
        std::wstring other = TerminalFolder(g.panes[1 - pane->index]);
        if (!other.empty()) {
            job.folder = other;
        }
    }
    job.ffmpeg = dialog.ffmpeg;
    job.suffix = L" (joined)";
    job.join = std::make_shared<join::Plan>(dialog.plan);
    QueueConversions({job});
    FocusView(pane);
}

////////////////////////////////////////////////////////////////////////////////
// The menu items for videos

void AddTrimMenu(HMENU menu, const std::vector<std::wstring>& files) {
    if (files.size() == 1 && ConvertKindOf(files[0]) == ConvertKind::Video) {
        AddCompactCommand(menu, kVideoTrim, L"Trim or edit video",
                          kGlyphTrim);
    }
    if (files.size() > 1 &&
        std::all_of(files.begin(), files.end(), [](const std::wstring& file) {
            return ConvertKindOf(file) == ConvertKind::Video;
        })) {
        AddCompactCommand(menu, kVideoJoin, L"Join videos", kGlyphJoin);
    }
}

bool HandleTrimCommand(UINT command,
                       Pane* pane,
                       const std::vector<std::wstring>& files) {
    if (command == kVideoJoin && files.size() > 1) {
        JoinVideos(pane, files);
        return true;
    }
    if (command != kVideoTrim || files.size() != 1) {
        return false;
    }
    TrimOneVideo(pane, files[0]);
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// Layout

constexpr int kHeaderHeight = 44;

void LayoutPane(Pane* pane) {
    RECT rc;
    GetClientRect(pane->hwnd, &rc);

    // A thin frame around the pane, drawn in the accent color when it's the
    // active pane.
    int frame = std::max(2, S(2));
    RECT inner = {frame, frame, std::max(frame, static_cast<int>(rc.right) - frame),
                  std::max(frame, static_cast<int>(rc.bottom) - frame)};
    int innerWidth = std::max(0, static_cast<int>(inner.right - inner.left));

    int barHeight = S(44);
    int buttonSize = S(32);
    int gap = S(2);
    int top = inner.top + (barHeight - buttonSize) / 2;
    int x = inner.left + S(4);

    // What fits. The path comes first: when it gets too short, the search box
    // shrinks and then the buttons go that have a key or a menu too.
    int step = buttonSize + gap;
    int searchWidth = std::clamp(innerWidth * 28 / 100, S(110), S(280));
    std::vector<HWND> hidden;
    auto shown = [&](HWND button) {
        return std::find(hidden.begin(), hidden.end(), button) == hidden.end();
    };
    auto pathRoom = [&] {
        int used = S(4) + S(4) + S(4) + S(6) + searchWidth + S(6);
        for (HWND button : {pane->back, pane->forward, pane->up, pane->star,
                            pane->refresh, pane->sort, pane->view,
                            pane->preview}) {
            used += shown(button) ? step : 0;
        }
        return innerWidth - used - (shown(pane->view) ? S(12) : 0);
    };
    int wanted = S(96);
    if (pathRoom() < wanted) {
        searchWidth = std::max(S(110), searchWidth - (wanted - pathRoom()));
    }
    for (HWND button : {pane->refresh, pane->forward, pane->preview,
                        pane->sort, pane->view}) {
        if (pathRoom() < wanted) {
            hidden.push_back(button);
        }
    }
    if (pathRoom() < wanted) {
        searchWidth = std::max(S(70), searchWidth - (wanted - pathRoom()));
    }
    auto place = [&](HWND button, int left) {
        SetWindowPos(button, nullptr, left, top, buttonSize, buttonSize,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS |
                         (shown(button) ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        return shown(button);
    };

    for (HWND button : {pane->back, pane->forward, pane->up}) {
        if (place(button, x)) {
            x += step;
        }
    }

    pane->searchBox = {inner.right - S(6) - searchWidth, top,
                       inner.right - S(6), top + buttonSize};
    int starX = pane->searchBox.left - S(6) + gap;
    for (HWND button : {pane->preview, pane->view, pane->sort}) {
        if (place(button, starX - step)) {
            starX -= step;
        }
    }
    pane->separatorX = 0;
    if (shown(pane->view)) {
        pane->separatorX = starX - S(7);
        starX -= S(12);
    }
    for (HWND button : {pane->refresh, pane->star}) {
        if (place(button, starX - step)) {
            starX -= step;
        }
    }

    pane->pathBox = {x + S(4), top, std::max(x + S(4), starX - S(4)),
                     top + buttonSize};
    int pathWidth = std::max(0, static_cast<int>(pane->pathBox.right -
                                                 pane->pathBox.left));
    SetWindowPos(pane->crumbs, nullptr, pane->pathBox.left + S(2),
                 pane->pathBox.top + S(2), std::max(0, pathWidth - S(4)),
                 buttonSize - S(4), SWP_NOZORDER | SWP_NOACTIVATE);
    LayoutCrumbs(pane);

    int editHeight = g.textHeight + S(2);
    int editTop = top + (buttonSize - editHeight) / 2;
    SetWindowPos(pane->path, nullptr, pane->pathBox.left + S(10), editTop,
                 std::max(0, pathWidth - S(20)), editHeight,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(pane->search, nullptr, pane->searchBox.left + S(32), editTop,
                 std::max(0, static_cast<int>(pane->searchBox.right -
                                              pane->searchBox.left) -
                                 S(40)),
                 editHeight, SWP_NOZORDER | SWP_NOACTIVATE);

    int statusTop = std::max(static_cast<int>(inner.top) + barHeight,
                             static_cast<int>(inner.bottom) - S(26));
    pane->statusRect = {inner.left, statusTop, inner.right, inner.bottom};
    int viewRight = inner.right;
    pane->previewRect = {};
    pane->previewSplitter = {};
    if (pane->showPreview) {
        int previewWidth = static_cast<int>(innerWidth * g.previewRatio);
        previewWidth = std::clamp(previewWidth, S(160),
                                  std::max(S(160), innerWidth - S(220)));
        pane->previewRect = {inner.right - previewWidth, inner.top + barHeight,
                             inner.right, statusTop};
        pane->previewSplitter = {pane->previewRect.left - S(6),
                                 pane->previewRect.top, pane->previewRect.left,
                                 pane->previewRect.bottom};
        viewRight = pane->previewSplitter.left;
    }
    if (pane->browser) {
        RECT view = {inner.left, inner.top + barHeight, viewRight,
                     pane->statusRect.top};
        pane->browser->SetRect(nullptr, view);
    }
    LayoutPreviewContents(pane);
    InvalidateRect(pane->hwnd, nullptr, FALSE);
}

void LayoutMain() {
    RECT rc;
    GetClientRect(g.main, &rc);
    int width = rc.right;
    int height = rc.bottom;

    int topBar = S(kHeaderHeight);
    int buttonHeight = S(32);
    CreateHeaderButtons();

    // [Recent] [Favorites] [Pairs] ... [Swap] [Sync] | [Update to 3.x]
    // [Basket] [Quick Share] [...]
    auto visible = [](HWND button) {
        return button && (GetWindowLongPtrW(button, GWL_STYLE) & WS_VISIBLE);
    };
    HWND leftButtons[] = {g.recentButton, g.favoritesButton, g.pairButton};
    HWND rightButtons[] = {g.swapButton, g.syncButton, g.basketButton,
                           g.inboxButton};
    auto rightWidth = [&] {
        int total = S(8) + S(36) + S(12) + S(12);
        for (HWND button : {g.swapButton, g.syncButton, g.basketButton,
                            g.inboxButton, g.updateButton}) {
            total += visible(button) ? LabelButtonWidth(button) + S(4) : 0;
        }
        return total;
    };
    auto leftWidthNeeded = [&] {
        int total = S(8);
        for (HWND button : leftButtons) {
            total += LabelButtonWidth(button) + S(4);
        }
        return total;
    };
    // Just the icons when there's no room for the text, first at the right.
    for (HWND button : rightButtons) {
        SetCompactButton(button, false);
    }
    for (HWND button : leftButtons) {
        SetCompactButton(button, false);
    }
    int favorites = g.favoritesOnBar ? S(18) + FavoriteChipsWidth() : 0;
    if (leftWidthNeeded() + favorites + rightWidth() > width) {
        for (HWND button : rightButtons) {
            SetCompactButton(button, true);
        }
    }
    if (leftWidthNeeded() + rightWidth() > width) {
        for (HWND button : leftButtons) {
            SetCompactButton(button, true);
        }
    }

    int right = width - S(8);
    auto placeRight = [&](HWND button, int buttonWidth) {
        if (!visible(button)) {
            return;
        }
        right -= buttonWidth;
        SetWindowPos(button, nullptr, right, (topBar - buttonHeight) / 2,
                     buttonWidth, buttonHeight,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        right -= S(4);
    };
    placeRight(g.moreButton, S(36));
    placeRight(g.inboxButton, LabelButtonWidth(g.inboxButton));
    placeRight(g.basketButton, LabelButtonWidth(g.basketButton));
    placeRight(g.updateButton, LabelButtonWidth(g.updateButton));
    right -= S(5);
    g.toolbarSeparatorX = right;
    right -= S(7);
    placeRight(g.syncButton, LabelButtonWidth(g.syncButton));
    placeRight(g.swapButton, LabelButtonWidth(g.swapButton));
    SetWindowPos(g.favoritesBar, nullptr, 0, 0, std::max(0, right), topBar,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    LayoutFavoritesBar();
    InvalidateRect(g.favoritesBar, nullptr, FALSE);

    int divider = S(8);
    int available = std::max(0, width - divider);
    int minWidth = S(220);
    int leftWidth =
        available < 2 * minWidth
            ? available / 2
            : std::clamp(static_cast<int>(available * g.ratio + 0.5), minWidth,
                         available - minWidth);

    g.dividerRect = {leftWidth, topBar, leftWidth + divider, height};
    SetWindowPos(g.panes[0]->hwnd, nullptr, 0, topBar, leftWidth,
                 std::max(0, height - topBar), SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(g.panes[1]->hwnd, nullptr, leftWidth + divider, topBar,
                 std::max(0, width - leftWidth - divider),
                 std::max(0, height - topBar), SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(g.main, nullptr, FALSE);
}

void ApplyTheme() {
    UpdateColors();

    BOOL dark = g.dark;
    DwmSetWindowAttribute(g.main, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                          sizeof(dark));
    AllowDarkModeForWindow(g.main, g.dark);
    SetWindowTheme(g.tooltip, g.dark ? L"DarkMode_Explorer" : nullptr,
                   nullptr);
    for (Pane* pane : g.panes) {
        if (pane) {
            AllowDarkModeForWindow(pane->hwnd, g.dark);
            SetWindowTheme(pane->path, g.dark ? L"DarkMode_CFD" : nullptr,
                           nullptr);
            if (pane->previewText) {
                SetWindowTheme(pane->previewText,
                               g.dark ? L"DarkMode_Explorer" : nullptr, nullptr);
            }
            SetWindowTheme(pane->search, g.dark ? L"DarkMode_CFD" : nullptr,
                           nullptr);
        }
    }
    RedrawWindow(g.main, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

////////////////////////////////////////////////////////////////////////////////
// Pane window

LRESULT CALLBACK PaneWndProc(HWND hWnd,
                             UINT uMsg,
                             WPARAM wParam,
                             LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }

    auto* pane =
        reinterpret_cast<Pane*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (!pane) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }

    switch (uMsg) {
        case WM_SIZE:
            LayoutPane(pane);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            FillRect(dc, &rc, g.barBrush);

            if (pane == ActivePane()) {
                // Outline the active pane in the accent color.
                int frame = std::max(2, S(2));
                HBRUSH accent = CreateSolidBrush(g.colors.accent);
                RECT edges[4] = {{0, 0, rc.right, frame},
                                 {0, rc.bottom - frame, rc.right, rc.bottom},
                                 {0, 0, frame, rc.bottom},
                                 {rc.right - frame, 0, rc.right, rc.bottom}};
                for (const RECT& edge : edges) {
                    FillRect(dc, &edge, accent);
                }
                DeleteObject(accent);
            }

            HPEN pen = CreatePen(PS_SOLID, 1, g.colors.border);
            HGDIOBJ oldPen = SelectObject(dc, pen);
            HGDIOBJ oldBrush = SelectObject(dc, g.editBrush);
            RoundRect(dc, pane->pathBox.left, pane->pathBox.top,
                      pane->pathBox.right, pane->pathBox.bottom, S(8), S(8));
            RoundRect(dc, pane->searchBox.left, pane->searchBox.top,
                      pane->searchBox.right, pane->searchBox.bottom, S(8),
                      S(8));
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
            DeleteObject(pen);

            if (pane->separatorX) {
                RECT line = {pane->separatorX, pane->pathBox.top + S(7),
                             pane->separatorX + std::max(1, S(1)),
                             pane->pathBox.bottom - S(7)};
                HBRUSH brush = CreateSolidBrush(g.colors.border);
                FillRect(dc, &line, brush);
                DeleteObject(brush);
            }

            SetBkMode(dc, TRANSPARENT);
            RECT searchIcon = {pane->searchBox.left + S(6), pane->searchBox.top,
                               pane->searchBox.left + S(30),
                               pane->searchBox.bottom};
            DrawGlyph(dc, kGlyphSearch, g.smallIconFont, searchIcon,
                      g.colors.subtle);

            RECT status = pane->statusRect;
            status.left += S(10);
            status.right -= S(10);
            HGDIOBJ oldFont = SelectObject(dc, g.textFont);
            SetTextColor(dc, g.colors.subtle);
            DrawTextW(dc, pane->statusText.c_str(),
                      static_cast<int>(pane->statusText.size()), &status,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                          DT_NOPREFIX);
            SelectObject(dc, oldFont);
            PaintPreview(pane, dc);

            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_SETCURSOR:
            if (reinterpret_cast<HWND>(wParam) == hWnd &&
                LOWORD(lParam) == HTCLIENT) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hWnd, &pt);
                if (PtInRect(&pane->previewSplitter, pt)) {
                    SetCursor(LoadCursor(nullptr, IDC_SIZEWE));
                    return TRUE;
                }
            }
            break;

        case WM_MOUSEMOVE:
            if (pane->draggingSplitter) {
                RECT rc;
                GetClientRect(hWnd, &rc);
                int width = std::max(1, static_cast<int>(rc.right) - S(4));
                int x = GET_X_LPARAM(lParam);
                g.previewRatio = std::clamp(
                    (rc.right - S(2) - x) / static_cast<double>(width), 0.15,
                    0.75);
                LayoutPane(pane);
                UpdateWindow(hWnd);
            }
            return 0;

        case WM_LBUTTONUP:
            if (pane->draggingSplitter) {
                ReleaseCapture();
            }
            return 0;

        case WM_CAPTURECHANGED:
            if (pane->draggingSplitter) {
                pane->draggingSplitter = false;
                for (Pane* other : g.panes) {
                    if (other && other != pane) {
                        LayoutPane(other);
                    }
                }
            }
            return 0;

        case kPreviewReady:
            OnPreviewReady(pane, lParam);
            return 0;

        case WM_CTLCOLORSTATIC:
            if (reinterpret_cast<HWND>(lParam) == pane->previewText) {
                HDC dc = reinterpret_cast<HDC>(wParam);
                SetTextColor(dc, g.colors.text);
                SetBkColor(dc, g.colors.window);
                return reinterpret_cast<LRESULT>(g.windowBrush);
            }
            break;

        case WM_LBUTTONDOWN:
            if (PtInRect(&pane->previewSplitter,
                         {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)})) {
                pane->draggingSplitter = true;
                SetCapture(hWnd);
                return 0;
            }
            if (PtInRect(&pane->pathBox,
                         {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)})) {
                BeginPathEdit(pane);
            } else if (PtInRect(&pane->searchBox,
                                {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)})) {
                FocusSearchBox(pane);
            } else {
                SetActivePane(pane->index);
                FocusView(pane);
            }
            return 0;

        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case ID_BACK:
                    GoBack(pane);
                    FocusView(pane);
                    return 0;
                case ID_FORWARD:
                    GoForward(pane);
                    FocusView(pane);
                    return 0;
                case ID_UP:
                    GoUp(pane);
                    FocusView(pane);
                    return 0;
                case ID_REFRESH:
                    Refresh(pane);
                    FocusView(pane);
                    return 0;
                case ID_FAVORITE:
                    SetActivePane(pane->index);
                    ToggleFavorite(pane);
                    FocusView(pane);
                    return 0;
                case ID_SORT:
                    SetActivePane(pane->index);
                    ShowSortMenu(pane->sort);
                    FocusView(pane);
                    return 0;
                case ID_VIEW:
                    SetActivePane(pane->index);
                    ShowViewMenu(pane->view);
                    FocusView(pane);
                    return 0;
                case ID_PREVIEW:
                    SetActivePane(pane->index);
                    TogglePreview(pane);
                    FocusView(pane);
                    return 0;
                case ID_PATH:
                    if (HIWORD(wParam) == EN_SETFOCUS) {
                        SetActivePane(pane->index);
                    } else if (HIWORD(wParam) == EN_KILLFOCUS) {
                        EndPathEdit(pane);
                    }
                    return 0;
                case ID_SEARCH:
                    if (HIWORD(wParam) == EN_SETFOCUS) {
                        SetActivePane(pane->index);
                        UpdateSuggestions(pane);
                    } else if (HIWORD(wParam) == EN_KILLFOCUS) {
                        HideSuggestions();
                    } else if (HIWORD(wParam) == EN_CHANGE &&
                               !pane->suppressSearchChange) {
                        // Filter once typing pauses; suggest right away.
                        SetTimer(hWnd, kFilterTimer, 250, nullptr);
                        UpdateSuggestions(pane);
                    }
                    return 0;
            }
            break;

        case WM_TIMER:
            if (wParam == kFilterTimer) {
                KillTimer(hWnd, kFilterTimer);
                ApplyFilter(pane);
                return 0;
            }
            break;

        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, g.colors.text);
            SetBkColor(dc, g.colors.editBackground);
            return reinterpret_cast<LRESULT>(g.editBrush);
        }

        case WM_DRAWITEM:
            DrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;
    }

    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

Pane* CreatePane(int index) {
    auto* pane = new Pane();
    pane->index = index;
    pane->hwnd = CreateWindowExW(
        0, kPaneClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        0, 0, 0, 0, g.main, nullptr, g.instance, pane);

    pane->back = CreateButton(pane->hwnd, ID_BACK, kGlyphBack, L"",
                              L"Back (Alt+Left)");
    pane->forward = CreateButton(pane->hwnd, ID_FORWARD, kGlyphForward, L"",
                                 L"Forward (Alt+Right)");
    pane->up = CreateButton(pane->hwnd, ID_UP, kGlyphUp, L"",
                            L"Up a folder (Alt+Up)");
    pane->refresh = CreateButton(pane->hwnd, ID_REFRESH, kGlyphRefresh, L"",
                                 L"Refresh (F5)");
    pane->star = CreateButton(pane->hwnd, ID_FAVORITE, kGlyphStar, L"",
                              L"Add to favorites (Ctrl+D)");
    pane->sort = CreateButton(pane->hwnd, ID_SORT, kGlyphSort, L"",
                              L"Sort and group this pane");
    pane->view = CreateButton(pane->hwnd, ID_VIEW, kGlyphView, L"",
                              L"Change how this pane shows items");
    pane->preview = CreateButton(
        pane->hwnd, ID_PREVIEW, kGlyphPreview, L"",
        L"Show a preview and details of the selected file (Alt+P)");
    // Up to 3.24, one setting for both panes.
    pane->showPreview =
        ReadIniInt(index == 0 ? L"ShowPreviewLeft" : L"ShowPreviewRight",
                   ReadIniInt(L"ShowPreviewPane", 0)) != 0;
    UpdatePreviewButton(pane);

    pane->crumbs = CreateWindowExW(0, kCrumbClass, L"", WS_CHILD | WS_VISIBLE, 0,
                                   0, 0, 0, pane->hwnd, nullptr, g.instance,
                                   pane);

    pane->search = CreateWindowExW(
        0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0,
        pane->hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_SEARCH)),
        g.instance, nullptr);
    SendMessageW(pane->search, WM_SETFONT, reinterpret_cast<WPARAM>(g.textFont),
                 FALSE);
    AddTooltip(pane->search,
               L"Type to filter this folder and find folders you've visited. "
               L"Enter searches subfolders too (Ctrl+F or Ctrl+P)");

    // Hidden until you click the path bar's empty space to type a path.
    pane->path = CreateWindowExW(
        0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 0, 0,
        pane->hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_PATH)),
        g.instance, nullptr);
    SendMessageW(pane->path, WM_SETFONT, reinterpret_cast<WPARAM>(g.textFont),
                 FALSE);
    SHAutoComplete(pane->path, SHACF_FILESYS_DIRS);

    HRESULT hr = CoCreateInstance(CLSID_ExplorerBrowser, nullptr,
                                  CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(pane->browser.Put()));
    if (SUCCEEDED(hr)) {
        RECT rc = {};
        FOLDERSETTINGS folderSettings = {};
        folderSettings.ViewMode = FVM_DETAILS;
        hr = pane->browser->Initialize(pane->hwnd, &rc, &folderSettings);
    }
    if (FAILED(hr)) {
        pane->browser.Reset();
        return pane;
    }

    int options = kEboNoBorder;
    if (g.showNavigationPane) {
        options |= EBO_SHOWFRAMES;
    }
    pane->browser->SetOptions(static_cast<EXPLORER_BROWSER_OPTIONS>(options));
    // Lets Windows remember each folder's view settings (sort, columns, icon
    // size) separately for each pane.
    pane->browser->SetPropertyBag(index == 0 ? L"DualPane.Left"
                                             : L"DualPane.Right");

    // Filtering as you type uses the folder view's filter hook.
    if (SUCCEEDED(pane->browser->QueryInterface(
            IID_PPV_ARGS(pane->filterSite.Put())))) {
        pane->filter = new NameFilter();
        if (FAILED(pane->filterSite->SetFilter(
                static_cast<IFolderFilter*>(pane->filter)))) {
            pane->filter->Release();
            pane->filter = nullptr;
            pane->filterSite.Reset();
        }
    }

    pane->events = new BrowserEvents(pane);
    pane->browser->Advise(pane->events, &pane->eventsCookie);
    return pane;
}

void DestroyPane(Pane* pane) {
    ClearPreview(pane);
    if (pane->filterSite) {
        pane->filterSite->SetFilter(nullptr);
        pane->filterSite.Reset();
    }
    if (pane->filter) {
        pane->filter->Release();
        pane->filter = nullptr;
    }
    if (pane->browser) {
        if (pane->eventsCookie) {
            pane->browser->Unadvise(pane->eventsCookie);
        }
        pane->browser->Destroy();
        pane->browser.Reset();
    }
    if (pane->events) {
        pane->events->Detach();
        pane->events->Release();
        pane->events = nullptr;
    }
}

////////////////////////////////////////////////////////////////////////////////
// Sort and View menus (for the active pane)

const GUID kFmtidStorage = {
    0xB725F130,
    0x47EF,
    0x101A,
    {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}};

struct SortField {
    PCWSTR name;
    PROPERTYKEY key;
    bool inMoreMenu;
};

// The standard file system columns (PKEY_ItemNameDisplay, PKEY_DateModified,
// PKEY_ItemTypeText, PKEY_Size, PKEY_DateCreated).
const SortField kSortFields[] = {
    {L"Name", {kFmtidStorage, 10}, false},
    {L"Date modified", {kFmtidStorage, 14}, false},
    {L"Type", {kFmtidStorage, 4}, false},
    {L"Size", {kFmtidStorage, 12}, true},
    {L"Date created", {kFmtidStorage, 15}, true},
};

struct ViewMode {
    PCWSTR name;
    FOLDERVIEWMODE mode;
    int iconSize;
};

const ViewMode kViewModes[] = {
    {L"Extra large icons\tCtrl+Shift+1", FVM_ICON, 256},
    {L"Large icons\tCtrl+Shift+2", FVM_ICON, 96},
    {L"Medium icons\tCtrl+Shift+3", FVM_ICON, 48},
    {L"Small icons\tCtrl+Shift+4", FVM_SMALLICON, 16},
    {L"List\tCtrl+Shift+5", FVM_LIST, 16},
    {L"Details\tCtrl+Shift+6", FVM_DETAILS, 16},
    {L"Tiles\tCtrl+Shift+7", FVM_TILE, 48},
    {L"Content\tCtrl+Shift+8", FVM_CONTENT, 32},
};

bool SameKey(const PROPERTYKEY& a, const PROPERTYKEY& b) {
    return IsEqualGUID(a.fmtid, b.fmtid) && a.pid == b.pid;
}

bool GetActiveFolderView(ComPtr<IFolderView2>& folderView) {
    Pane* pane = ActivePane();
    return pane->browser &&
           SUCCEEDED(pane->browser->GetCurrentView(
               IID_PPV_ARGS(folderView.Put()))) &&
           folderView;
}

void AppendMenuItem(HMENU menu,
                    UINT id,
                    PCWSTR text,
                    bool checked,
                    bool radio = true) {
    MENUITEMINFOW mii = {sizeof(mii)};
    mii.fMask = MIIM_ID | MIIM_STRING | MIIM_FTYPE | MIIM_STATE;
    mii.fType = MFT_STRING | (radio ? MFT_RADIOCHECK : 0);
    mii.fState = checked ? MFS_CHECKED : MFS_UNCHECKED;
    mii.wID = id;
    mii.dwTypeData = const_cast<PWSTR>(text);
    InsertMenuItemW(menu, GetMenuItemCount(menu), TRUE, &mii);
}

UINT ShowMenuUnderButton(HMENU menu, HWND button) {
    RECT rc;
    GetWindowRect(button, &rc);
    TPMPARAMS params = {sizeof(params), rc};
    return TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_VERTICAL,
        rc.left, rc.bottom, g.main, &params);
}

SORTCOLUMN CurrentSort(IFolderView2* folderView) {
    SORTCOLUMN current = {kSortFields[0].key, SORT_ASCENDING};
    int sortCount = 0;
    if (SUCCEEDED(folderView->GetSortColumnCount(&sortCount)) &&
        sortCount > 0) {
        folderView->GetSortColumns(&current, 1);
    }
    return current;
}

PROPERTYKEY CurrentGroup(IFolderView2* folderView) {
    PROPERTYKEY key = {};
    BOOL ascending = TRUE;
    if (FAILED(folderView->GetGroupBy(&key, &ascending))) {
        key = {};
    }
    return key;
}

void RunSortCommand(UINT command, IFolderView2* folderView) {
    SORTCOLUMN current = CurrentSort(folderView);
    if (command >= IDM_SORT_FIELD &&
        command < IDM_SORT_FIELD + ARRAYSIZE(kSortFields)) {
        SORTCOLUMN column = {kSortFields[command - IDM_SORT_FIELD].key,
                             current.direction};
        folderView->SetSortColumns(&column, 1);
    } else if (command == IDM_SORT_ASCENDING ||
               command == IDM_SORT_DESCENDING) {
        SORTCOLUMN column = {current.propkey,
                             command == IDM_SORT_ASCENDING ? SORT_ASCENDING
                                                           : SORT_DESCENDING};
        folderView->SetSortColumns(&column, 1);
    } else if (command == IDM_GROUP_NONE) {
        PROPERTYKEY noGroup = {GUID_NULL, 0};
        folderView->SetGroupBy(noGroup, TRUE);
    } else if (command >= IDM_GROUP_FIELD &&
               command < IDM_GROUP_FIELD + ARRAYSIZE(kSortFields)) {
        folderView->SetGroupBy(kSortFields[command - IDM_GROUP_FIELD].key,
                               TRUE);
    }
}

void ShowSortMenu(HWND button) {
    ComPtr<IFolderView2> folderView;
    if (!GetActiveFolderView(folderView)) {
        MessageBeep(MB_ICONINFORMATION);
        return;
    }

    SORTCOLUMN current = CurrentSort(folderView.Get());
    PROPERTYKEY groupKey = CurrentGroup(folderView.Get());

    HMENU menu = CreatePopupMenu();
    HMENU moreMenu = CreatePopupMenu();
    HMENU groupMenu = CreatePopupMenu();
    for (int i = 0; i < static_cast<int>(ARRAYSIZE(kSortFields)); i++) {
        const SortField& field = kSortFields[i];
        bool checked = SameKey(field.key, current.propkey);
        AppendMenuItem(field.inMoreMenu ? moreMenu : menu,
                       IDM_SORT_FIELD + i, field.name, checked);
        AppendMenuItem(groupMenu, IDM_GROUP_FIELD + i, field.name,
                       SameKey(field.key, groupKey));
    }
    AppendMenuW(menu, MF_POPUP | MF_STRING, reinterpret_cast<UINT_PTR>(moreMenu),
                L"More");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuItem(menu, IDM_SORT_ASCENDING, L"Ascending",
                   current.direction == SORT_ASCENDING);
    AppendMenuItem(menu, IDM_SORT_DESCENDING, L"Descending",
                   current.direction == SORT_DESCENDING);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    InsertMenuW(groupMenu, 0, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);
    MENUITEMINFOW none = {sizeof(none)};
    none.fMask = MIIM_ID | MIIM_STRING | MIIM_FTYPE | MIIM_STATE;
    none.fType = MFT_STRING | MFT_RADIOCHECK;
    none.fState = IsEqualGUID(groupKey.fmtid, GUID_NULL) ? MFS_CHECKED : 0;
    none.wID = IDM_GROUP_NONE;
    none.dwTypeData = const_cast<PWSTR>(L"(None)");
    InsertMenuItemW(groupMenu, 0, TRUE, &none);
    AppendMenuW(menu, MF_POPUP | MF_STRING,
                reinterpret_cast<UINT_PTR>(groupMenu), L"Group by");

    UINT command = ShowMenuUnderButton(menu, button);
    DestroyMenu(menu);  // Also destroys the submenus.

    RunSortCommand(command, folderView.Get());
}

void SetViewMode(int index) {
    ComPtr<IFolderView2> folderView;
    if (index < 0 || index >= static_cast<int>(ARRAYSIZE(kViewModes)) ||
        !GetActiveFolderView(folderView)) {
        return;
    }
    folderView->SetViewModeAndIconSize(kViewModes[index].mode,
                                       kViewModes[index].iconSize);
}

int CurrentViewModeIndex(IFolderView2* folderView) {
    FOLDERVIEWMODE mode = FVM_AUTO;
    int iconSize = 0;
    if (FAILED(folderView->GetViewModeAndIconSize(&mode, &iconSize))) {
        return -1;
    }
    switch (mode) {
        case FVM_ICON:
        case FVM_THUMBNAIL:
        case FVM_THUMBSTRIP:
            return iconSize >= 256 ? 0 : iconSize >= 96 ? 1 : 2;
        case FVM_SMALLICON:
            return 3;
        case FVM_LIST:
            return 4;
        case FVM_DETAILS:
            return 5;
        case FVM_TILE:
            return 6;
        case FVM_CONTENT:
            return 7;
        default:
            return -1;
    }
}

int PaneBrowserOptions() {
    int options = kEboNoBorder;
    if (g.showNavigationPane) {
        options |= EBO_SHOWFRAMES;
    }
    return options;
}

void ToggleNavigationPane() {
    g.showNavigationPane = !g.showNavigationPane;
    for (Pane* pane : g.panes) {
        if (!pane->browser) {
            continue;
        }
        pane->browser->SetOptions(
            static_cast<EXPLORER_BROWSER_OPTIONS>(PaneBrowserOptions()));
        // Reopen the folder so the change shows right away.
        Pidl folder = GetPaneFolder(pane);
        Navigate(pane, folder.Get());
    }
}

// These are Windows-wide settings, the same ones File Explorer's View > Show
// menu changes, so File Explorer follows them too.
void ToggleShellSetting(UINT command) {
    SHELLSTATEW state = {};
    DWORD mask = command == IDM_SHOW_EXTENSIONS   ? SSF_SHOWEXTENSIONS
                 : command == IDM_SHOW_HIDDEN     ? SSF_SHOWALLOBJECTS
                                                  : SSF_AUTOCHECKSELECT;
    SHGetSetSettings(&state, mask, FALSE);
    if (command == IDM_SHOW_EXTENSIONS) {
        state.fShowExtensions = !state.fShowExtensions;
    } else if (command == IDM_SHOW_HIDDEN) {
        state.fShowAllObjects = !state.fShowAllObjects;
    } else {
        state.fAutoCheckSelect = !state.fAutoCheckSelect;
    }
    SHGetSetSettings(&state, mask, TRUE);

    DWORD_PTR result;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                        reinterpret_cast<LPARAM>(L"ShellState"),
                        SMTO_ABORTIFHUNG, 200, &result);
    for (Pane* pane : g.panes) {
        Refresh(pane);
    }
}

void RunViewCommand(UINT command) {
    if (command >= IDM_VIEW_MODE &&
        command < IDM_VIEW_MODE + ARRAYSIZE(kViewModes)) {
        SetViewMode(command - IDM_VIEW_MODE);
    } else if (command == IDM_KEEP_BOTH_ALWAYS) {
        g.keepBothOnConflict = !g.keepBothOnConflict;
        SaveSettings();
    } else if (command == IDM_NAVIGATION_PANE) {
        ToggleNavigationPane();
    } else if (command == IDM_FAVORITES_BAR) {
        RunCommand(IDM_FAVORITES_BAR);
    } else if (command == IDM_SHOW_EXTENSIONS || command == IDM_SHOW_HIDDEN ||
               command == IDM_SHOW_CHECKBOXES) {
        ToggleShellSetting(command);
    }
}

void ShowViewMenu(HWND button) {
    ComPtr<IFolderView2> folderView;
    if (!GetActiveFolderView(folderView)) {
        MessageBeep(MB_ICONINFORMATION);
        return;
    }

    int currentMode = CurrentViewModeIndex(folderView.Get());
    HMENU menu = CreatePopupMenu();
    for (int i = 0; i < static_cast<int>(ARRAYSIZE(kViewModes)); i++) {
        AppendMenuItem(menu, IDM_VIEW_MODE + i, kViewModes[i].name,
                       i == currentMode);
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuItem(menu, IDM_NAVIGATION_PANE, L"Navigation pane",
                   g.showNavigationPane, false);
    AppendMenuItem(menu, IDM_FAVORITES_BAR, L"Favorites on the bar",
                   g.favoritesOnBar, false);

    SHELLSTATEW state = {};
    SHGetSetSettings(&state,
                     SSF_SHOWEXTENSIONS | SSF_SHOWALLOBJECTS |
                         SSF_AUTOCHECKSELECT,
                     FALSE);
    HMENU showMenu = CreatePopupMenu();
    AppendMenuItem(showMenu, IDM_SHOW_CHECKBOXES, L"Item check boxes",
                   state.fAutoCheckSelect, false);
    AppendMenuItem(showMenu, IDM_SHOW_EXTENSIONS, L"File name extensions",
                   state.fShowExtensions, false);
    AppendMenuItem(showMenu, IDM_SHOW_HIDDEN, L"Hidden items",
                   state.fShowAllObjects, false);
    AppendMenuW(menu, MF_POPUP | MF_STRING, reinterpret_cast<UINT_PTR>(showMenu),
                L"Show");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuItem(menu, IDM_KEEP_BOTH_ALWAYS,
                   L"Always keep both when names match (F7/F8)",
                   g.keepBothOnConflict, false);

    UINT command = ShowMenuUnderButton(menu, button);
    DestroyMenu(menu);

    RunViewCommand(command);
}

// The same choices on the right-click menu for an empty spot. Their ids are
// moved up, as the low ones are the classic menu's commands there.
constexpr UINT kFolderViewFirst = 0x7800;  // + the id - IDM_SORT_FIELD
constexpr UINT kFolderViewLast = 0x79FF;

void AddFolderViewMenus(HMENU menu, IFolderView2* folderView) {
    auto add = [](HMENU to, UINT id, std::wstring text, bool checked) {
        std::wstring shortcut;
        size_t tab = text.find(L'\t');
        if (tab != std::wstring::npos) {
            shortcut = text.substr(tab + 1);
            text.resize(tab);
        }
        AddCompactCommand(to, kFolderViewFirst + id - IDM_SORT_FIELD, text, 0,
                          shortcut)
            ->checked = checked;
    };
    auto addMenu = [](HMENU to, PCWSTR text, WCHAR glyph, HMENU submenu) {
        auto item = std::make_unique<CompactMenuItem>();
        item->text = text;
        item->glyph = glyph;
        AddCompactItem(to, 0, std::move(item), submenu);
    };

    HMENU view = CreateCompactPopup();
    int currentMode = CurrentViewModeIndex(folderView);
    for (int i = 0; i < static_cast<int>(ARRAYSIZE(kViewModes)); i++) {
        add(view, IDM_VIEW_MODE + i, kViewModes[i].name, i == currentMode);
    }
    AddCompactSeparator(view);
    add(view, IDM_NAVIGATION_PANE, L"Navigation pane", g.showNavigationPane);
    add(view, IDM_FAVORITES_BAR, L"Favorites on the bar", g.favoritesOnBar);
    SHELLSTATEW state = {};
    SHGetSetSettings(&state,
                     SSF_SHOWEXTENSIONS | SSF_SHOWALLOBJECTS |
                         SSF_AUTOCHECKSELECT,
                     FALSE);
    HMENU show = CreateCompactPopup();
    add(show, IDM_SHOW_CHECKBOXES, L"Item check boxes", state.fAutoCheckSelect);
    add(show, IDM_SHOW_EXTENSIONS, L"File name extensions",
        state.fShowExtensions);
    add(show, IDM_SHOW_HIDDEN, L"Hidden items", state.fShowAllObjects);
    addMenu(view, L"Show", 0, show);
    addMenu(menu, L"View", kGlyphView, view);

    SORTCOLUMN current = CurrentSort(folderView);
    PROPERTYKEY groupKey = CurrentGroup(folderView);
    HMENU sort = CreateCompactPopup();
    HMENU group = CreateCompactPopup();
    add(group, IDM_GROUP_NONE, L"(None)",
        IsEqualGUID(groupKey.fmtid, GUID_NULL));
    AddCompactSeparator(group);
    for (int i = 0; i < static_cast<int>(ARRAYSIZE(kSortFields)); i++) {
        add(sort, IDM_SORT_FIELD + i, kSortFields[i].name,
            SameKey(kSortFields[i].key, current.propkey));
        add(group, IDM_GROUP_FIELD + i, kSortFields[i].name,
            SameKey(kSortFields[i].key, groupKey));
    }
    AddCompactSeparator(sort);
    add(sort, IDM_SORT_ASCENDING, L"Ascending",
        current.direction == SORT_ASCENDING);
    add(sort, IDM_SORT_DESCENDING, L"Descending",
        current.direction == SORT_DESCENDING);
    addMenu(menu, L"Sort by", kGlyphSort, sort);
    addMenu(menu, L"Group by", kGlyphGroup, group);
}

bool HandleFolderViewCommand(UINT command, IFolderView2* folderView) {
    if (command < kFolderViewFirst || command > kFolderViewLast) {
        return false;
    }
    UINT id = command - kFolderViewFirst + IDM_SORT_FIELD;
    if (id < IDM_VIEW_MODE) {
        RunSortCommand(id, folderView);
    } else {
        RunViewCommand(id);
    }
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// Main window

void RunCommand(int id) {
    switch (id) {
        case ID_SWAP:
            SwapPanes();
            break;
        case ID_MIRROR:
            ShowInOtherPane();
            break;
        case ID_COPY:
            TransferSelection(false);
            break;
        case ID_MOVE:
            TransferSelection(true);
            break;
        case ID_SYNC:
            ShowSyncDialog();
            break;
        case ID_PREVIEW:
            TogglePreview(ActivePane());
            break;
        case ID_MORE:
            ShowMoreMenu();
            break;
        case ID_UPDATE:
            OfferUpdate();
            break;
        case ID_INBOX:
            OpenInbox(false);
            break;
        case IDM_FAVORITES_BAR:
            g.favoritesOnBar = !g.favoritesOnBar;
            LayoutMain();
            SaveSettings();
            break;
    }
}

LRESULT CALLBACK MainWndProc(HWND hWnd,
                             UINT uMsg,
                             WPARAM wParam,
                             LPARAM lParam) {
    switch (uMsg) {
        case WM_SIZE:
            HideSuggestions();
            if (g.panes[0] && g.panes[1]) {
                LayoutMain();
            }
            PlaceConvertPanel();
            return 0;

        case WM_MOVE:
            HideSuggestions();
            PlaceConvertPanel();
            break;

        case kConvertChanged:
            if (g_convertPanel) {
                InvalidateRect(g_convertPanel, nullptr, FALSE);
            }
            return 0;

        case kConvertFinished:
            OnConvertFinished();
            return 0;

        case kBasketMeasured:
            OnBasketMeasured(wParam, lParam);
            return 0;

        case WM_NCACTIVATE:
            // The basket's panel belongs to the window, so it stays active.
            if (!wParam && BasketPanelShown()) {
                return DefWindowProcW(hWnd, uMsg, TRUE, lParam);
            }
            break;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            RECT topBar = {0, 0, rc.right, S(kHeaderHeight)};
            FillRect(dc, &topBar, g.barBrush);
            if (g.toolbarSeparatorX) {
                RECT separator = {g.toolbarSeparatorX, S(12),
                                  g.toolbarSeparatorX + std::max(1, S(1)),
                                  S(32)};
                HBRUSH separatorBrush = CreateSolidBrush(g.colors.border);
                FillRect(dc, &separator, separatorBrush);
                DeleteObject(separatorBrush);
            }
            FillRect(dc, &g.dividerRect, g.windowBrush);
            RECT line = g.dividerRect;
            line.left = (g.dividerRect.left + g.dividerRect.right) / 2;
            line.right = line.left + 1;
            HBRUSH border = CreateSolidBrush(
                g.draggingDivider ? g.colors.accent : g.colors.border);
            FillRect(dc, &line, border);
            DeleteObject(border);
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_SETCURSOR:
            if (reinterpret_cast<HWND>(wParam) == hWnd &&
                LOWORD(lParam) == HTCLIENT) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hWnd, &pt);
                if (PtInRect(&g.dividerRect, pt)) {
                    SetCursor(LoadCursor(nullptr, IDC_SIZEWE));
                    return TRUE;
                }
            }
            break;

        case WM_LBUTTONDOWN:
            if (PtInRect(&g.dividerRect,
                         {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)})) {
                g.draggingDivider = true;
                SetCapture(hWnd);
                InvalidateRect(hWnd, &g.dividerRect, FALSE);
            }
            return 0;

        case WM_LBUTTONDBLCLK:
            if (PtInRect(&g.dividerRect,
                         {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)})) {
                g.ratio = 0.5;
                LayoutMain();
            }
            return 0;

        case WM_MOUSEMOVE:
            if (g.draggingDivider) {
                RECT rc;
                GetClientRect(hWnd, &rc);
                int divider = S(8);
                int available = rc.right - divider;
                if (available > 0) {
                    g.ratio = std::clamp(
                        (GET_X_LPARAM(lParam) - divider / 2) /
                            static_cast<double>(available),
                        0.1, 0.9);
                    LayoutMain();
                    UpdateWindow(hWnd);
                }
            }
            return 0;

        case WM_LBUTTONUP:
            if (g.draggingDivider) {
                ReleaseCapture();
            }
            return 0;

        case WM_CAPTURECHANGED:
            if (g.draggingDivider) {
                g.draggingDivider = false;
                InvalidateRect(hWnd, &g.dividerRect, FALSE);
            }
            return 0;

        case WM_COMMAND:
            if (LOWORD(wParam) == ID_BASKET) {
                ToggleBasketPanel();
                return 0;
            }
            if (LOWORD(wParam) >= ID_SWAP && LOWORD(wParam) <= ID_INBOX) {
                RunCommand(LOWORD(wParam));
                FocusView(ActivePane());
                return 0;
            }
            break;

        case WM_MEASUREITEM: {
            auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
            if (measure->CtlType == ODT_MENU) {
                if (g_compact.active) {
                    MeasureCompactItem(measure);
                } else {
                    MeasureFolderMenuItem(measure);
                }
                return TRUE;
            }
            break;
        }

        case WM_DRAWITEM: {
            auto* draw = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            if (draw->CtlType == ODT_MENU) {
                if (g_compact.active) {
                    DrawCompactItem(draw);
                } else {
                    DrawFolderMenuItem(draw);
                }
                return TRUE;
            }
            DrawButton(draw);
            return TRUE;
        }

        case WM_TIMER:
            if (wParam == kStatusTimer) {
                TidyAfterUndo();
                CheckInbox();
                for (Pane* pane : g.panes) {
                    if (pane) {
                        UpdateStatus(pane);
                        UpdatePreview(pane);
                        HookPaneView(pane);
                        ApplyPendingSelection(pane);
                    }
                }
                return 0;
            }
            break;

        case kPaneDrop:
            FinishPaneDrop();
            return 0;

        case kStartupUpdateChecked:
            OnStartupUpdateCheck();
            return 0;

        case kShowClassicMenu:
            ShowClassicMenuNow();
            return 0;

        case WM_CONTEXTMENU:
            if (reinterpret_cast<HWND>(wParam) == g.inboxButton) {
                ShowInboxMenu();
                return 0;
            }
            break;

        case WM_ACTIVATE:
            // Put the keyboard focus back where it was when the window is
            // activated again.
            if (LOWORD(wParam) == WA_INACTIVE) {
                HideSuggestions();
                HWND focus = GetFocus();
                if (focus && IsChild(hWnd, focus)) {
                    g.lastFocus = focus;
                }
            } else if (g.lastFocus && IsWindow(g.lastFocus) &&
                       IsChild(hWnd, g.lastFocus)) {
                SetFocus(g.lastFocus);
                return 0;
            }
            break;

        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
            info->ptMinTrackSize = {S(640), S(400)};
            return 0;
        }

        case WM_DPICHANGED: {
            HideBasketPanel();
            g.dpi = HIWORD(wParam);
            UpdateFonts();
            for (Pane* pane : g.panes) {
                SendMessageW(pane->path, WM_SETFONT,
                             reinterpret_cast<WPARAM>(g.textFont), FALSE);
                SendMessageW(pane->search, WM_SETFONT,
                             reinterpret_cast<WPARAM>(g.textFont), FALSE);
            }
            SendMessageW(g.tooltip, WM_SETFONT,
                         reinterpret_cast<WPARAM>(g.textFont), FALSE);
            auto* suggested = reinterpret_cast<RECT*>(lParam);
            SetWindowPos(hWnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            LayoutMain();
            LayoutFavoritesBar();
            return 0;
        }

        case WM_SETTINGCHANGE:
            if (lParam &&
                wcscmp(reinterpret_cast<PCWSTR>(lParam), L"ImmersiveColorSet") == 0) {
                ApplyTheme();
            }
            break;

        case WM_ENDSESSION:
            // Windows is shutting down or signing out: no WM_CLOSE comes.
            if (wParam) {
                SaveSettings();
            }
            return 0;

        case WM_CLOSE:
            if (ConversionsRunning()) {
                if (ShowMessage(L"Stop converting?",
                                L"DualPane is still converting files. If it "
                                L"closes now, the file it's working on isn't "
                                L"finished. Files already converted are kept.",
                                {{kGlyphClose, L"Stop and close"},
                                 {kGlyphConvert, L"Keep converting"}},
                                1) != 0) {
                    return 0;
                }
                CancelConversions();
            }
            SaveSettings();
            DestroyWindow(hWnd);
            return 0;

        case WM_DESTROY:
            RevokeDragDrop(g.basketButton);
            for (Pane* pane : g.panes) {
                if (pane) {
                    DestroyPane(pane);
                }
            }
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

////////////////////////////////////////////////////////////////////////////////
// Keyboard

Pane* PaneFromWindow(HWND hWnd) {
    for (Pane* pane : g.panes) {
        if (pane && (hWnd == pane->hwnd || IsChild(pane->hwnd, hWnd))) {
            return pane;
        }
    }
    return nullptr;
}

// App-wide shortcuts. Returns true if the key was handled.
bool HandleAppKeys(const MSG& msg) {
    if (msg.message != WM_KEYDOWN && msg.message != WM_SYSKEYDOWN) {
        return false;
    }

    bool ctrl = IsKeyDown(VK_CONTROL);
    bool alt = IsKeyDown(VK_MENU);
    bool shift = IsKeyDown(VK_SHIFT);
    WPARAM key = msg.wParam;
    Pane* pane = ActivePane();
    bool inTextBox = IsWindowClass(msg.hwnd, L"Edit");

    // The path box.
    Pane* pathPane = PaneFromWindow(msg.hwnd);
    if (pathPane && msg.hwnd == pathPane->path) {
        if (key == VK_RETURN) {
            WCHAR text[4096];
            GetWindowTextW(pathPane->path, text, ARRAYSIZE(text));
            if (OpenPath(pathPane, text)) {
                FocusView(pathPane);
            } else {
                MessageBeep(MB_ICONWARNING);
            }
            return true;
        }
        if (key == VK_ESCAPE) {
            EndPathEdit(pathPane);
            FocusView(pathPane);
            return true;
        }
    }

    // The search box.
    if (pathPane && msg.hwnd == pathPane->search) {
        bool shown = SuggestionsShown(pathPane);
        if ((key == VK_DOWN || key == VK_UP) && !ctrl && !alt) {
            if (shown) {
                MoveSuggestion(key == VK_DOWN ? 1 : -1);
            } else {
                UpdateSuggestions(pathPane);
            }
            return true;
        }
        if (key == VK_RETURN) {
            if (shown && g_suggest.selected >= 0) {
                ChooseSuggestion(g_suggest.selected);
            } else {
                HideSuggestions();
                SearchSubfolders(pathPane);
            }
            return true;
        }
        if (key == VK_ESCAPE) {
            if (shown) {
                HideSuggestions();  // A second Esc clears the search
            } else {
                ClearSearch(pathPane);
            }
            return true;
        }
        if (key == VK_DELETE && !ctrl && !alt && !shift &&
            ForgetSelectedSuggestion(pathPane)) {
            return true;
        }
    }
    if ((ctrl && !alt && !shift && (key == 'F' || key == 'E')) ||
        (key == VK_F3 && !ctrl && !alt && !shift)) {
        FocusSearchBox(pane);
        return true;
    }

    if (key == VK_F6 && !ctrl && !alt) {
        int next = 1 - g.active;
        SetActivePane(next);
        FocusView(g.panes[next]);
        return true;
    }
    if ((ctrl && !alt && key == 'L') || (alt && !ctrl && key == 'D') ||
        (key == VK_F4 && !alt && !ctrl)) {
        FocusPathBox(pane);
        return true;
    }
    if (alt && !ctrl && !shift) {
        switch (key) {
            case VK_LEFT:
                GoBack(pane);
                return true;
            case VK_RIGHT:
                GoForward(pane);
                return true;
            case VK_UP:
                GoUp(pane);
                return true;
        }
    }
    if (key == VK_BACK && !inTextBox && !ctrl && !alt) {
        GoBack(pane);
        return true;
    }
    if (key == VK_ESCAPE && !ctrl && !alt && !shift && !inTextBox && pane &&
        PaneFromWindow(msg.hwnd) == pane && pane->inSearchResults &&
        pane->searchOrigin) {
        // Back to the folder from search results or recent files.
        ClearSearch(pane);
        return true;
    }
    if (key == VK_F5 && !ctrl && !alt && !shift) {
        Refresh(pane);
        return true;
    }
    if (ctrl && !alt && !shift && key == 'U') {
        SwapPanes();
        return true;
    }
    if (ctrl && !alt && !shift && key == 'M') {
        ShowInOtherPane();
        return true;
    }
    if (ctrl && shift && !alt && key >= '1' && key <= '8') {
        SetViewMode(static_cast<int>(key - '1'));
        return true;
    }
    if (ctrl && !alt && !shift && key == 'B' && !inTextBox) {
        if (!(msg.lParam & 0x40000000)) {  // Not again while it's held down
            ToggleInBasket(SelectedPaths(pane));
        }
        return true;
    }
    if (ctrl && !alt && shift && key == 'D') {
        TogglePair();
        return true;
    }
    if (ctrl && !alt && !shift && key == 'D') {
        ToggleFavorite(pane);
        return true;
    }
    if (ctrl && !alt && !shift && key >= '1' && key <= '9' && !inTextBox) {
        // Ctrl+1 to Ctrl+9 open the first nine favorites.
        int index = static_cast<int>(key - '1');
        if (index < static_cast<int>(g_favorites.size())) {
            OpenFavorite(index, pane);
        } else {
            MessageBeep(MB_ICONINFORMATION);
        }
        return true;
    }
    if (ctrl && !alt && !shift && key == 'P') {
        FocusSearchBox(pane);
        return true;
    }
    if (key == VK_F2 && !ctrl && !alt && !shift && !inTextBox && pane &&
        PaneFromWindow(msg.hwnd) == pane && msg.hwnd != pane->crumbs) {
        // Several items selected: rename them all at once. One item: the
        // usual rename in place.
        ComPtr<IFolderView2> folderView;
        ComPtr<IShellItemArray> selection;
        DWORD count = 0;
        if (pane->browser &&
            SUCCEEDED(pane->browser->GetCurrentView(
                IID_PPV_ARGS(folderView.Put()))) &&
            SUCCEEDED(folderView->GetSelection(FALSE, selection.Put())) &&
            selection && SUCCEEDED(selection->GetCount(&count)) && count > 1 &&
            ShowBatchRename(pane)) {
            return true;
        }
    }
    if (ctrl && shift && !alt && key == 'C' && !inTextBox &&
        PaneFromWindow(msg.hwnd)) {
        CopySelectedPaths(pane);
        return true;
    }
    // Ctrl+`: the key left of 1, whatever the keyboard layout calls it.
    if (ctrl && !alt && ((msg.lParam >> 16) & 0x1FF) == 0x29) {
        if (!(msg.lParam & 0x40000000)) {  // Not again while it's held down
            OpenDefaultTerminal(pane, shift);
        }
        return true;
    }
    if (alt && !ctrl && !shift && key == 'P') {
        TogglePreview(ActivePane());
        return true;
    }
    if (key == VK_F9 && !ctrl && !alt && !shift) {
        ShowSyncDialog();
        return true;
    }
    if ((key == VK_F7 || key == VK_F8) && !ctrl && !alt && !shift) {
        TransferSelection(key == VK_F8);
        return true;
    }
    return false;
}

// Lets the folder view handle its own shortcuts (Ctrl+C, Delete, F2, ...).
bool TranslateForView(MSG* msg) {
    if (msg->message < WM_KEYFIRST || msg->message > WM_KEYLAST) {
        return false;
    }
    Pane* pane = PaneFromWindow(msg->hwnd);
    if (!pane || !pane->browser || msg->hwnd == pane->path ||
        msg->hwnd == pane->search || msg->hwnd == pane->crumbs) {
        return false;
    }
    ComPtr<IShellView> view;
    return SUCCEEDED(pane->browser->GetCurrentView(IID_PPV_ARGS(view.Put()))) &&
           view->TranslateAccelerator(msg) == S_OK;
}

void TrackActivePaneFromFocus() {
    if (Pane* pane = PaneFromWindow(GetFocus())) {
        SetActivePane(pane->index);
    }
}

////////////////////////////////////////////////////////////////////////////////
// Startup

Pidl ParsePath(const std::wstring& path) {
    Pidl pidl;
    if (!path.empty()) {
        SHParseDisplayName(path.c_str(), nullptr, pidl.Put(), 0, nullptr);
    }
    return pidl;
}

Pidl KnownFolder(REFKNOWNFOLDERID id) {
    Pidl pidl;
    SHGetKnownFolderIDList(id, 0, nullptr, pidl.Put());
    return pidl;
}

bool RegisterClasses() {
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = g.instance;
    wc.hIcon = LoadIconW(g.instance, MAKEINTRESOURCEW(1));
    wc.hIconSm = static_cast<HICON>(LoadImageW(
        g.instance, MAKEINTRESOURCEW(1), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = kMainClass;
    if (!RegisterClassExW(&wc)) {
        return false;
    }

    WNDCLASSEXW pane = {sizeof(pane)};
    pane.lpfnWndProc = PaneWndProc;
    pane.hInstance = g.instance;
    pane.hCursor = LoadCursor(nullptr, IDC_ARROW);
    pane.lpszClassName = kPaneClass;
    if (!RegisterClassExW(&pane)) {
        return false;
    }

    WNDCLASSEXW crumbs = {sizeof(crumbs)};
    crumbs.lpfnWndProc = CrumbWndProc;
    crumbs.hInstance = g.instance;
    crumbs.hCursor = LoadCursor(nullptr, IDC_ARROW);
    crumbs.lpszClassName = kCrumbClass;
    if (!RegisterClassExW(&crumbs)) {
        return false;
    }

    WNDCLASSEXW favorites = {sizeof(favorites)};
    favorites.lpfnWndProc = FavoritesWndProc;
    favorites.hInstance = g.instance;
    favorites.hCursor = LoadCursor(nullptr, IDC_ARROW);
    favorites.lpszClassName = kFavoritesClass;
    if (!RegisterClassExW(&favorites)) {
        return false;
    }

    WNDCLASSEXW message = {sizeof(message)};
    message.lpfnWndProc = MessageWndProc;
    message.hInstance = g.instance;
    message.hCursor = LoadCursor(nullptr, IDC_ARROW);
    message.lpszClassName = kMessageClass;
    if (!RegisterClassExW(&message)) {
        return false;
    }

    WNDCLASSEXW host = {sizeof(host)};
    host.lpfnWndProc = PreviewHostWndProc;
    host.hInstance = g.instance;
    host.hCursor = LoadCursor(nullptr, IDC_ARROW);
    host.lpszClassName = kPreviewHostClass;
    if (!RegisterClassExW(&host)) {
        return false;
    }

    WNDCLASSEXW sync = {sizeof(sync)};
    sync.lpfnWndProc = SyncWndProc;
    sync.hInstance = g.instance;
    sync.hCursor = LoadCursor(nullptr, IDC_ARROW);
    sync.lpszClassName = kSyncClass;
    if (!RegisterClassExW(&sync)) {
        return false;
    }

    WNDCLASSEXW suggest = {sizeof(suggest)};
    suggest.lpfnWndProc = SuggestWndProc;
    suggest.hInstance = g.instance;
    suggest.hCursor = LoadCursor(nullptr, IDC_ARROW);
    suggest.lpszClassName = kSuggestClass;
    suggest.style = CS_DROPSHADOW;
    if (!RegisterClassExW(&suggest)) {
        return false;
    }

    WNDCLASSEXW rename = {sizeof(rename)};
    rename.lpfnWndProc = RenameWndProc;
    rename.hInstance = g.instance;
    rename.hCursor = LoadCursor(nullptr, IDC_ARROW);
    rename.lpszClassName = kRenameClass;
    if (!RegisterClassExW(&rename)) {
        return false;
    }

    WNDCLASSEXW sizes = {sizeof(sizes)};
    sizes.lpfnWndProc = SizesWndProc;
    sizes.hInstance = g.instance;
    sizes.hCursor = LoadCursor(nullptr, IDC_ARROW);
    sizes.lpszClassName = kSizesClass;
    if (!RegisterClassExW(&sizes)) {
        return false;
    }

    WNDCLASSEXW trimming = {sizeof(trimming)};
    trimming.lpfnWndProc = TrimWndProc;
    trimming.hInstance = g.instance;
    trimming.hCursor = LoadCursor(nullptr, IDC_ARROW);
    trimming.lpszClassName = kTrimClass;
    if (!RegisterClassExW(&trimming)) {
        return false;
    }
    trimming.lpfnWndProc = JoinWndProc;
    trimming.lpszClassName = kJoinClass;
    if (!RegisterClassExW(&trimming)) {
        return false;
    }
    trimming.style = CS_DBLCLKS;
    trimming.lpfnWndProc = JoinListProc;
    trimming.lpszClassName = kJoinListClass;
    if (!RegisterClassExW(&trimming)) {
        return false;
    }
    trimming.style = 0;
    trimming.lpfnWndProc = TimelineProc;
    trimming.lpszClassName = kTimelineClass;
    if (!RegisterClassExW(&trimming)) {
        return false;
    }
    trimming.lpfnWndProc = TrimViewProc;
    trimming.lpszClassName = kTrimViewClass;
    if (!RegisterClassExW(&trimming)) {
        return false;
    }

    WNDCLASSEXW similarPhotos = {sizeof(similarPhotos)};
    similarPhotos.lpfnWndProc = SimilarWndProc;
    similarPhotos.hInstance = g.instance;
    similarPhotos.hCursor = LoadCursor(nullptr, IDC_ARROW);
    similarPhotos.lpszClassName = kSimilarClass;
    if (!RegisterClassExW(&similarPhotos)) {
        return false;
    }
    similarPhotos.style = CS_DBLCLKS;
    similarPhotos.lpfnWndProc = SimilarGridProc;
    similarPhotos.lpszClassName = kSimilarGridClass;
    if (!RegisterClassExW(&similarPhotos)) {
        return false;
    }

    WNDCLASSEXW photos = {sizeof(photos)};
    photos.lpfnWndProc = PhotosWndProc;
    photos.hInstance = g.instance;
    photos.hCursor = LoadCursor(nullptr, IDC_ARROW);
    photos.lpszClassName = kPhotosClass;
    if (!RegisterClassExW(&photos)) {
        return false;
    }

    WNDCLASSEXW duplicate = {sizeof(duplicate)};
    duplicate.lpfnWndProc = DuplicatesWndProc;
    duplicate.hInstance = g.instance;
    duplicate.hCursor = LoadCursor(nullptr, IDC_ARROW);
    duplicate.lpszClassName = kDuplicatesClass;
    if (!RegisterClassExW(&duplicate)) {
        return false;
    }

    WNDCLASSEXW convert = {sizeof(convert)};
    convert.lpfnWndProc = ConvertPanelProc;
    convert.hInstance = g.instance;
    convert.hCursor = LoadCursor(nullptr, IDC_ARROW);
    convert.lpszClassName = kConvertPanelClass;
    convert.style = CS_DROPSHADOW;
    if (!RegisterClassExW(&convert)) {
        return false;
    }

    WNDCLASSEXW basket = {sizeof(basket)};
    basket.lpfnWndProc = BasketPanelProc;
    basket.hInstance = g.instance;
    basket.hCursor = LoadCursor(nullptr, IDC_ARROW);
    basket.lpszClassName = kBasketPanelClass;
    basket.style = CS_DROPSHADOW;
    if (!RegisterClassExW(&basket)) {
        return false;
    }
    basket.style = 0;
    basket.lpfnWndProc = BasketListProc;
    basket.lpszClassName = kBasketListClass;
    if (!RegisterClassExW(&basket)) {
        return false;
    }

    WNDCLASSEXW conflict = {sizeof(conflict)};
    conflict.lpfnWndProc = ConflictWndProc;
    conflict.hInstance = g.instance;
    conflict.hCursor = LoadCursor(nullptr, IDC_ARROW);
    conflict.lpszClassName = kConflictClass;
    if (!RegisterClassExW(&conflict)) {
        return false;
    }
    conflict.lpfnWndProc = CompareWndProc;
    conflict.lpszClassName = kCompareClass;
    return RegisterClassExW(&conflict) != 0;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    g.instance = instance;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // OLE (not just COM) is needed for drag and drop and the clipboard.
    if (FAILED(OleInitialize(nullptr))) {
        return 1;
    }

    INITCOMMONCONTROLSEX icc = {sizeof(icc),
                                ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);
    AllowDarkModeForApp();

    if (!RegisterClasses()) {
        return 1;
    }

    ChooseIniPath();
    g.ratio = std::clamp(ReadIniInt(L"SplitPercent", 50), 10, 90) / 100.0;
    g.active = ReadIniInt(L"ActivePane", 0) == 1 ? 1 : 0;
    g.showNavigationPane = ReadIniInt(L"ShowNavigationPane", 0) != 0;
    g.keepBothOnConflict = ReadIniInt(L"KeepBothOnConflict", 0) != 0;
    g.favoritesOnBar = ReadIniInt(L"FavoritesOnBar", 0) != 0;
    g.autoCheckUpdates = ReadIniInt(L"AutoCheckUpdates", 1) != 0;
    g.classicMenu = ReadIniInt(L"ClassicContextMenu", 0) != 0;
    g.menuLabels = ReadIniInt(L"MenuButtonLabels", 0) != 0;
    g.menuQuickShare = ReadIniInt(L"MenuQuickShare", 1) != 0;
    g.menuNanaZip = ReadIniInt(L"MenuNanaZip", 1) != 0;
    g.showInbox = ReadIniInt(L"ShowQuickShareButton", 1) != 0;
    g.inboxFolder = ReadIniString(L"QuickShareFolder");
    g.inboxSeen = _wcstoui64(ReadIniString(L"QuickShareSeen").c_str(), nullptr, 10);
    if (g.inboxSeen == 0) {
        // First run: only files that arrive from now on are new.
        g.inboxSeen = NowFileTime();
    }
    g.previewRatio = std::clamp(ReadIniInt(L"PreviewPercent", 36), 15, 75) / 100.0;

    g.dpi = GetDpiForSystem();
    UpdateColors();
    UpdateFonts();

    g.main = CreateWindowExW(
        0, kMainClass, kAppName, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, S(1200), S(760), nullptr, nullptr,
        instance, nullptr);
    if (!g.main) {
        return 1;
    }

    // The window may have opened on a monitor with a different scale.
    UINT windowDpi = GetDpiForWindow(g.main);
    if (windowDpi != g.dpi) {
        g.dpi = windowDpi;
        UpdateFonts();
    }

    g.tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                CW_USEDEFAULT, g.main, nullptr, instance,
                                nullptr);
    SendMessageW(g.tooltip, WM_SETFONT, reinterpret_cast<WPARAM>(g.textFont),
                 FALSE);

    g.swapButton = CreateButton(g.main, ID_SWAP, kGlyphSwap, L"Swap",
                                L"Swap the two folders (Ctrl+U)");
    g.syncButton = CreateButton(
        g.main, ID_SYNC, kGlyphSync, L"Sync",
        L"Copy what's new or different to the other pane's folder (F9)");
    g.moreButton = CreateButton(g.main, ID_MORE, 0xE712, L"",
                                L"Updates and about DualPane");
    g.updateButton = CreateButton(g.main, ID_UPDATE, 0xE896, L"Update",
                                  L"A new version of DualPane is available");
    SetPropW(g.updateButton, L"primary", reinterpret_cast<HANDLE>(1));
    ShowWindow(g.updateButton, SW_HIDE);
    CreateBasketButton();
    g.inboxButton = CreateButton(
        g.main, ID_INBOX, kGlyphInbox, L"Quick Share",
        L"Open the Quick Share folder with the new files selected. "
        L"Right-click for more");
    if (!g.showInbox) {
        ShowWindow(g.inboxButton, SW_HIDE);
    }
    // The system's small icon list, for folder icons in the path bar.
    SHFILEINFOW iconInfo = {};
    g.smallImages = reinterpret_cast<HIMAGELIST>(
        SHGetFileInfoW(L"C:\\", 0, &iconInfo, sizeof(iconInfo),
                       SHGFI_SYSICONINDEX | SHGFI_SMALLICON));
    if (g.smallImages) {
        int width = 16;
        int height = 16;
        ImageList_GetIconSize(g.smallImages, &width, &height);
        g.iconSize = height;
    }

    LoadFavorites();
    LoadBasket();
    UpdateBasketButton();
    LoadRecentFolders();
    g.favoritesBar = CreateWindowExW(
        0, kFavoritesClass, L"",
        WS_CHILD | WS_CLIPCHILDREN | WS_VISIBLE, 0,
        0, 0, 0, g.main,
        nullptr, instance, nullptr);

    g.panes[0] = CreatePane(0);
    g.panes[1] = CreatePane(1);
    if (!g.panes[0]->browser || !g.panes[1]->browser) {
        MessageBoxW(g.main, L"Couldn't create the folder views.", kAppName,
                    MB_ICONERROR);
        DestroyWindow(g.main);
        OleUninitialize();
        return 1;
    }

    ApplyTheme();

    // Folders: command line, then last session, then This PC and Downloads.
    int argc = 0;
    PWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring startPaths[2] = {ReadIniString(L"LeftFolder"),
                                  ReadIniString(L"RightFolder")};
    for (int i = 0; i < 2 && argv && i + 1 < argc; i++) {
        startPaths[i] = argv[i + 1];
    }
    LocalFree(argv);

    const KNOWNFOLDERID* fallbacks[2] = {&FOLDERID_ComputerFolder,
                                         &FOLDERID_Downloads};
    for (int i = 0; i < 2; i++) {
        Pidl pidl = ParsePath(startPaths[i]);
        if (!pidl) {
            pidl = KnownFolder(*fallbacks[i]);
        }
        Navigate(g.panes[i], pidl.Get());
    }

    // Restore the window's last position, if it's still on a screen.
    RECT saved = {ReadIniInt(L"WindowLeft", 0), ReadIniInt(L"WindowTop", 0),
                  ReadIniInt(L"WindowRight", 0),
                  ReadIniInt(L"WindowBottom", 0)};
    if (saved.right - saved.left >= 200 && saved.bottom - saved.top >= 150 &&
        MonitorFromRect(&saved, MONITOR_DEFAULTTONULL)) {
        WINDOWPLACEMENT wp = {sizeof(wp)};
        GetWindowPlacement(g.main, &wp);
        wp.rcNormalPosition = saved;
        wp.showCmd = ReadIniInt(L"WindowMaximized", 0) ? SW_SHOWMAXIMIZED
                                                       : SW_SHOWNORMAL;
        if (showCommand == SW_SHOWMINIMIZED || showCommand == SW_MINIMIZE ||
            showCommand == SW_SHOWMINNOACTIVE) {
            wp.showCmd = showCommand;
        }
        SetWindowPlacement(g.main, &wp);
    } else {
        ShowWindow(g.main, showCommand);
    }

    LayoutMain();
    UpdateTitle();
    FocusView(ActivePane());
    SetTimer(g.main, kStatusTimer, 200, nullptr);
    CleanUpAfterUpdate();
    if (g.autoCheckUpdates) {
        StartStartupUpdateCheck();
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!HandleBasketPanelMessage(msg) && !HandleAppKeys(msg) && !TranslateForView(&msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        TrackActivePaneFromFocus();
    }

    for (Pane* pane : g.panes) {
        delete pane;
    }
    OleUninitialize();
    if (g.restartAfterExit) {
        RestartUpdatedApp();
    }
    return 0;
}
