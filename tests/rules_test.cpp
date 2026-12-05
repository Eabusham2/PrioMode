// Portable tests for saved priority rules (the Task Priority Memory port).
#include "rules.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
}

int main() {
    try {
        using namespace pm;

        // A rules.json exactly as Task Priority Memory's DataContractJsonSerializer wrote it.
        const std::string legacy =
            "{\"Rules\":[{\"Name\":\"chrome\",\"Priority\":\"BelowNormal\",\"Affinity\":15,\"Enabled\":true},"
            "{\"Name\":\"old\",\"Priority\":\"High\"},"
            "{\"Name\":\"every-cpu\",\"Affinity\":-1,\"Enabled\":false},"
            "{\"Name\":\"caf\\u00e9 \\ud83c\\udfae\",\"Priority\":\"RealTime\",\"Enabled\":true},"
            "{\"Name\":\"nothing\",\"Enabled\":true},"
            "{\"Name\":\"CHROME\",\"Priority\":\"Idle\"}]}";
        RuleSet rules;
        require(parseRules(legacy, rules), "legacy rules.json parses");
        require(rules.rules.size() == 4, "rules that change nothing and duplicate names are dropped");
        const auto* chrome = findRule(rules, L"Chrome");
        require(chrome && chrome->priority == Priority::BelowNormal && chrome->hasAffinity && chrome->affinity == 15 && chrome->enabled,
                "case-insensitive lookup and fields");
        const auto* old = findRule(rules, L"old");
        require(old && old->enabled && old->priority == Priority::High && !old->hasAffinity, "missing Enabled defaults to true");
        const auto* every = findRule(rules, L"every-cpu");
        require(every && every->hasAffinity && every->affinity == ~0ull && !every->enabled, "-1 means every CPU");
        const auto* unicode = findRule(rules, L"caf\u00e9 \U0001F3AE");
        require(unicode && unicode->priority == Priority::RealTime, "escaped Unicode and surrogate pairs");

        bool reapply = false;
        require(parseLegacySettings("{\"PollSeconds\":5,\"StartMinimized\":true,\"ReapplyContinuously\":true}", reapply) && reapply,
                "legacy settings.json ReapplyContinuously");

        rules.reapplyContinuously = true;
        RuleSet again;
        require(parseRules(serializeRules(rules), again), "serialized rules parse");
        require(again.reapplyContinuously && again.rules.size() == rules.rules.size(), "roundtrip size and option");
        for (std::size_t i = 0; i < rules.rules.size(); ++i) {
            const auto& a = rules.rules[i];
            const auto& b = again.rules[i];
            require(a.name == b.name && a.priority == b.priority && a.hasAffinity == b.hasAffinity &&
                    a.affinity == b.affinity && a.enabled == b.enabled, "roundtrip fields");
        }

        RuleSet empty;
        require(parseRules(serializeRules(empty), again) && again.rules.empty(), "empty set roundtrip");
        require(!parseRules("{\"Rules\":[", again), "malformed JSON rejected");
        require(!parseRules("[]", again), "non-object rejected");
        require(parseRules("\xEF\xBB\xBF{\"Rules\":null}", again) && again.rules.empty(), "BOM and null list");

        require(normalizeRuleName(L"  C:\\Games\\Foo Bar.EXE ") == L"Foo Bar", "path and .exe stripped");
        require(normalizeRuleName(L"\"javaw.exe\"") == L"javaw", "quotes stripped");
        require(normalizeRuleName(L"   ").empty(), "blank name");

        require(describeAffinity(0x4F, 8) == L"CPU 0-3, 6", "ranges");
        require(describeAffinity(0xFF, 8) == L"All CPUs", "full mask");
        require(describeAffinity(0, 8) == L"(none)", "empty mask");
        require(describeAffinity(~0ull, 64) == L"All CPUs", "64 CPUs");
        require(describeAffinity(1ull << 63, 64) == L"CPU 63", "top bit");

        Priority parsed{};
        require(parsePriority(L"realtime", parsed) && parsed == Priority::RealTime, "Realtime spelling");
        require(parsePriority(L"Below normal", parsed) && parsed == Priority::BelowNormal, "UI label");
        require(!parsePriority(L"Turbo", parsed), "unknown priority");
        require(priorityClass(Priority::High) == 0x80 && priorityClass(Priority::Unchanged) == 0, "priority classes");

        RuleSet edit;
        PriorityRule rule;
        rule.name = L"Game.exe";
        rule.priority = Priority::High;
        require(upsertRule(edit, rule) && edit.rules.size() == 1 && edit.rules[0].name == L"Game", "upsert normalizes name");
        rule.name = L"GAME";
        rule.priority = Priority::AboveNormal;
        require(upsertRule(edit, rule) && edit.rules.size() == 1 && edit.rules[0].priority == Priority::AboveNormal,
                "upsert replaces the same program");
        PriorityRule noop;
        noop.name = L"noop";
        require(!upsertRule(edit, noop), "a rule must change something");
        PriorityRule zeroMask;
        zeroMask.name = L"zero";
        zeroMask.hasAffinity = true;
        require(!upsertRule(edit, zeroMask), "an empty CPU mask is rejected");
        require(removeRule(edit, L"game") && edit.rules.empty(), "remove is case-insensitive");

        require(fromUtf8(toUtf8(L"a\u00e9\u4e2d\U0001F3AE")) == L"a\u00e9\u4e2d\U0001F3AE", "UTF-8 roundtrip");
        require(fromUtf8(std::string("\xC3", 1)) == L"\uFFFD", "truncated UTF-8");

        std::cout << "Rule file import, roundtrip, names, affinity text and priorities passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
