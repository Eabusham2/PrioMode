// "Game priority" tab: MaxPrioGames' main window as a PrioMode tab page.
//
// Ported from originals/MaxPrioGames/src/app.cpp (App::ensureControls,
// fillList, commit, setEnabled, removeSelected, addProgram, chooseExecutable
// and the running-program picker). The tray icon, startup button and window
// lifetime moved to the PrioMode window; everything on the list works as before.
#include "app.hpp"
#include "policy.hpp"
#include "startup.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <tlhelp32.h>
#include <algorithm>
#include <array>
#include <map>

namespace pm::games {
namespace {

constexpr wchar_t kPageClass[] = L"PrioMode.GamesPage";
constexpr wchar_t kPickerClass[] = L"PrioMode.ProcessPicker";
constexpr UINT kToggleMessage = WM_APP + 1;
constexpr int kSearch = 101, kList = 102, kAdd = 103, kRemove = 104;
constexpr int kDetect = 105, kServices = 106, kInterval = 107, kApply = 108, kAddProcess = 112;
constexpr int kPickFilter = 201, kPickList = 202, kPickAdd = 203, kPickCancel = 204;

struct ProcessChoice { std::wstring name; std::wstring title; std::wstring path; unsigned count = 0; };

struct Row {
    std::wstring key;
    std::wstring name;
    std::wstring id;
    std::wstring path;
    bool custom = false;
    bool service = false;
    bool detected = false;
};

struct Page {
    HWND window = nullptr, list = nullptr, search = nullptr;
    HWND picker = nullptr, pickerList = nullptr, pickerFilter = nullptr;
    std::vector<ProcessChoice> pickerAll, pickerShown;
    std::vector<Row> rows;
    std::vector<std::pair<Row, bool>> pendingToggles;
    std::wstring status;
    bool rebuilding = false;
    int width = 0;
} g;

std::wstring processPath(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    std::vector<wchar_t> text(32768);
    DWORD size = static_cast<DWORD>(text.size());
    const bool good = QueryFullProcessImageNameW(process, 0, text.data(), &size) != FALSE;
    CloseHandle(process);
    return good ? std::wstring(text.data(), size) : std::wstring{};
}

std::wstring canonicalPath(const std::wstring& path) {
    std::wstring canonical;
    HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        const DWORD length = GetFinalPathNameByHandleW(file, nullptr, 0, FILE_NAME_NORMALIZED);
        if (length && length < 32768) {
            std::vector<wchar_t> buffer(length + 1);
            const DWORD written = GetFinalPathNameByHandleW(file, buffer.data(), static_cast<DWORD>(buffer.size()), FILE_NAME_NORMALIZED);
            if (written && written < buffer.size()) canonical.assign(buffer.data(), written);
        }
        CloseHandle(file);
    }
    if (canonical.empty()) {
        const DWORD length = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
        if (length && length < 32768) {
            std::vector<wchar_t> buffer(length + 1);
            const DWORD written = GetFullPathNameW(path.c_str(), static_cast<DWORD>(buffer.size()), buffer.data(), nullptr);
            if (written && written < buffer.size()) canonical.assign(buffer.data(), written);
        }
    }
    if (canonical.rfind(L"\\\\?\\UNC\\", 0) == 0) canonical = L"\\\\" + canonical.substr(8);
    else if (canonical.rfind(L"\\\\?\\", 0) == 0) canonical.erase(0, 4);
    return canonical;
}

// Running programs for the "Add process" picker: one entry per executable
// path (rules are stored per path), with a visible window title when one
// exists so e.g. javaw.exe shows as "Minecraft 1.21.4". Windows' own
// binaries are left out to keep the list to things a player would pick.
std::vector<ProcessChoice> runningPrograms(const std::wstring& self) {
    std::map<DWORD, std::wstring> titles;
    EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
        auto& found = *reinterpret_cast<std::map<DWORD, std::wstring>*>(parameter);
        if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER)) return TRUE;
        if (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        // Never query our own windows: GetWindowText would send to this thread.
        if (!pid || pid == GetCurrentProcessId() || found.count(pid)) return TRUE;
        wchar_t text[256]{};
        if (GetWindowTextW(window, text, 256) > 0) found[pid] = text;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&titles));
    wchar_t windowsDirectory[MAX_PATH]{};
    const UINT length = GetWindowsDirectoryW(windowsDirectory, MAX_PATH);
    const std::wstring windowsRoot = length && length < MAX_PATH ? std::wstring(windowsDirectory, length) : std::wstring{};
    std::map<std::wstring, ProcessChoice> byPath;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
            if (entry.th32ProcessID <= 4 || entry.th32ProcessID == GetCurrentProcessId()) continue;
            const std::wstring path = processPath(entry.th32ProcessID);
            if (path.empty() || mpg::samePath(path, self)) continue;
            if (!windowsRoot.empty() && mpg::pathWithin(path, windowsRoot)) continue;
            auto& choice = byPath[mpg::normalizePath(path)];
            if (choice.path.empty()) { choice.path = path; choice.name = basename(path); }
            ++choice.count;
            const auto title = titles.find(entry.th32ProcessID);
            if (choice.title.empty() && title != titles.end()) choice.title = title->second;
        }
        CloseHandle(snapshot);
    }
    std::vector<ProcessChoice> result;
    for (auto& item : byPath) result.push_back(std::move(item.second));
    std::sort(result.begin(), result.end(), [](const ProcessChoice& left, const ProcessChoice& right) {
        if (left.title.empty() != right.title.empty()) return !left.title.empty();
        return CompareStringOrdinal(left.name.c_str(), -1, right.name.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    return result;
}

HWND control(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int id,
             int x, int y, int width, int height, DWORD extended = 0) {
    HWND child = CreateWindowExW(extended, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, width, height, parent,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), app().instance, nullptr);
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(app().font), TRUE);
    return child;
}

bool enabled(const Row& row) {
    const auto& settings = app().settings;
    if (row.custom)
        return std::none_of(settings.excludedPaths.begin(), settings.excludedPaths.end(),
            [&](const std::wstring& path) { return mpg::samePath(path, row.path); });
    if (row.service && !settings.includeGameServices) return false;
    return std::find(settings.disabledDefaults.begin(), settings.disabledDefaults.end(), row.id) == settings.disabledDefaults.end();
}

void syncControls() {
    const auto& settings = app().settings;
    SendDlgItemMessageW(g.window, kDetect, BM_SETCHECK, settings.detectInstalledGames ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageW(g.window, kServices, BM_SETCHECK, settings.includeGameServices ? BST_CHECKED : BST_UNCHECKED, 0);
    SetDlgItemTextW(g.window, kInterval, std::to_wstring(settings.intervalSeconds).c_str());
}

void redrawText() {
    RECT top{0, 0, g.width, 30}, bottom{0, 476, g.width, 520};
    InvalidateRect(g.window, &top, TRUE);
    InvalidateRect(g.window, &bottom, TRUE);
}

void fillList() {
    if (!g.window || g.rebuilding) return;
    const auto& settings = app().settings;
    const auto& snapshot = app().snapshot;
    std::wstring selectedKey;
    const int selection = ListView_GetNextItem(g.list, -1, LVNI_SELECTED);
    if (selection >= 0 && selection < static_cast<int>(g.rows.size())) selectedKey = g.rows[selection].key;
    std::wstring topKey;
    const int top = ListView_GetTopIndex(g.list);
    if (top >= 0 && top < static_cast<int>(g.rows.size())) topKey = g.rows[top].key;
    wchar_t queryText[256]{};
    GetWindowTextW(g.search, queryText, 256);
    const std::wstring query = queryText;
    g.rows.clear();
    for (const auto& entry : mpg::catalog()) {
        bool matches = query.empty() || containsText(entry.name, query);
        for (const auto& executable : entry.executables) matches = matches || containsText(executable, query);
        if (matches) g.rows.push_back({L"default:" + entry.id, entry.name, entry.id, {}, false, entry.service});
    }
    for (const auto& program : settings.customPrograms)
        if (query.empty() || containsText(program.name, query) || containsText(program.path, query))
            g.rows.push_back({L"custom:" + mpg::normalizePath(program.path), program.name, {}, program.path, true, false});
    for (const auto& process : snapshot.processes) {
        if (!process.managed || !process.catalogId.empty() || !mpg::defaultCatalogId(process.path).empty()) continue;
        // PrioMode: a process managed only by a saved priority is not a detected game.
        if (std::find(app().ruleSnapshot.gamePids.begin(), app().ruleSnapshot.gamePids.end(), process.pid) ==
            app().ruleSnapshot.gamePids.end()) continue;
        if (std::any_of(settings.customPrograms.begin(), settings.customPrograms.end(),
            [&](const mpg::CustomProgram& program) { return mpg::samePath(program.path, process.path); })) continue;
        if (std::any_of(settings.excludedPaths.begin(), settings.excludedPaths.end(),
            [&](const std::wstring& path) { return mpg::samePath(path, process.path); })) continue;
        if (std::any_of(g.rows.begin(), g.rows.end(),
            [&](const Row& row) { return row.detected && mpg::samePath(row.path, process.path); })) continue;
        const std::wstring name = process.name.empty() ? friendlyName(process.path) : process.name;
        if (query.empty() || containsText(name, query) || containsText(process.path, query))
            g.rows.push_back({L"detected:" + mpg::normalizePath(process.path), name, {}, process.path, true, false, true});
    }
    std::map<std::wstring, unsigned> activeByPath;
    std::map<std::wstring, unsigned> activeByDefault;
    for (const auto& process : snapshot.processes) {
        if (!process.managed || !process.realtime) continue;
        ++activeByPath[mpg::normalizePath(process.path)];
        const auto id = process.catalogId.empty() ? mpg::defaultCatalogId(process.path) : process.catalogId;
        if (!id.empty()) ++activeByDefault[id];
    }
    g.rebuilding = true;
    SendMessageW(g.list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g.list);
    int scrollTo = 0;
    for (std::size_t index = 0; index < g.rows.size(); ++index) {
        const Row& row = g.rows[index];
        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = static_cast<int>(index);
        item.pszText = const_cast<LPWSTR>(row.name.c_str());
        item.lParam = static_cast<LPARAM>(index);
        ListView_InsertItem(g.list, &item);
        ListView_SetCheckState(g.list, static_cast<int>(index), enabled(row));
        const wchar_t* type = row.detected ? L"Detected" : row.custom ? L"Added" : row.service ? L"Service" : L"Game";
        ListView_SetItemText(g.list, static_cast<int>(index), 1, const_cast<LPWSTR>(type));
        const auto& counts = row.custom ? activeByPath : activeByDefault;
        const auto found = counts.find(row.custom ? mpg::normalizePath(row.path) : row.id);
        const unsigned active = found == counts.end() ? 0 : found->second;
        std::wstring state = active ? L"Realtime × " + std::to_wstring(active) : enabled(row) ? L"Waiting" : L"Off";
        ListView_SetItemText(g.list, static_cast<int>(index), 2, state.data());
        if (row.key == selectedKey) ListView_SetItemState(g.list, static_cast<int>(index), LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        if (row.key == topKey) scrollTo = static_cast<int>(index);
    }
    RECT itemRect{};
    if (scrollTo && ListView_GetItemRect(g.list, 0, &itemRect, LVIR_BOUNDS))
        ListView_Scroll(g.list, 0, scrollTo * (itemRect.bottom - itemRect.top));
    SendMessageW(g.list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g.list, nullptr, FALSE);
    g.rebuilding = false;
    redrawText();
}

bool commit(mpg::Settings next, const std::wstring& success = {}) {
    std::wstring error;
    if (!commitSettings(std::move(next), &error)) {
        g.status = error;
        syncControls();
        fillList();
        return false;
    }
    g.status = success;
    syncControls();
    fillList();
    return true;
}

void setEnabled(const Row& row, bool enable) {
    auto next = app().settings;
    if (row.custom) {
        next.excludedPaths.erase(std::remove_if(next.excludedPaths.begin(), next.excludedPaths.end(),
            [&](const std::wstring& path) { return mpg::samePath(path, row.path); }), next.excludedPaths.end());
        if (!enable) next.excludedPaths.push_back(row.path);
    } else {
        next.disabledDefaults.erase(std::remove(next.disabledDefaults.begin(), next.disabledDefaults.end(), row.id), next.disabledDefaults.end());
        if (!enable) next.disabledDefaults.push_back(row.id);
        else if (row.service) next.includeGameServices = true;
    }
    commit(std::move(next));
}

void removeSelected() {
    const int selected = ListView_GetNextItem(g.list, -1, LVNI_SELECTED);
    if (selected < 0 || selected >= static_cast<int>(g.rows.size())) return;
    const Row row = g.rows[selected];
    if (!row.custom) { setEnabled(row, false); return; }
    auto next = app().settings;
    next.customPrograms.erase(std::remove_if(next.customPrograms.begin(), next.customPrograms.end(),
        [&](const mpg::CustomProgram& program) { return mpg::samePath(program.path, row.path); }), next.customPrograms.end());
    if (std::none_of(next.excludedPaths.begin(), next.excludedPaths.end(),
        [&](const std::wstring& path) { return mpg::samePath(path, row.path); })) next.excludedPaths.push_back(row.path);
    commit(std::move(next));
}

void chooseExecutable() {
    std::vector<wchar_t> path(32768);
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = app().host;
    dialog.lpstrFilter = L"Windows programs (*.exe)\0*.exe\0\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Add a program";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (GetOpenFileNameW(&dialog)) addProgram(path.data());
}

void fillPicker() {
    if (!g.pickerList) return;
    wchar_t queryText[256]{};
    GetWindowTextW(g.pickerFilter, queryText, 256);
    const std::wstring query = queryText;
    g.pickerShown.clear();
    for (const auto& choice : g.pickerAll)
        if (query.empty() || containsText(choice.name, query) || containsText(choice.title, query) || containsText(choice.path, query))
            g.pickerShown.push_back(choice);
    SendMessageW(g.pickerList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g.pickerList);
    for (std::size_t index = 0; index < g.pickerShown.size(); ++index) {
        const auto& choice = g.pickerShown[index];
        std::wstring name = choice.name;
        if (choice.count > 1) name += L"  ×" + std::to_wstring(choice.count);
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = static_cast<int>(index);
        item.pszText = name.data();
        ListView_InsertItem(g.pickerList, &item);
        ListView_SetItemText(g.pickerList, static_cast<int>(index), 1, const_cast<LPWSTR>(choice.title.c_str()));
        ListView_SetItemText(g.pickerList, static_cast<int>(index), 2, const_cast<LPWSTR>(choice.path.c_str()));
    }
    if (!g.pickerShown.empty()) ListView_SetItemState(g.pickerList, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    SendMessageW(g.pickerList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g.pickerList, nullptr, TRUE);
}

void addPicked() {
    const int selected = g.pickerList ? ListView_GetNextItem(g.pickerList, -1, LVNI_SELECTED) : -1;
    if (selected < 0 || selected >= static_cast<int>(g.pickerShown.size())) return;
    const std::wstring path = g.pickerShown[selected].path;
    closePicker();
    addProgram(path);
}

void applyInterval() {
    wchar_t text[20]{};
    GetDlgItemTextW(g.window, kInterval, text, 20);
    wchar_t* end = nullptr;
    const unsigned long interval = wcstoul(text, &end, 10);
    if (!*text || !end || *end || interval < 1 || interval > 60) {
        g.status = L"Choose a check interval from 1 to 60 seconds.";
        redrawText();
        return;
    }
    auto next = app().settings;
    next.intervalSeconds = static_cast<unsigned>(interval);
    commit(std::move(next), L"Checks every " + std::to_wstring(interval) + L" s.");
}

void paint(HDC dc) {
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ previous = SelectObject(dc, app().font);
    SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
    const unsigned count = app().snapshot.realtimeCount;
    const std::wstring summary = std::to_wstring(count) + (count == 1 ? L" process" : L" processes") +
        L" at Realtime  ·  Recognized games and programs you add get Realtime priority on every CPU while they run.";
    RECT top{4, 6, g.width - 4, 28};
    DrawTextW(dc, summary.c_str(), -1, &top, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
    RECT bottom{4, 488, g.width - 4, 512};
    DrawTextW(dc, g.status.c_str(), -1, &bottom, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, previous);
}

LRESULT CALLBACK PageProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window, &ps);
        paint(dc);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kSearch: if (HIWORD(wParam) == EN_CHANGE) fillList(); return 0;
        case kAdd: chooseExecutable(); return 0;
        case kAddProcess: openPicker(); return 0;
        case kRemove: removeSelected(); return 0;
        case kApply: applyInterval(); return 0;
        case kDetect: {
            auto next = app().settings;
            next.detectInstalledGames = SendDlgItemMessageW(window, kDetect, BM_GETCHECK, 0, 0) == BST_CHECKED;
            commit(std::move(next));
            return 0;
        }
        case kServices: {
            auto next = app().settings;
            next.includeGameServices = SendDlgItemMessageW(window, kServices, BM_GETCHECK, 0, 0) == BST_CHECKED;
            commit(std::move(next));
            return 0;
        }
        }
        break;
    case WM_NOTIFY: {
        const auto* header = reinterpret_cast<NMHDR*>(lParam);
        if (header->idFrom == kList && header->code == LVN_ITEMCHANGED && !g.rebuilding) {
            const auto& item = *reinterpret_cast<NMLISTVIEW*>(lParam);
            const UINT oldState = item.uOldState & LVIS_STATEIMAGEMASK;
            const UINT newState = item.uNewState & LVIS_STATEIMAGEMASK;
            if ((item.uChanged & LVIF_STATE) && oldState != newState && oldState && newState &&
                item.iItem >= 0 && item.iItem < static_cast<int>(g.rows.size())) {
                // Do not rebuild a list while comctl32 is dispatching its own
                // state-change notification. Apply the copied row next message.
                g.pendingToggles.emplace_back(g.rows[item.iItem], newState == INDEXTOSTATEIMAGEMASK(2));
                PostMessageW(window, kToggleMessage, 0, 0);
            }
        }
        if (header->idFrom == kList && header->code == LVN_KEYDOWN &&
            reinterpret_cast<NMLVKEYDOWN*>(lParam)->wVKey == VK_DELETE)
            PostMessageW(window, WM_COMMAND, kRemove, 0);
        return 0;
    }
    case kToggleMessage: {
        std::vector<std::pair<Row, bool>> pending;
        pending.swap(g.pendingToggles);
        for (const auto& change : pending) setEnabled(change.first, change.second);
        return 0;
    }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT CALLBACK PickerProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kPickFilter: if (HIWORD(wParam) == EN_CHANGE) fillPicker(); return 0;
        case IDOK:
        case kPickAdd: addPicked(); return 0;
        case IDCANCEL:
        case kPickCancel: closePicker(); return 0;
        }
        break;
    case WM_NOTIFY: {
        const auto* header = reinterpret_cast<NMHDR*>(lParam);
        if (header->idFrom == kPickList && (header->code == NM_DBLCLK || header->code == NM_RETURN))
            // Defer: adding destroys this window, which comctl32 is still notifying from.
            PostMessageW(window, WM_COMMAND, kPickAdd, 0);
        return 0;
    }
    case WM_CLOSE: closePicker(); return 0;
    case WM_DESTROY:
        // Also reached when the owner is destroyed first.
        if (g.picker == window) {
            g.picker = g.pickerList = g.pickerFilter = nullptr;
            endModal(window);
        }
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void registerClasses() {
    static bool done = false;
    if (done) return;
    done = true;
    WNDCLASSEXW page{};
    page.cbSize = sizeof(page);
    page.lpfnWndProc = PageProc;
    page.hInstance = app().instance;
    page.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    page.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    page.lpszClassName = kPageClass;
    RegisterClassExW(&page);
    WNDCLASSEXW picker = page;
    picker.lpfnWndProc = PickerProc;
    picker.lpszClassName = kPickerClass;
    picker.hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(app().host, GCLP_HICON));
    RegisterClassExW(&picker);
}

}  // namespace

HWND create(HWND parent, int x, int y, int width, int height) {
    registerClasses();
    g.width = width;
    g.window = CreateWindowExW(WS_EX_CONTROLPARENT, kPageClass, L"", WS_CHILD | WS_CLIPCHILDREN,
                               x, y, width, height, parent, nullptr, app().instance, nullptr);
    if (!g.window) return nullptr;
    const int w = width - 8;
    g.search = control(g.window, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, kSearch, 4, 34, 300, 28, WS_EX_CLIENTEDGE);
    SendMessageW(g.search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Find a game or program"));
    control(g.window, L"BUTTON", L"Add process", WS_TABSTOP | BS_PUSHBUTTON, kAddProcess, 316, 34, 120, 28);
    control(g.window, L"BUTTON", L"Add EXE", WS_TABSTOP | BS_PUSHBUTTON, kAdd, 444, 34, 100, 28);
    control(g.window, L"BUTTON", L"Remove", WS_TABSTOP | BS_PUSHBUTTON, kRemove, 552, 34, 100, 28);
    g.list = control(g.window, WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                     kList, 4, 72, w, 340, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(g.list, LVS_EX_FULLROWSELECT | LVS_EX_CHECKBOXES | LVS_EX_DOUBLEBUFFER);
    const std::array<const wchar_t*, 3> titles{L"Program", L"Type", L"Status"};
    const std::array<int, 3> widths{w - 330, 100, 200};
    for (int i = 0; i < 3; ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        column.pszText = const_cast<LPWSTR>(titles[i]);
        column.cx = widths[i];
        column.iSubItem = i;
        ListView_InsertColumn(g.list, i, &column);
    }
    control(g.window, L"BUTTON", L"Recognize installed games automatically", WS_TABSTOP | BS_AUTOCHECKBOX,
            kDetect, 4, 424, 360, 24);
    control(g.window, L"BUTTON", L"Include game-related services", WS_TABSTOP | BS_AUTOCHECKBOX,
            kServices, 4, 452, 360, 24);
    control(g.window, L"STATIC", L"Check every (seconds):", SS_LEFT, 0, 440, 428, 160, 22);
    HWND interval = control(g.window, L"EDIT", std::to_wstring(app().settings.intervalSeconds).c_str(),
                            WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, kInterval, 604, 424, 52, 28, WS_EX_CLIENTEDGE);
    SendMessageW(interval, EM_SETLIMITTEXT, 2, 0);
    control(g.window, L"BUTTON", L"Apply", WS_TABSTOP | BS_PUSHBUTTON, kApply, 664, 424, 80, 28);
    syncControls();
    fillList();
    return g.window;
}

void refresh() {
    if (!g.window) return;
    syncControls();
    fillList();
}

HWND page() { return g.window; }

void addProgram(const std::wstring& input) {
    const std::wstring path = canonicalPath(input);
    if (path.empty()) { g.status = L"Select an existing executable."; redrawText(); return; }
    if (mpg::samePath(path, mpg::startup::executablePath())) return;
    const auto& settings = app().settings;
    std::wstring defaultId = mpg::defaultCatalogId(path);
    if (defaultId.empty()) {
        // Steam-ID-only catalog entries are resolved by the engine's verified
        // manifest discovery, rather than guessing executable names in the UI.
        for (const auto& process : app().snapshot.processes)
            if (!process.catalogId.empty() && mpg::samePath(process.path, path)) {
                defaultId = process.catalogId;
                break;
            }
    }
    auto next = settings;
    next.excludedPaths.erase(std::remove_if(next.excludedPaths.begin(), next.excludedPaths.end(),
        [&](const std::wstring& old) { return mpg::samePath(old, path); }), next.excludedPaths.end());
    if (!defaultId.empty()) {
        next.disabledDefaults.erase(std::remove(next.disabledDefaults.begin(), next.disabledDefaults.end(), defaultId), next.disabledDefaults.end());
        for (const auto& entry : mpg::catalog()) if (entry.id == defaultId && entry.service) next.includeGameServices = true;
    } else if (std::none_of(next.customPrograms.begin(), next.customPrograms.end(),
        [&](const mpg::CustomProgram& program) { return mpg::samePath(program.path, path); })) {
        next.customPrograms.push_back({friendlyName(path), path});
    }
    commit(std::move(next), friendlyName(path) + L" is included.");
}

int rowCount() { return g.list ? ListView_GetItemCount(g.list) : -1; }

void setQuery(const std::wstring& query) {
    if (!g.search) return;
    SetWindowTextW(g.search, query.c_str());
    fillList();
}

bool openPicker() {
    if (g.picker) { SetForegroundWindow(g.picker); return true; }
    RECT outer{0, 0, 640, 420};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&outer, style, FALSE, WS_EX_DLGMODALFRAME);
    const int width = outer.right - outer.left, height = outer.bottom - outer.top;
    RECT owner{};
    GetWindowRect(app().host, &owner);
    const int x = owner.left + ((owner.right - owner.left) - width) / 2;
    const int y = owner.top + ((owner.bottom - owner.top) - height) / 2;
    g.picker = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kPickerClass, L"Add a running program",
        style, x, y, width, height, app().host, nullptr, app().instance, nullptr);
    if (!g.picker) return false;
    g.pickerFilter = control(g.picker, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, kPickFilter, 12, 12, 616, 28, WS_EX_CLIENTEDGE);
    SendMessageW(g.pickerFilter, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Filter by name, window title, or path"));
    g.pickerList = control(g.picker, WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
        kPickList, 12, 48, 616, 316, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(g.pickerList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    const std::array<const wchar_t*, 3> titles{L"Program", L"Window", L"Path"};
    const std::array<int, 3> widths{170, 190, 420};
    for (int i = 0; i < 3; ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        column.pszText = const_cast<LPWSTR>(titles[i]);
        column.cx = widths[i];
        column.iSubItem = i;
        ListView_InsertColumn(g.pickerList, i, &column);
    }
    control(g.picker, L"BUTTON", L"Add", WS_TABSTOP | BS_DEFPUSHBUTTON, kPickAdd, 440, 376, 90, 32);
    control(g.picker, L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, kPickCancel, 538, 376, 90, 32);
    g.pickerAll = runningPrograms(mpg::startup::executablePath());
    fillPicker();
    beginModal(g.picker);
    ShowWindow(g.picker, SW_SHOW);
    SetForegroundWindow(g.picker);
    SetFocus(g.pickerFilter);
    return true;
}

void closePicker() {
    if (!g.picker) return;
    HWND closing = g.picker;
    g.picker = g.pickerList = g.pickerFilter = nullptr;
    g.pickerAll.clear();
    g.pickerShown.clear();
    endModal(closing);
    DestroyWindow(closing);
}

}  // namespace pm::games
