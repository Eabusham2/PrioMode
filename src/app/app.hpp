// Shared state of the C++ half of PrioMode (games priority + saved rules).
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <memory>
#include <string>
#include <vector>
#include "engine.hpp"
#include "model.hpp"
#include "rules.hpp"

namespace pm {

struct App {
    HWND host = nullptr;
    HINSTANCE instance = nullptr;
    HFONT font = nullptr;
    HFONT bold = nullptr;
    mpg::Settings settings;
    RuleSet rules;
    std::unique_ptr<mpg::Monitor> monitor;
    mpg::Snapshot snapshot;
    mpg::RuleSnapshot ruleSnapshot;
    HWND modal = nullptr;            // open picker or rule editor
    std::wstring importNote;         // what was imported on first run
    bool started = false;
};
App& app();

// Persist and push to the monitor. On failure nothing changes.
bool commitSettings(mpg::Settings next, std::wstring* error = nullptr);
bool commitRules(RuleSet next, std::wstring* error = nullptr);
// Re-read the monitor and refresh the GameMode protector's view.
void pullSnapshot();

// Storage (src/app/storage.cpp).
std::wstring dataDirectory();
std::wstring rulesPath();
RuleSet loadRules(std::wstring* importNote = nullptr);
bool saveRules(const RuleSet& rules, std::wstring* error = nullptr);

// Text helpers.
std::wstring widen(const char* text, UINT codePage = CP_ACP);
std::string narrow(const std::wstring& text, UINT codePage = CP_ACP);
bool containsText(std::wstring value, std::wstring query);
std::wstring basename(std::wstring_view path);
std::wstring friendlyName(std::wstring_view path);
unsigned logicalCpuCount();

// Modal popups share one helper: disable the main window while open.
void beginModal(HWND window);
void endModal(HWND window);

// Pages (src/app/games_page.cpp, src/app/rules_page.cpp).
namespace games {
HWND create(HWND parent, int x, int y, int width, int height);
void refresh();
void addProgram(const std::wstring& path);
HWND page();
// For tests: rows shown, set the search text.
int rowCount();
void setQuery(const std::wstring& query);
bool openPicker();
void closePicker();
}
namespace rules {
HWND create(HWND parent, int x, int y, int width, int height);
void refresh();
HWND page();
// Opens the editor; name may be empty (new rule) or an existing rule.
void edit(HWND owner, const std::wstring& name);
// Apply a rule to running processes now. Returns processes changed; denied counts refusals.
unsigned applyNow(const PriorityRule& rule, unsigned* matched = nullptr, unsigned* denied = nullptr);
int rowCount();
HWND editor();
void closeEditor();
}

}  // namespace pm
