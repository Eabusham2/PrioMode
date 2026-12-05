// PrioMode copy of originals/MaxPrioGames/src/engine.hpp.
// Same Monitor API, plus saved per-program rules from Task Priority Memory.
#pragma once
#include "model.hpp"
#include "rules.hpp"
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace mpg {

// PrioMode: live state of each saved rule, keyed by lower-case rule name.
struct RuleStatus {
    unsigned running = 0;   // processes of this program
    unsigned applied = 0;   // of those, now at the rule's priority/affinity
    unsigned denied = 0;    // Windows refused a change
};
struct RuleSnapshot {
    std::map<std::wstring, RuleStatus> byRule;
    std::vector<std::uint32_t> gamePids;   // recognized games and added programs
    std::vector<std::uint32_t> rulePids;   // programs with an enabled saved rule
};

class Monitor {
public:
    explicit Monitor(std::function<void()> changed);
    ~Monitor();
    Monitor(const Monitor&) = delete;
    Monitor& operator=(const Monitor&) = delete;
    void start(const Settings& settings);
    void start(const Settings& settings, const pm::RuleSet& rules);
    void update(const Settings& settings);
    // PrioMode: replace the saved rules.
    void updateRules(const pm::RuleSet& rules);
    // PrioMode: apply every enabled rule to its running processes once more,
    // like Task Priority Memory's "Apply all now".
    void applyRulesNow();
    Snapshot snapshot() const;
    RuleSnapshot ruleSnapshot() const;
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace mpg
