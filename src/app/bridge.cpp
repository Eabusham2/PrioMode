// The C++ side of src/app/bridge.h: owns the priority monitor (MaxPrioGames'
// engine with Task Priority Memory's saved rules) and answers the GameMode
// window and engine.
#include "app.hpp"
#include "bridge.h"
#include "config.hpp"
#include "policy.hpp"
#include "startup.hpp"
#include <algorithm>
#include <mutex>
#include <set>
#include <shared_mutex>

namespace pm {
namespace {

App g_app;

// What the GameMode engine may not close. Read from its worker thread.
struct Protection {
    std::shared_mutex lock;
    std::set<DWORD> gamePids, rulePids;
    std::set<std::wstring> ruleNames;   // lower-case
    mpg::Settings settings;
} g_protection;

std::wstring lowerCopy(std::wstring text) {
    CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    return text;
}

void updateProtection() {
    std::unique_lock<std::shared_mutex> guard(g_protection.lock);
    g_protection.gamePids.clear();
    g_protection.rulePids.clear();
    for (auto pid : g_app.ruleSnapshot.gamePids) g_protection.gamePids.insert(pid);
    for (auto pid : g_app.ruleSnapshot.rulePids) g_protection.rulePids.insert(pid);
    g_protection.ruleNames.clear();
    for (const auto& rule : g_app.rules.rules)
        if (rule.enabled) g_protection.ruleNames.insert(lowerCopy(rule.name));
    g_protection.settings = g_app.settings;
}

struct WindowChoice { std::wstring title; std::wstring path; };
std::vector<WindowChoice> g_trayWindows;

std::wstring processPath(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    std::vector<wchar_t> text(32768);
    DWORD size = static_cast<DWORD>(text.size());
    const bool good = QueryFullProcessImageNameW(process, 0, text.data(), &size) != FALSE;
    CloseHandle(process);
    return good ? std::wstring(text.data(), size) : std::wstring{};
}

// From MaxPrioGames' app.cpp (OpenWindows): visible top-level windows of other
// programs, resolving UWP frames to the hosted app.
std::vector<WindowChoice> openWindows() {
    std::vector<WindowChoice> windows;
    EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
        auto& choices = *reinterpret_cast<std::vector<WindowChoice>*>(parameter);
        if (!IsWindowVisible(window) || window == GetShellWindow()) return TRUE;
        if (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        // Never query our own windows: GetWindowText would send to this thread.
        if (!pid || pid == GetCurrentProcessId()) return TRUE;
        if (GetWindowTextLengthW(window) == 0) return TRUE;
        auto path = processPath(pid);
        if (path.empty()) return TRUE;
        if (CompareStringOrdinal(basename(path).c_str(), -1, L"ApplicationFrameHost.exe", -1, TRUE) == CSTR_EQUAL) {
            struct ChildChoice { DWORD ownerPid; std::wstring path; } child{pid, {}};
            EnumChildWindows(window, [](HWND candidate, LPARAM value) -> BOOL {
                auto& choice = *reinterpret_cast<ChildChoice*>(value);
                DWORD childPid = 0;
                GetWindowThreadProcessId(candidate, &childPid);
                if (childPid && childPid != choice.ownerPid && IsWindowVisible(candidate)) {
                    choice.path = processPath(childPid);
                    if (!choice.path.empty()) return FALSE;
                }
                return TRUE;
            }, reinterpret_cast<LPARAM>(&child));
            if (!child.path.empty()) path = std::move(child.path);
        }
        std::vector<wchar_t> title(static_cast<std::size_t>(GetWindowTextLengthW(window)) + 1);
        if (GetWindowTextW(window, title.data(), static_cast<int>(title.size())) > 0)
            choices.push_back({title.data(), std::move(path)});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&windows));
    std::sort(windows.begin(), windows.end(), [](const WindowChoice& left, const WindowChoice& right) {
        return CompareStringOrdinal(left.title.c_str(), -1, right.title.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    return windows;
}

}  // namespace

App& app() { return g_app; }

bool commitSettings(mpg::Settings next, std::wstring* error) {
    std::wstring problem;
    if (!mpg::saveSettings(next, &problem)) {
        if (error) *error = problem.empty() ? L"Could not save this change." : problem;
        return false;
    }
    g_app.settings = std::move(next);
    if (g_app.monitor) g_app.monitor->update(g_app.settings);
    updateProtection();
    return true;
}

bool commitRules(RuleSet next, std::wstring* error) {
    if (!saveRules(next, error)) return false;
    g_app.rules = std::move(next);
    if (g_app.monitor) g_app.monitor->updateRules(g_app.rules);
    updateProtection();
    return true;
}

void pullSnapshot() {
    if (!g_app.monitor) return;
    g_app.snapshot = g_app.monitor->snapshot();
    g_app.ruleSnapshot = g_app.monitor->ruleSnapshot();
    updateProtection();
}

void beginModal(HWND window) {
    g_app.modal = window;
    if (g_app.host) EnableWindow(g_app.host, FALSE);
}

void endModal(HWND window) {
    if (g_app.modal != window) return;
    g_app.modal = nullptr;
    if (g_app.host) {
        EnableWindow(g_app.host, TRUE);
        if (IsWindowVisible(g_app.host)) SetForegroundWindow(g_app.host);
    }
}

}  // namespace pm

using pm::g_app;

extern "C" {

int pm_init(HWND host, HINSTANCE instance, HFONT font, HFONT bold) {
    if (g_app.started) return 1;
    g_app.host = host;
    g_app.instance = instance;
    g_app.font = font;
    g_app.bold = bold;
    g_app.settings = mpg::loadSettings();
    if (!mpg::validSettings(g_app.settings)) g_app.settings = mpg::Settings{};
    g_app.rules = pm::loadRules(&g_app.importNote);
    pm::updateProtection();
    g_app.monitor = std::make_unique<mpg::Monitor>([host] { PostMessageW(host, WM_APP_PRIO, 0, 0); });
    g_app.monitor->start(g_app.settings, g_app.rules);
    g_app.started = true;
    return 1;
}

void pm_shutdown(void) {
    if (g_app.monitor) g_app.monitor->stop();
}

HWND pm_create_games_page(HWND parent, int x, int y, int width, int height) {
    return pm::games::create(parent, x, y, width, height);
}

HWND pm_create_rules_page(HWND parent, int x, int y, int width, int height) {
    return pm::rules::create(parent, x, y, width, height);
}

void pm_page_shown(HWND page) {
    pm::pullSnapshot();
    if (page == pm::games::page()) pm::games::refresh();
    if (page == pm::rules::page()) pm::rules::refresh();
}

void pm_on_monitor_changed(void) {
    pm::pullSnapshot();
    if (pm::games::page() && IsWindowVisible(pm::games::page())) pm::games::refresh();
    if (pm::rules::page() && IsWindowVisible(pm::rules::page())) pm::rules::refresh();
}

int pm_realtime_count(void) { return static_cast<int>(g_app.snapshot.realtimeCount); }

int pm_active_rule_count(void) {
    int count = 0;
    for (const auto& entry : g_app.ruleSnapshot.byRule) if (entry.second.applied) ++count;
    return count;
}

int pm_protect(unsigned long pid, const char* lpath, const char* lname) {
    std::shared_lock<std::shared_mutex> guard(pm::g_protection.lock);
    if (pm::g_protection.gamePids.count(pid)) return 2;
    if (pm::g_protection.rulePids.count(pid)) return 1;
    // Not seen by the monitor yet (it scans every few seconds): decide from
    // the name and path the same way the monitor will.
    if (lname && *lname && !pm::g_protection.ruleNames.empty()) {
        const auto name = pm::lowerCopy(pm::normalizeRuleName(pm::widen(lname)));
        if (pm::g_protection.ruleNames.count(name)) return 1;
    }
    if (lpath && *lpath) {
        const auto path = pm::widen(lpath);
        if (mpg::matchProgram(path, pm::g_protection.settings).matched) return 2;
    }
    return 0;
}

HWND pm_modal_window(void) { return g_app.modal; }

void pm_edit_rule_for(HWND owner, const char* exe_name) {
    pm::rules::edit(owner, pm::normalizeRuleName(pm::widen(exe_name)));
}

int pm_startup_enabled(void) { return mpg::startup::isEnabled() ? 1 : 0; }

int pm_set_startup(int enable, char* error, int error_size) {
    std::wstring message;
    const bool ok = mpg::startup::setEnabled(enable != 0, message);
    if (error && error_size > 0) {
        const auto text = pm::narrow(message);
        lstrcpynA(error, text.c_str(), error_size);
    }
    return ok ? 1 : 0;
}

int pm_tray_fill_windows(HMENU menu, UINT base, int max) {
    pm::g_trayWindows = pm::openWindows();
    if (static_cast<int>(pm::g_trayWindows.size()) > max) pm::g_trayWindows.resize(static_cast<std::size_t>(max));
    for (std::size_t index = 0; index < pm::g_trayWindows.size(); ++index) {
        std::wstring title = pm::g_trayWindows[index].title;
        if (title.size() > 64) title = title.substr(0, 61) + L"…";
        title += L"  (" + pm::basename(pm::g_trayWindows[index].path) + L")";
        // Menu ampersands are mnemonics; escape application titles literally.
        std::wstring escaped;
        for (wchar_t ch : title) { escaped += ch; if (ch == L'&') escaped += ch; }
        AppendMenuW(menu, MF_STRING, base + static_cast<UINT>(index), escaped.c_str());
    }
    return static_cast<int>(pm::g_trayWindows.size());
}

void pm_tray_window_chosen(int index) {
    if (index < 0 || index >= static_cast<int>(pm::g_trayWindows.size())) return;
    pm::games::addProgram(pm::g_trayWindows[static_cast<std::size_t>(index)].path);
}

}  // extern "C"
