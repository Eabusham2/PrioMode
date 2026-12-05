// --smoke-test and --benchmark: self-checks run by CI on a real Windows runner.
// Modeled on MaxPrioGames' runSmoke/reportBenchmark, extended to cover all
// three merged apps.
#include "app.hpp"
#include "bridge.h"
#include "policy.hpp"
#include <commctrl.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <sstream>

namespace {

std::uint64_t fileTime(const FILETIME& value) {
    ULARGE_INTEGER result{};
    result.LowPart = value.dwLowDateTime;
    result.HighPart = value.dwHighDateTime;
    return result.QuadPart;
}

std::uint64_t cpuNow() {
    FILETIME created{}, exited{}, kernel{}, user{};
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    return fileTime(kernel) + fileTime(user);
}

bool writeReport(const std::wstring& path, const std::string& content) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool good = WriteFile(file, content.data(), static_cast<DWORD>(content.size()), &written, nullptr) && written == content.size();
    CloseHandle(file);
    return good;
}

void pump(DWORD milliseconds) {
    const auto deadline = GetTickCount64() + milliseconds;
    do {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        Sleep(20);
    } while (GetTickCount64() < deadline);
}

const char* flag(bool value) { return value ? "true" : "false"; }

std::string jsonText(const std::wstring& text) {
    std::string out = "\"";
    for (char c : pm::toUtf8(text)) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(c); }
        else if (static_cast<unsigned char>(c) < 0x20) out += ' ';
        else out.push_back(c);
    }
    return out + "\"";
}

std::uint64_t g_benchmarkTicks = 0, g_benchmarkCpu = 0;

// Save what a window looks like as a 24-bit BMP (for CI screenshots).
bool saveWindowBitmap(HWND window, const std::wstring& path) {
    RECT rect{};
    GetWindowRect(window, &rect);
    const int width = rect.right - rect.left, height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) return false;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = height;   // bottom-up, as BMP files store it
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 24;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (bitmap && bits) {
        HGDIOBJ previous = SelectObject(dc, bitmap);
        const DWORD stride = ((static_cast<DWORD>(width) * 3 + 3) & ~3u);
        const DWORD imageSize = stride * static_cast<DWORD>(height);
        auto blank = [&] {
            GdiFlush();
            const auto* p = static_cast<const unsigned char*>(bits);
            for (DWORD i = 0; i < imageSize; i += 97) if (p[i]) return false;
            return true;
        };
        // WM_PRINT rendering first; a VM without DWM composition can return a
        // black image, so then copy the on-screen pixels instead.
        ok = PrintWindow(window, dc, 0) != FALSE;
        if (!ok || blank()) {
            SetForegroundWindow(window);
            BringWindowToTop(window);
            RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN | RDW_FRAME);
            pump(200);
            ok = BitBlt(dc, 0, 0, width, height, screen, rect.left, rect.top, SRCCOPY | CAPTUREBLT) != FALSE;
        }
        GdiFlush();
        SelectObject(dc, previous);
        BITMAPFILEHEADER file{};
        file.bfType = 0x4D42;
        file.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
        file.bfSize = file.bfOffBits + imageSize;
        std::string data(reinterpret_cast<const char*>(&file), sizeof(file));
        info.bmiHeader.biSizeImage = imageSize;
        data.append(reinterpret_cast<const char*>(&info.bmiHeader), sizeof(info.bmiHeader));
        data.append(static_cast<const char*>(bits), imageSize);
        ok = ok && writeReport(path, data);
    }
    if (bitmap) DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return ok;
}

// PRIOMODE_SCREENSHOTS=<folder>: show the window and save every tab, the
// rule editor and the program picker, so CI can show what the UI looks like.
int captureScreens(HWND host, HWND tab) {
    wchar_t folder[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"PRIOMODE_SCREENSHOTS", folder, MAX_PATH) || !tab) return 0;
    CreateDirectoryW(folder, nullptr);
    int saved = 0;
    ShowWindow(host, SW_SHOWNORMAL);
    SetWindowPos(host, HWND_TOP, 40, 40, 0, 0, SWP_NOSIZE);
    pump(400);
    const int count = static_cast<int>(SendMessageW(tab, TCM_GETITEMCOUNT, 0, 0));
    for (int i = 0; i < count; ++i) {
        SendMessageW(tab, TCM_SETCURSEL, static_cast<WPARAM>(i), 0);
        NMHDR change{};
        change.hwndFrom = tab;
        change.idFrom = static_cast<UINT_PTR>(GetDlgCtrlID(tab));
        change.code = static_cast<UINT>(TCN_SELCHANGE);
        SendMessageW(host, WM_NOTIFY, change.idFrom, reinterpret_cast<LPARAM>(&change));
        pump(500);
        if (saveWindowBitmap(host, std::wstring(folder) + L"\\tab-" + std::to_wstring(i) + L".bmp")) ++saved;
    }
    pm::rules::edit(host, L"chrome");
    pump(400);
    if (pm::rules::editor() && saveWindowBitmap(pm::rules::editor(), std::wstring(folder) + L"\\rule-editor.bmp")) ++saved;
    pm::rules::closeEditor();
    if (pm::games::openPicker()) {
        pump(400);
        if (pm_modal_window() && saveWindowBitmap(pm_modal_window(), std::wstring(folder) + L"\\process-picker.bmp")) ++saved;
        pm::games::closePicker();
    }
    SendMessageW(tab, TCM_SETCURSEL, 0, 0);
    ShowWindow(host, SW_HIDE);
    return saved;
}

}  // namespace

extern "C" int pm_smoke_test(HWND host, HWND tab, const wchar_t* reportPath) {
    using namespace pm;
    auto& state = app();
    std::ostringstream json;
    json << "{\n  \"fixture_mode\": true,\n";

    // What the first run imported (CI seeds GameMode/MaxPrioGames/Task Priority Memory files).
    const auto importedRules = state.rules.rules.size();
    const auto customPrograms = state.settings.customPrograms.size();

    const bool windowCreated = IsWindow(host) != FALSE;
    const int tabs = tab ? static_cast<int>(SendMessageW(tab, TCM_GETITEMCOUNT, 0, 0)) : 0;
    const bool pagesCreated = games::page() && rules::page() && GetParent(games::page()) == host;

    // Monitor: the first scan arrives within an interval.
    bool scanned = false;
    for (int i = 0; i < 100 && !scanned; ++i) { pump(50); pullSnapshot(); scanned = state.snapshot.scanCount > 0; }

    // Game priority tab (MaxPrioGames).
    pm_page_shown(games::page());
    const int catalogRows = games::rowCount();
    // Every catalog game, plus any imported or detected programs.
    const bool catalogListed = catalogRows >= static_cast<int>(mpg::catalog().size());
    games::setQuery(L"__no_matching_program_in_catalog__");
    const bool searchWorks = games::rowCount() == 0;
    games::setQuery(L"");
    const std::wstring fixture = L"C:\\PrioModeFixture\\Smoke Game.exe";
    games::addProgram(fixture);
    const bool customAdded = std::any_of(state.settings.customPrograms.begin(), state.settings.customPrograms.end(),
        [&](const mpg::CustomProgram& program) { return mpg::samePath(program.path, fixture); });
    const bool gameProtected = pm_protect(999999, "c:\\priomodefixture\\smoke game.exe", "smoke game.exe") == 2;
    {
        auto next = state.settings;
        next.customPrograms.erase(std::remove_if(next.customPrograms.begin(), next.customPrograms.end(),
            [&](const mpg::CustomProgram& program) { return mpg::samePath(program.path, fixture); }), next.customPrograms.end());
        commitSettings(std::move(next));
    }
    const bool customRemoved = pm_protect(999999, "c:\\priomodefixture\\smoke game.exe", "smoke game.exe") == 0;
    const bool unrelatedNotProtected = pm_protect(999998, "c:\\tools\\notagame.exe", "notagame.exe") == 0;
    const bool catalogGameProtected = pm_protect(999997, "c:\\games\\cs2\\game\\bin\\win64\\cs2.exe", "cs2.exe") == 2;

    const bool pickerOpened = games::openPicker() && pm_modal_window() && !IsWindowEnabled(host);
    games::closePicker();
    const bool pickerClosed = !pm_modal_window() && IsWindowEnabled(host);

    // Saved priorities tab (Task Priority Memory).
    const auto rowsBefore = rules::rowCount();
    {
        auto next = state.rules;
        PriorityRule rule;
        rule.name = L"PrioModeSmokeRule";
        rule.priority = Priority::BelowNormal;
        rule.hasAffinity = true;
        rule.affinity = 1;
        upsertRule(next, rule);
        commitRules(std::move(next));
    }
    rules::refresh();
    const auto reloaded = loadRules();
    const auto* saved = findRule(reloaded, L"priomodesmokerule");
    const bool ruleSaved = saved && saved->priority == Priority::BelowNormal && saved->hasAffinity && saved->affinity == 1;
    const bool ruleListed = rules::rowCount() == rowsBefore + 1;
    const bool ruleProtected = pm_protect(999996, "", "priomodesmokerule.exe") == 1;
    {
        auto next = state.rules;
        removeRule(next, L"PrioModeSmokeRule");
        commitRules(std::move(next));
    }
    rules::refresh();
    const bool ruleRemoved = rules::rowCount() == rowsBefore && !findRule(loadRules(), L"PrioModeSmokeRule") &&
                             pm_protect(999996, "", "priomodesmokerule.exe") == 0;
    rules::edit(host, L"notepad");
    const bool editorOpened = rules::editor() && pm_modal_window() == rules::editor() && !IsWindowEnabled(host);
    rules::closeEditor();
    const bool editorClosed = !rules::editor() && !pm_modal_window() && IsWindowEnabled(host);

    // Tray "add an open window" menu builds without error.
    HMENU menu = CreatePopupMenu();
    pm_tray_fill_windows(menu, 1800, 40);
    const bool trayMenu = menu != nullptr;
    DestroyMenu(menu);

    const int screenshots = captureScreens(host, tab);

    const bool passed = windowCreated && tabs == 7 && pagesCreated && scanned && catalogListed && searchWorks &&
        customAdded && gameProtected && customRemoved && unrelatedNotProtected && catalogGameProtected &&
        pickerOpened && pickerClosed && ruleSaved && ruleListed && ruleProtected && ruleRemoved &&
        editorOpened && editorClosed && trayMenu;
    json << "  \"passed\": " << flag(passed) << ",\n"
         << "  \"window_created\": " << flag(windowCreated) << ",\n"
         << "  \"tabs\": " << tabs << ",\n"
         << "  \"pages_created\": " << flag(pagesCreated) << ",\n"
         << "  \"monitor_scanned\": " << flag(scanned) << ",\n"
         << "  \"catalog_rows\": " << catalogRows << ",\n"
         << "  \"catalog_entries\": " << mpg::catalog().size() << ",\n"
         << "  \"search_works\": " << flag(searchWorks) << ",\n"
         << "  \"custom_game_added\": " << flag(customAdded) << ",\n"
         << "  \"game_protected_from_game_mode\": " << flag(gameProtected) << ",\n"
         << "  \"removed_game_unprotected\": " << flag(customRemoved) << ",\n"
         << "  \"unrelated_not_protected\": " << flag(unrelatedNotProtected) << ",\n"
         << "  \"catalog_game_protected\": " << flag(catalogGameProtected) << ",\n"
         << "  \"add_process_picker\": " << flag(pickerOpened && pickerClosed) << ",\n"
         << "  \"rule_saved_and_reloaded\": " << flag(ruleSaved) << ",\n"
         << "  \"rule_listed\": " << flag(ruleListed) << ",\n"
         << "  \"rule_program_kept_by_game_mode\": " << flag(ruleProtected) << ",\n"
         << "  \"rule_removed\": " << flag(ruleRemoved) << ",\n"
         << "  \"rule_editor\": " << flag(editorOpened && editorClosed) << ",\n"
         << "  \"tray_window_menu\": " << flag(trayMenu) << ",\n"
         << "  \"screenshots\": " << screenshots << ",\n"
         << "  \"imported_rules\": " << importedRules << ",\n"
         << "  \"imported_custom_programs\": " << customPrograms << ",\n"
         << "  \"import_note\": " << jsonText(state.importNote) << "\n}\n";
    const bool reported = writeReport(reportPath, json.str());
    return passed && reported ? 0 : 2;
}

extern "C" void pm_benchmark_begin(void) {
    g_benchmarkTicks = GetTickCount64();
    g_benchmarkCpu = cpuNow();
}

extern "C" int pm_benchmark_report(const wchar_t* reportPath, unsigned seconds) {
    pm::pullSnapshot();
    const auto cpu = cpuNow() - g_benchmarkCpu;               // 100 ns units
    const auto elapsed = GetTickCount64() - g_benchmarkTicks;  // ms
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    unsigned threads = 0;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        THREADENTRY32 entry{};
        entry.dwSize = sizeof(entry);
        for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
            if (entry.th32OwnerProcessID == GetCurrentProcessId()) ++threads;
        CloseHandle(snapshot);
    }
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    WIN32_FILE_ATTRIBUTE_DATA info{};
    GetFileAttributesExW(exe, GetFileExInfoStandard, &info);
    std::ostringstream json;
    json << "{\n  \"mode\": \"hidden-tray-idle\",\n"
         << "  \"requested_seconds\": " << seconds << ",\n"
         << "  \"elapsed_ms\": " << elapsed << ",\n"
         << "  \"cpu_ms\": " << cpu / 10000.0 << ",\n"
         << "  \"cpu_percent_of_one_core\": " << (elapsed ? cpu / 100.0 / static_cast<double>(elapsed) : 0) << ",\n"
         << "  \"working_set_bytes\": " << memory.WorkingSetSize << ",\n"
         << "  \"peak_working_set_bytes\": " << memory.PeakWorkingSetSize << ",\n"
         << "  \"private_bytes\": " << memory.PrivateUsage << ",\n"
         << "  \"handle_count\": " << handles << ",\n"
         << "  \"thread_count\": " << threads << ",\n"
         << "  \"monitor_scan_count\": " << pm::app().snapshot.scanCount << ",\n"
         << "  \"realtime_count\": " << pm::app().snapshot.realtimeCount << ",\n"
         << "  \"interval_seconds\": " << pm::app().settings.intervalSeconds << ",\n"
         << "  \"binary_bytes\": " << ((static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow) << "\n}\n";
    return writeReport(reportPath, json.str()) ? 1 : 0;
}
