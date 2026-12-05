// "Saved priorities" tab: Task Priority Memory as a PrioMode tab page.
//
// Native port of originals/task-prio-memory (WinForms): the Saved Preferences
// tab (list with on/off checkboxes, Add program, Edit, Remove, Apply all now,
// Open data folder), the "continuously re-apply" option and RuleEditorForm.
// Its Processes tab lives on as "Set priority..." in PrioMode's Processes tab,
// which opens the same editor with Apply now and Save.
#include "app.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <array>

namespace pm::rules {
namespace {

constexpr wchar_t kPageClass[] = L"PrioMode.RulesPage";
constexpr wchar_t kEditorClass[] = L"PrioMode.RuleEditor";
constexpr UINT kToggleMessage = WM_APP + 1;
constexpr int kList = 301, kAdd = 302, kEdit = 303, kRemove = 304, kApplyAll = 305, kFolder = 306, kReapply = 307;
constexpr int kName = 401, kBrowse = 402, kPriority = 403, kAll = 404, kNone = 405, kApplyNow = 406,
              kSave = 407, kCancel = 408, kCpuBase = 500;
constexpr unsigned kMaxCpus = 64;   // rules store a 64-bit mask, as Task Priority Memory did

struct Page {
    HWND window = nullptr, list = nullptr;
    std::vector<PriorityRule> rows;
    std::vector<std::pair<std::wstring, bool>> pendingToggles;
    std::wstring status;
    bool rebuilding = false;
    int width = 0;
} g;

struct Editor {
    HWND window = nullptr, name = nullptr, priority = nullptr, message = nullptr;
    std::array<HWND, kMaxCpus> cpus{};
    unsigned cpuCount = 0;
    bool editing = false;
} e;

const std::array<Priority, 7> kChoices{Priority::Unchanged, Priority::Idle, Priority::BelowNormal, Priority::Normal,
                                       Priority::AboveNormal, Priority::High, Priority::RealTime};

HWND control(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int id,
             int x, int y, int width, int height, DWORD extended = 0) {
    HWND child = CreateWindowExW(extended, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, width, height, parent,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), app().instance, nullptr);
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(app().font), TRUE);
    return child;
}

std::wstring lowerCopy(std::wstring text) {
    CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    return text;
}

std::wstring statusText(const PriorityRule& rule) {
    if (!rule.enabled) return L"Off";
    const auto& byRule = app().ruleSnapshot.byRule;
    const auto found = byRule.find(lowerCopy(rule.name));
    if (found == byRule.end() || !found->second.running) return L"Not running";
    const auto& s = found->second;
    std::wstring text = L"Applied " + std::to_wstring(s.applied) + L" of " + std::to_wstring(s.running);
    if (s.denied) text += L" · access denied";
    return text;
}

void redrawText() {
    RECT top{0, 0, g.width, 46}, bottom{0, 480, g.width, 530};
    InvalidateRect(g.window, &top, TRUE);
    InvalidateRect(g.window, &bottom, TRUE);
}

void fillList() {
    if (!g.window || g.rebuilding) return;
    std::wstring selected;
    const int selection = ListView_GetNextItem(g.list, -1, LVNI_SELECTED);
    if (selection >= 0 && selection < static_cast<int>(g.rows.size())) selected = g.rows[selection].name;
    g.rows = app().rules.rules;
    std::sort(g.rows.begin(), g.rows.end(), [](const PriorityRule& a, const PriorityRule& b) {
        return CompareStringOrdinal(a.name.c_str(), -1, b.name.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    const unsigned cpus = logicalCpuCount();
    g.rebuilding = true;
    SendMessageW(g.list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g.list);
    for (std::size_t index = 0; index < g.rows.size(); ++index) {
        const auto& rule = g.rows[index];
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = static_cast<int>(index);
        item.pszText = const_cast<LPWSTR>(rule.name.c_str());
        ListView_InsertItem(g.list, &item);
        ListView_SetCheckState(g.list, static_cast<int>(index), rule.enabled);
        std::wstring priority = rule.hasPriority() ? priorityLabel(rule.priority) : L"–";
        std::wstring affinity = rule.hasAffinity ? describeAffinity(rule.affinity, std::min(cpus, kMaxCpus)) : L"–";
        std::wstring state = statusText(rule);
        ListView_SetItemText(g.list, static_cast<int>(index), 1, priority.data());
        ListView_SetItemText(g.list, static_cast<int>(index), 2, affinity.data());
        ListView_SetItemText(g.list, static_cast<int>(index), 3, state.data());
        if (!selected.empty() && sameRuleName(rule.name, selected))
            ListView_SetItemState(g.list, static_cast<int>(index), LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
    SendMessageW(g.list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g.list, nullptr, FALSE);
    g.rebuilding = false;
    CheckDlgButton(g.window, kReapply, app().rules.reapplyContinuously ? BST_CHECKED : BST_UNCHECKED);
    redrawText();
}

bool commit(RuleSet next, const std::wstring& success = {}) {
    std::wstring error;
    if (!commitRules(std::move(next), &error)) {
        // Task Priority Memory kept the change for the session when it could
        // not be written; PrioMode refuses it instead so the list never lies.
        g.status = error;
        fillList();
        return false;
    }
    g.status = success;
    fillList();
    return true;
}

const PriorityRule* selectedRule() {
    const int selection = ListView_GetNextItem(g.list, -1, LVNI_SELECTED);
    if (selection < 0 || selection >= static_cast<int>(g.rows.size())) return nullptr;
    return &g.rows[selection];
}

void setEnabled(const std::wstring& name, bool enabled) {
    auto next = app().rules;
    for (auto& rule : next.rules)
        if (sameRuleName(rule.name, name)) {
            if (rule.enabled == enabled) return;
            rule.enabled = enabled;
        }
    commit(std::move(next), name + (enabled ? L" is on." : L" is off."));
}

void removeSelected() {
    const auto* rule = selectedRule();
    if (!rule) { g.status = L"Select a saved priority first."; redrawText(); return; }
    const std::wstring name = rule->name;
    auto next = app().rules;
    removeRule(next, name);
    commit(std::move(next), name + L" removed. Running copies keep their current priority.");
}

void paint(HDC dc) {
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ previous = SelectObject(dc, app().font);
    SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
    RECT top{4, 6, g.width - 4, 44};
    DrawTextW(dc, L"A saved priority is applied to a program every time it starts: its priority, the CPUs it may use, "
                  L"or both. Programs are matched by exe name.", -1, &top, DT_WORDBREAK | DT_NOPREFIX);
    SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
    std::wstring status = g.status;
    if (status.empty() && !app().importNote.empty()) status = app().importNote;
    RECT bottom{4, 488, g.width - 4, 512};
    DrawTextW(dc, status.c_str(), -1, &bottom, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, previous);
}

// ------------------------------------------------------------- editor
PriorityRule readEditor(bool& ok) {
    ok = false;
    PriorityRule rule;
    wchar_t name[300]{};
    GetWindowTextW(e.name, name, 300);
    rule.name = normalizeRuleName(name);
    const auto choice = SendMessageW(e.priority, CB_GETCURSEL, 0, 0);
    rule.priority = choice > 0 && choice < static_cast<LRESULT>(kChoices.size()) ? kChoices[static_cast<std::size_t>(choice)]
                                                                                 : Priority::Unchanged;
    std::uint64_t mask = 0;
    for (unsigned i = 0; i < e.cpuCount; ++i)
        if (SendMessageW(e.cpus[i], BM_GETCHECK, 0, 0) == BST_CHECKED) mask |= 1ull << i;
    if (rule.name.empty()) {
        MessageBoxW(e.window, L"Enter the program's exe name.", L"PrioMode", MB_OK | MB_ICONWARNING);
        return rule;
    }
    if (!mask) {
        MessageBoxW(e.window, L"At least one CPU must stay checked.", L"PrioMode", MB_OK | MB_ICONWARNING);
        return rule;
    }
    // Every CPU checked means "don't restrict affinity" (stored as no mask).
    const std::uint64_t full = fullMask(e.cpuCount);
    rule.hasAffinity = (mask & full) != full;
    rule.affinity = rule.hasAffinity ? mask : 0;
    if (!rule.hasPriority() && !rule.hasAffinity) {
        MessageBoxW(e.window, L"Nothing to remember: choose a priority and/or restrict the CPUs first.",
                    L"PrioMode", MB_OK | MB_ICONINFORMATION);
        return rule;
    }
    ok = true;
    return rule;
}

bool confirmRealtime(const PriorityRule& rule) {
    if (rule.priority != Priority::RealTime) return true;
    return MessageBoxW(e.window, L"Realtime priority can make the whole system unresponsive. Use it anyway?",
                       L"PrioMode", MB_YESNO | MB_ICONWARNING) == IDYES;
}

void editorMessage(const std::wstring& text) { SetWindowTextW(e.message, text.c_str()); }

void editorApplyNow() {
    bool ok = false;
    auto rule = readEditor(ok);
    if (!ok || !confirmRealtime(rule)) return;
    unsigned matched = 0, denied = 0;
    const unsigned changed = applyNow(rule, &matched, &denied);
    if (!matched) editorMessage(rule.name + L" is not running. Save it to apply when it starts.");
    else if (denied) editorMessage(L"Changed " + std::to_wstring(changed) + L" of " + std::to_wstring(matched) +
                                   L"; Windows refused " + std::to_wstring(denied) + L".");
    else editorMessage(L"Applied to " + std::to_wstring(matched) + (matched == 1 ? L" running process." : L" running processes."));
}

void editorSave() {
    bool ok = false;
    auto rule = readEditor(ok);
    if (!ok || !confirmRealtime(rule)) return;
    rule.enabled = true;
    if (const auto* existing = findRule(app().rules, rule.name)) rule.enabled = existing->enabled || !e.editing;
    auto next = app().rules;
    upsertRule(next, rule);
    const std::wstring name = rule.name;
    closeEditor();
    if (commit(std::move(next), name + L" saved.")) {
        applyNow(rule);   // like "Save + remember": also change it now
        app().monitor->applyRulesNow();
    }
}

void browseExe() {
    std::vector<wchar_t> path(32768);
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = e.window;
    dialog.lpstrFilter = L"Windows programs (*.exe)\0*.exe\0\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Choose a program";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (GetOpenFileNameW(&dialog)) SetWindowTextW(e.name, normalizeRuleName(path.data()).c_str());
}

LRESULT CALLBACK EditorProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kBrowse: browseExe(); return 0;
        case kAll: case kNone:
            for (unsigned i = 0; i < e.cpuCount; ++i)
                SendMessageW(e.cpus[i], BM_SETCHECK, LOWORD(wParam) == kAll ? BST_CHECKED : BST_UNCHECKED, 0);
            return 0;
        case kApplyNow: editorApplyNow(); return 0;
        case IDOK:
        case kSave: editorSave(); return 0;
        case IDCANCEL:
        case kCancel: closeEditor(); return 0;
        }
        break;
    case WM_CLOSE: closeEditor(); return 0;
    case WM_DESTROY:
        if (e.window == window) { e.window = nullptr; endModal(window); }
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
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
        case kAdd: edit(app().host, L""); return 0;
        case kEdit: {
            const auto* rule = selectedRule();
            if (rule) edit(app().host, rule->name);
            else { g.status = L"Select a saved priority first."; redrawText(); }
            return 0;
        }
        case kRemove: removeSelected(); return 0;
        case kApplyAll: {
            unsigned total = 0;
            for (const auto& rule : app().rules.rules) if (rule.enabled) total += applyNow(rule);
            if (app().monitor) app().monitor->applyRulesNow();
            g.status = L"Applied saved priorities to running programs (" + std::to_wstring(total) + L" changed).";
            redrawText();
            return 0;
        }
        case kFolder:
            ShellExecuteW(app().host, L"open", dataDirectory().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        case kReapply: {
            auto next = app().rules;
            const bool reapply = IsDlgButtonChecked(window, kReapply) == BST_CHECKED;
            next.reapplyContinuously = reapply;
            commit(std::move(next), reapply ? L"Saved priorities are re-applied on every check."
                                            : L"Saved priorities are applied once to each new process.");
            return 0;
        }
        }
        break;
    case WM_NOTIFY: {
        const auto* header = reinterpret_cast<NMHDR*>(lParam);
        if (header->idFrom != kList) return 0;
        if (header->code == LVN_ITEMCHANGED && !g.rebuilding) {
            const auto& item = *reinterpret_cast<NMLISTVIEW*>(lParam);
            const UINT oldState = item.uOldState & LVIS_STATEIMAGEMASK;
            const UINT newState = item.uNewState & LVIS_STATEIMAGEMASK;
            if ((item.uChanged & LVIF_STATE) && oldState != newState && oldState && newState &&
                item.iItem >= 0 && item.iItem < static_cast<int>(g.rows.size())) {
                g.pendingToggles.emplace_back(g.rows[item.iItem].name, newState == INDEXTOSTATEIMAGEMASK(2));
                PostMessageW(window, kToggleMessage, 0, 0);
            }
        }
        if (header->code == NM_DBLCLK) PostMessageW(window, WM_COMMAND, kEdit, 0);
        if (header->code == LVN_KEYDOWN && reinterpret_cast<NMLVKEYDOWN*>(lParam)->wVKey == VK_DELETE)
            PostMessageW(window, WM_COMMAND, kRemove, 0);
        return 0;
    }
    case kToggleMessage: {
        std::vector<std::pair<std::wstring, bool>> pending;
        pending.swap(g.pendingToggles);
        for (const auto& change : pending) setEnabled(change.first, change.second);
        return 0;
    }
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
    WNDCLASSEXW editor = page;
    editor.lpfnWndProc = EditorProc;
    editor.lpszClassName = kEditorClass;
    editor.hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(app().host, GCLP_HICON));
    RegisterClassExW(&editor);
}

}  // namespace

HWND create(HWND parent, int x, int y, int width, int height) {
    registerClasses();
    g.width = width;
    g.window = CreateWindowExW(WS_EX_CONTROLPARENT, kPageClass, L"", WS_CHILD | WS_CLIPCHILDREN,
                               x, y, width, height, parent, nullptr, app().instance, nullptr);
    if (!g.window) return nullptr;
    const int w = width - 8;
    control(g.window, L"BUTTON", L"Add program...", WS_TABSTOP | BS_PUSHBUTTON, kAdd, 4, 50, 130, 28);
    control(g.window, L"BUTTON", L"Edit...", WS_TABSTOP | BS_PUSHBUTTON, kEdit, 142, 50, 90, 28);
    control(g.window, L"BUTTON", L"Remove", WS_TABSTOP | BS_PUSHBUTTON, kRemove, 240, 50, 90, 28);
    control(g.window, L"BUTTON", L"Apply all now", WS_TABSTOP | BS_PUSHBUTTON, kApplyAll, 338, 50, 120, 28);
    control(g.window, L"BUTTON", L"Open data folder", WS_TABSTOP | BS_PUSHBUTTON, kFolder, 466, 50, 140, 28);
    g.list = control(g.window, WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                     kList, 4, 88, w, 330, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(g.list, LVS_EX_FULLROWSELECT | LVS_EX_CHECKBOXES | LVS_EX_DOUBLEBUFFER);
    const std::array<const wchar_t*, 4> titles{L"Program", L"Priority", L"CPU affinity", L"Status"};
    const std::array<int, 4> widths{w - 520, 120, 200, 180};
    for (int i = 0; i < 4; ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        column.pszText = const_cast<LPWSTR>(titles[i]);
        column.cx = widths[i];
        column.iSubItem = i;
        ListView_InsertColumn(g.list, i, &column);
    }
    control(g.window, L"BUTTON", L"Re-apply continuously (for programs that reset their own priority or CPUs)",
            WS_TABSTOP | BS_AUTOCHECKBOX, kReapply, 4, 428, w, 24);
    control(g.window, L"STATIC",
            L"Without it, each new process gets its saved priority once, and you can still change it by hand.",
            SS_LEFT, 0, 24, 454, w - 20, 22);
    fillList();
    return g.window;
}

void refresh() { fillList(); }

HWND page() { return g.window; }

int rowCount() { return g.list ? ListView_GetItemCount(g.list) : -1; }

HWND editor() { return e.window; }

void edit(HWND owner, const std::wstring& requested) {
    registerClasses();
    if (e.window) { SetForegroundWindow(e.window); return; }
    const PriorityRule* existing = requested.empty() ? nullptr : findRule(app().rules, requested);
    e.editing = existing != nullptr;
    e.cpuCount = std::min(logicalCpuCount(), kMaxCpus);
    const int columns = 8;
    const int rows = static_cast<int>((e.cpuCount + columns - 1) / columns);
    const int gridTop = 168, gridHeight = rows * 26;
    const int clientW = 560, clientH = gridTop + gridHeight + 110;
    RECT outer{0, 0, clientW, clientH};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&outer, style, FALSE, WS_EX_DLGMODALFRAME);
    RECT ownerRect{};
    GetWindowRect(owner ? owner : app().host, &ownerRect);
    const int width = outer.right - outer.left, height = outer.bottom - outer.top;
    const int x = ownerRect.left + ((ownerRect.right - ownerRect.left) - width) / 2;
    const int y = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - height) / 2;
    e.window = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kEditorClass,
                               e.editing ? L"Edit saved priority" : L"Save a priority", style, x, y, width, height,
                               app().host, nullptr, app().instance, nullptr);
    if (!e.window) return;
    control(e.window, L"STATIC", L"Program (exe name, without .exe):", SS_LEFT, 0, 16, 14, 400, 20);
    e.name = control(e.window, L"EDIT", (existing ? existing->name : requested).c_str(),
                     WS_TABSTOP | ES_AUTOHSCROLL | (e.editing ? ES_READONLY : 0), kName, 16, 36, 410, 28, WS_EX_CLIENTEDGE);
    HWND browse = control(e.window, L"BUTTON", L"Browse...", WS_TABSTOP | BS_PUSHBUTTON, kBrowse, 434, 36, 110, 28);
    if (e.editing) EnableWindow(browse, FALSE);   // the name is the rule's key
    control(e.window, L"STATIC", L"Priority:", SS_LEFT, 0, 16, 76, 200, 20);
    e.priority = control(e.window, WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kPriority, 16, 96, 240, 240);
    int selected = 0;
    for (std::size_t i = 0; i < kChoices.size(); ++i) {
        SendMessageW(e.priority, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(priorityLabel(kChoices[i])));
        if (existing && existing->priority == kChoices[i]) selected = static_cast<int>(i);
    }
    SendMessageW(e.priority, CB_SETCURSEL, selected, 0);
    control(e.window, L"STATIC", L"CPUs it may use:", SS_LEFT, 0, 16, 140, 200, 20);
    control(e.window, L"BUTTON", L"All", WS_TABSTOP | BS_PUSHBUTTON, kAll, 380, 134, 76, 26);
    control(e.window, L"BUTTON", L"None", WS_TABSTOP | BS_PUSHBUTTON, kNone, 464, 134, 80, 26);
    const std::uint64_t mask = existing && existing->hasAffinity ? existing->affinity : ~0ull;
    for (unsigned i = 0; i < e.cpuCount; ++i) {
        const int col = static_cast<int>(i % columns), row = static_cast<int>(i / columns);
        const std::wstring label = L"CPU " + std::to_wstring(i);
        e.cpus[i] = control(e.window, L"BUTTON", label.c_str(), WS_TABSTOP | BS_AUTOCHECKBOX, kCpuBase + static_cast<int>(i),
                            16 + col * 66, gridTop + row * 26, 64, 24);
        SendMessageW(e.cpus[i], BM_SETCHECK, (mask >> i) & 1 ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    e.message = control(e.window, L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, 0, 16, gridTop + gridHeight + 12, 528, 22);
    const int buttons = gridTop + gridHeight + 52;
    control(e.window, L"BUTTON", L"Apply now", WS_TABSTOP | BS_PUSHBUTTON, kApplyNow, 16, buttons, 110, 32);
    control(e.window, L"BUTTON", L"Save", WS_TABSTOP | BS_DEFPUSHBUTTON, kSave, 336, buttons, 100, 32);
    control(e.window, L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, kCancel, 444, buttons, 100, 32);
    beginModal(e.window);
    ShowWindow(e.window, SW_SHOW);
    SetForegroundWindow(e.window);
    SetFocus(e.editing ? e.priority : e.name);
}

void closeEditor() {
    if (!e.window) return;
    HWND closing = e.window;
    e.window = nullptr;
    endModal(closing);
    DestroyWindow(closing);
}

// Task Priority Memory's ProcessManager.ApplyRule for every running copy.
unsigned applyNow(const PriorityRule& rule, unsigned* matched, unsigned* denied) {
    unsigned changed = 0, found = 0, refused = 0;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
            if (entry.th32ProcessID <= 4 || entry.th32ProcessID == GetCurrentProcessId()) continue;
            if (!sameRuleName(normalizeRuleName(entry.szExeFile), rule.name)) continue;
            ++found;
            HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_SET_INFORMATION, FALSE, entry.th32ProcessID);
            if (!process) { ++refused; continue; }
            bool any = false, failed = false;
            if (rule.hasPriority()) {
                const DWORD want = priorityClass(rule.priority);
                if (GetPriorityClass(process) != want) {
                    if (SetPriorityClass(process, want)) any = true; else failed = true;
                }
            }
            if (rule.hasAffinity) {
                DWORD_PTR current = 0, allowed = 0;
                if (GetProcessAffinityMask(process, &current, &allowed)) {
                    DWORD_PTR want = static_cast<DWORD_PTR>(rule.affinity) & allowed;
                    if (!want) want = allowed;   // never an empty mask
                    if (current != want) { if (SetProcessAffinityMask(process, want)) any = true; else failed = true; }
                } else failed = true;
            }
            CloseHandle(process);
            if (any) ++changed;
            if (failed) ++refused;
        }
        CloseHandle(snapshot);
    }
    if (matched) *matched = found;
    if (denied) *denied = refused;
    return changed;
}

}  // namespace pm::rules
