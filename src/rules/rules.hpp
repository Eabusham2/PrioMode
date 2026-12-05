// Saved per-program priority and affinity rules.
//
// Ported from Task Priority Memory (originals/task-prio-memory): ProcessRule,
// AffinityText, RuleStore and JsonFile. Rules keep that app's meaning and its
// rules.json format, so an existing file imports unchanged:
//   * a rule is keyed by the executable name without ".exe", case-insensitive;
//   * it remembers a priority, an affinity mask, or both;
//   * a full affinity mask is stored as "no affinity" (null).
// This header is portable C++17 so it can be unit-tested off Windows.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace pm {

enum class Priority { Unchanged, Idle, BelowNormal, Normal, AboveNormal, High, RealTime };

struct PriorityRule {
    std::wstring name;                 // exe name without ".exe", e.g. L"chrome"
    Priority priority = Priority::Unchanged;
    bool hasAffinity = false;
    std::uint64_t affinity = 0;        // bit N set => may run on CPU N
    bool enabled = true;
    bool hasPriority() const { return priority != Priority::Unchanged; }
};

struct RuleSet {
    std::vector<PriorityRule> rules;
    // Task Priority Memory's "Continuously re-apply" option: when off, a rule
    // is applied once to each new process and then left alone.
    bool reapplyContinuously = false;
};

// Names as Task Priority Memory stored them ("BelowNormal", "RealTime").
const wchar_t* priorityName(Priority priority);
// Names for the UI ("Below normal").
const wchar_t* priorityLabel(Priority priority);
// Case-insensitive; also accepts the UI labels and "Realtime".
bool parsePriority(std::wstring_view text, Priority& out);
// Win32 *_PRIORITY_CLASS value; 0 for Unchanged.
unsigned long priorityClass(Priority priority);

// "C:\\Games\\Foo.EXE " -> "Foo". Empty when nothing usable is left.
std::wstring normalizeRuleName(std::wstring_view input);
bool sameRuleName(std::wstring_view a, std::wstring_view b);

// "All CPUs", "CPU 0-3, 6" or "(none)", like AffinityText.Describe.
std::wstring describeAffinity(std::uint64_t mask, unsigned cpuCount);
std::uint64_t fullMask(unsigned cpuCount);

// Rule file (JSON). parseRules also reads Task Priority Memory's rules.json.
bool parseRules(std::string_view utf8, RuleSet& out);
// Reads ReapplyContinuously from Task Priority Memory's settings.json.
bool parseLegacySettings(std::string_view utf8, bool& reapplyContinuously);
std::string serializeRules(const RuleSet& rules);

const PriorityRule* findRule(const RuleSet& rules, std::wstring_view name);
// Insert, or replace the rule with the same name. Returns false for an invalid rule.
bool upsertRule(RuleSet& rules, PriorityRule rule);
bool removeRule(RuleSet& rules, std::wstring_view name);
// A rule must name a program and change something.
bool validRule(const PriorityRule& rule);

std::string toUtf8(std::wstring_view text);
std::wstring fromUtf8(std::string_view text);

}  // namespace pm
