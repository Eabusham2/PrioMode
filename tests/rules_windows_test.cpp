// Saved priority rules on a real process, through the merged priority monitor.
//
// Covers Task Priority Memory's behavior inside MaxPrioGames' engine:
//   * a rule sets the priority and affinity of a matching new process;
//   * by default it is applied once, so a later manual change sticks;
//   * "apply all now" and "re-apply continuously" apply it again;
//   * a rule's values are not undone on quit (they are remembered settings);
//   * with a game target, game-owned values are still restored on quit.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine.hpp"
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
bool await(const std::function<bool()>& check, DWORD timeout = 10000) {
    const auto deadline = GetTickCount64() + timeout;
    do { if (check()) return true; Sleep(40); } while (GetTickCount64() < deadline);
    return check();
}
struct Child {
    HANDLE event = nullptr;
    PROCESS_INFORMATION process{};
    ~Child() {
        if (event) SetEvent(event);
        if (process.hProcess) {
            SetPriorityClass(process.hProcess, NORMAL_PRIORITY_CLASS);
            if (WaitForSingleObject(process.hProcess, 3000) == WAIT_TIMEOUT) TerminateProcess(process.hProcess, 8);
            CloseHandle(process.hProcess);
        }
        if (process.hThread) CloseHandle(process.hThread);
        if (event) CloseHandle(event);
    }
};
mpg::Settings quietSettings() {
    mpg::Settings settings;
    settings.intervalSeconds = 1;
    settings.detectInstalledGames = false;
    settings.includeGameServices = false;
    for (const auto& entry : mpg::catalog()) settings.disabledDefaults.push_back(entry.id);
    return settings;
}
DWORD_PTR affinity(HANDLE process) {
    DWORD_PTR current = 0, system = 0;
    return GetProcessAffinityMask(process, &current, &system) ? current : 0;
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 2;
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring directory = std::wstring(temp) + L"PrioMode.RulesTest." + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(directory.c_str(), nullptr);
    const std::wstring helper = directory + L"\\PrioRuleHelper.exe";
    int result = 1;
    try {
        require(CopyFileW(argv[1], helper.c_str(), FALSE) != FALSE, "copy helper");
        Child child;
        const auto eventName = L"Local\\PrioMode.RulesTest." + std::to_wstring(GetCurrentProcessId());
        child.event = CreateEventW(nullptr, TRUE, FALSE, eventName.c_str());
        require(child.event != nullptr, "stop event");
        std::wstring command = L"\"" + helper + L"\" \"" + eventName + L"\"";
        STARTUPINFOW startup{}; startup.cb = sizeof(startup);
        require(CreateProcessW(helper.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | NORMAL_PRIORITY_CLASS,
                               nullptr, nullptr, &startup, &child.process) != FALSE, "start helper");
        const HANDLE h = child.process.hProcess;
        DWORD_PTR initial = 0, allowed = 0;
        require(GetProcessAffinityMask(h, &initial, &allowed) != FALSE, "read affinity");
        const bool oneGroup = GetActiveProcessorGroupCount() == 1;
        const DWORD_PTR lowest = allowed & (~allowed + 1);

        pm::RuleSet rules;
        pm::PriorityRule rule;
        rule.name = L"PrioRuleHelper";
        rule.priority = pm::Priority::BelowNormal;
        rule.hasAffinity = oneGroup;
        rule.affinity = lowest;
        rules.rules.push_back(rule);

        auto ruled = [&] {
            return GetPriorityClass(h) == BELOW_NORMAL_PRIORITY_CLASS && (!oneGroup || affinity(h) == lowest);
        };
        {
            mpg::Monitor monitor([] {});
            monitor.start(quietSettings(), rules);
            require(await(ruled), "rule priority/affinity was not applied to a matching process");
            require(await([&] {
                const auto snap = monitor.ruleSnapshot();
                const auto found = snap.byRule.find(L"priorulehelper");
                return found != snap.byRule.end() && found->second.running == 1 && found->second.applied == 1 &&
                       std::count(snap.rulePids.begin(), snap.rulePids.end(), child.process.dwProcessId) == 1 &&
                       snap.gamePids.empty();
            }), "rule status must show one applied process and no game");

            // Applied once: a manual change afterwards is respected.
            require(SetPriorityClass(h, NORMAL_PRIORITY_CLASS) != FALSE, "manual change");
            Sleep(3500);
            require(GetPriorityClass(h) == NORMAL_PRIORITY_CLASS, "rule was re-applied without re-apply continuously");

            // "Apply all now" applies it once more.
            monitor.applyRulesNow();
            require(await(ruled), "apply all now did not re-apply the rule");

            // Re-apply continuously keeps enforcing it.
            rules.reapplyContinuously = true;
            monitor.updateRules(rules);
            require(SetPriorityClass(h, NORMAL_PRIORITY_CLASS) != FALSE, "manual change 2");
            require(await(ruled, 6000), "re-apply continuously did not enforce the rule");

            monitor.stop();
            require(ruled(), "a saved rule's values must stay after quit");
        }

        // Disabled rules do nothing.
        SetPriorityClass(h, NORMAL_PRIORITY_CLASS);
        if (oneGroup) SetProcessAffinityMask(h, initial);
        {
            auto disabled = rules;
            disabled.rules[0].enabled = false;
            mpg::Monitor monitor([] {});
            monitor.start(quietSettings(), disabled);
            Sleep(2500);
            require(GetPriorityClass(h) == NORMAL_PRIORITY_CLASS, "a disabled rule was applied");
            monitor.stop();
        }

        // Game + affinity-only rule: Realtime from the game, CPUs from the rule.
        // On quit the game's priority is restored; the rule's CPUs stay.
        if (oneGroup) {
            pm::RuleSet affinityOnly;
            pm::PriorityRule cpus;
            cpus.name = L"PrioRuleHelper.exe";
            cpus.hasAffinity = true;
            cpus.affinity = lowest;
            affinityOnly.rules.push_back(cpus);
            auto settings = quietSettings();
            settings.customPrograms.push_back({L"Rule helper game", helper});
            mpg::Monitor monitor([] {});
            monitor.start(settings, affinityOnly);
            require(await([&] { return GetPriorityClass(h) == REALTIME_PRIORITY_CLASS && affinity(h) == lowest; }),
                    "game + rule did not combine Realtime with the rule's CPUs");
            require(await([&] {
                const auto snap = monitor.ruleSnapshot();
                return std::count(snap.gamePids.begin(), snap.gamePids.end(), child.process.dwProcessId) == 1 &&
                       std::count(snap.rulePids.begin(), snap.rulePids.end(), child.process.dwProcessId) == 1;
            }), "process must be reported as both a game and a ruled program");
            monitor.stop();
            require(GetPriorityClass(h) == NORMAL_PRIORITY_CLASS, "game-owned Realtime was not restored on quit");
            require(affinity(h) == lowest, "rule-owned affinity must stay after quit");
        }

        std::cout << "Saved rules: apply, once-only, apply all now, re-apply continuously, disabled, no restore on quit, "
                  << "and game + rule combination passed (processor groups=" << GetActiveProcessorGroupCount() << ")\n";
        result = 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
    }
    for (int attempt = 0; attempt < 50 && !DeleteFileW(helper.c_str()); ++attempt) Sleep(100);
    RemoveDirectoryW(directory.c_str());
    return result;
}
