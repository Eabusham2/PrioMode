// Where PrioMode keeps its files, and the saved-rule file.
//
// Everything lives in %LOCALAPPDATA%\PrioMode (PRIOMODE_CONFIG_DIR overrides):
//   gamemode.ini  GameMode settings        (src/gamemode/config.c)
//   games.ini     MaxPrioGames settings    (src/priority/config.cpp)
//   rules.json    saved priorities         (this file; Task Priority Memory format)
// On first run each file is imported from the app it came from.
#include "app.hpp"
#include <shlobj.h>
#include <vector>

namespace pm {
namespace {

std::wstring environment(const wchar_t* name) {
    std::vector<wchar_t> buffer(32768);
    const DWORD size = GetEnvironmentVariableW(name, buffer.data(), static_cast<DWORD>(buffer.size()));
    return size && size < buffer.size() ? std::wstring(buffer.data(), size) : std::wstring{};
}

bool readFile(const std::wstring& path, std::string& out) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart <= 16 * 1024 * 1024;
    if (ok) {
        out.resize(static_cast<std::size_t>(size.QuadPart));
        DWORD read = 0;
        ok = out.empty() || (ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &read, nullptr) && read == out.size());
    }
    CloseHandle(file);
    return ok;
}

// Write to a temporary file, then replace: a failure never truncates the real file.
bool writeFileAtomic(const std::wstring& path, const std::string& contents) {
    const std::wstring temporary = path + L".tmp";
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = WriteFile(file, contents.data(), static_cast<DWORD>(contents.size()), &written, nullptr) &&
              written == contents.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (ok) ok = MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    if (!ok) DeleteFileW(temporary.c_str());
    return ok;
}

}  // namespace

std::wstring dataDirectory() {
    std::wstring dir = environment(L"PRIOMODE_CONFIG_DIR");
    if (dir.empty()) {
        PWSTR local = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &local))) {
            dir = std::wstring(local) + L"\\PrioMode";
            CoTaskMemFree(local);
        } else {
            dir = L".\\PrioMode";
        }
    }
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    return dir;
}

std::wstring rulesPath() { return dataDirectory() + L"\\rules.json"; }

RuleSet loadRules(std::wstring* importNote) {
    RuleSet rules;
    const auto path = rulesPath();
    std::string text;
    if (readFile(path, text)) {
        if (!parseRules(text, rules)) {
            // Keep the unreadable file for the user instead of overwriting it later.
            MoveFileExW(path.c_str(), (path + L".unreadable").c_str(), MOVEFILE_REPLACE_EXISTING);
            rules = RuleSet{};
        }
        return rules;
    }
    // First run: import Task Priority Memory (%APPDATA%\TaskPrioMemory).
    const auto roaming = environment(L"APPDATA");
    if (roaming.empty()) return rules;
    const auto legacy = roaming + L"\\TaskPrioMemory";
    if (readFile(legacy + L"\\rules.json", text) && parseRules(text, rules)) {
        std::string settings;
        bool reapply = false;
        if (readFile(legacy + L"\\settings.json", settings) && parseLegacySettings(settings, reapply))
            rules.reapplyContinuously = reapply;
        if (saveRules(rules) && importNote && !rules.rules.empty())
            *importNote = L"Imported " + std::to_wstring(rules.rules.size()) + L" saved " +
                          (rules.rules.size() == 1 ? L"priority" : L"priorities") + L" from Task Priority Memory.";
    }
    return rules;
}

bool saveRules(const RuleSet& rules, std::wstring* error) {
    if (error) error->clear();
    if (!writeFileAtomic(rulesPath(), serializeRules(rules))) {
        if (error) *error = L"Saved priorities could not be written to " + rulesPath() + L".";
        return false;
    }
    return true;
}

std::wstring widen(const char* text, UINT codePage) {
    if (!text || !*text) return {};
    const int size = MultiByteToWideChar(codePage, 0, text, -1, nullptr, 0);
    if (size <= 1) return {};
    std::wstring out(static_cast<std::size_t>(size - 1), L'\0');
    MultiByteToWideChar(codePage, 0, text, -1, out.data(), size);
    return out;
}

std::string narrow(const std::wstring& text, UINT codePage) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(codePage, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string out(static_cast<std::size_t>(size - 1), '\0');
    WideCharToMultiByte(codePage, 0, text.c_str(), -1, out.data(), size, nullptr, nullptr);
    return out;
}

bool containsText(std::wstring value, std::wstring query) {
    CharLowerBuffW(value.data(), static_cast<DWORD>(value.size()));
    CharLowerBuffW(query.data(), static_cast<DWORD>(query.size()));
    return value.find(query) != std::wstring::npos;
}

std::wstring basename(std::wstring_view path) {
    const auto split = path.find_last_of(L"\\/");
    return std::wstring(split == std::wstring_view::npos ? path : path.substr(split + 1));
}

std::wstring friendlyName(std::wstring_view path) {
    auto name = basename(path);
    const auto dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos) name.resize(dot);
    return name;
}

unsigned logicalCpuCount() {
    DWORD_PTR process = 0, system = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && system) {
        unsigned count = 0;
        for (DWORD_PTR bits = system; bits; bits >>= 1) count += static_cast<unsigned>(bits & 1);
        // The highest allowed CPU decides how many checkboxes the mask needs.
        unsigned highest = 0;
        for (unsigned i = 0; i < sizeof(DWORD_PTR) * 8; ++i) if (system & (static_cast<DWORD_PTR>(1) << i)) highest = i + 1;
        return highest > count ? highest : count;
    }
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return info.dwNumberOfProcessors ? info.dwNumberOfProcessors : 1;
}

}  // namespace pm
