#include "rules.hpp"
#include <algorithm>
#include <cwctype>
#include <string>

namespace pm {
namespace {

struct PriorityInfo { Priority value; const wchar_t* name; const wchar_t* label; unsigned long cls; };
// Win32 priority class values (kept literal so this file stays portable).
constexpr PriorityInfo kPriorities[] = {
    {Priority::Idle,        L"Idle",        L"Idle",         0x00000040ul},
    {Priority::BelowNormal, L"BelowNormal", L"Below normal", 0x00004000ul},
    {Priority::Normal,      L"Normal",      L"Normal",       0x00000020ul},
    {Priority::AboveNormal, L"AboveNormal", L"Above normal", 0x00008000ul},
    {Priority::High,        L"High",        L"High",         0x00000080ul},
    {Priority::RealTime,    L"RealTime",    L"Realtime",     0x00000100ul},
};

bool equalNoCase(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::towlower(a[i]) != std::towlower(b[i])) return false;
    return true;
}

// ------------------------------------------------------------------ JSON
// Just enough JSON for rules.json/settings.json as DataContractJsonSerializer
// writes them: objects, arrays, strings with escapes, numbers, bools, null.
struct Value {
    enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
    bool boolean = false;
    long double number = 0;
    bool integral = false;
    long long integer = 0;
    std::wstring text;
    std::vector<Value> items;
    std::vector<std::pair<std::wstring, Value>> members;
    const Value* get(std::wstring_view key) const {
        for (const auto& member : members) if (member.first == key) return &member.second;
        return nullptr;
    }
};

class Parser {
public:
    explicit Parser(std::string_view text) : s_(text) {
        if (s_.size() >= 3 && static_cast<unsigned char>(s_[0]) == 0xEF &&
            static_cast<unsigned char>(s_[1]) == 0xBB && static_cast<unsigned char>(s_[2]) == 0xBF) pos_ = 3;
    }
    bool parse(Value& out) {
        if (!value(out, 0)) return false;
        skip();
        return pos_ == s_.size();
    }
private:
    std::string_view s_;
    std::size_t pos_ = 0;
    void skip() { while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) ++pos_; }
    bool literal(const char* word) {
        const std::string_view w(word);
        if (s_.substr(pos_, w.size()) != w) return false;
        pos_ += w.size();
        return true;
    }
    bool value(Value& out, int depth) {
        if (depth > 32) return false;
        skip();
        if (pos_ >= s_.size()) return false;
        const char c = s_[pos_];
        if (c == '{') return object(out, depth);
        if (c == '[') return array(out, depth);
        if (c == '"') { out.kind = Value::String; return string(out.text); }
        if (c == 't') { out.kind = Value::Bool; out.boolean = true; return literal("true"); }
        if (c == 'f') { out.kind = Value::Bool; out.boolean = false; return literal("false"); }
        if (c == 'n') { out.kind = Value::Null; return literal("null"); }
        return number(out);
    }
    bool object(Value& out, int depth) {
        out.kind = Value::Object;
        ++pos_;
        skip();
        if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
        for (;;) {
            skip();
            std::wstring key;
            if (pos_ >= s_.size() || s_[pos_] != '"' || !string(key)) return false;
            skip();
            if (pos_ >= s_.size() || s_[pos_] != ':') return false;
            ++pos_;
            Value item;
            if (!value(item, depth + 1)) return false;
            out.members.emplace_back(std::move(key), std::move(item));
            skip();
            if (pos_ >= s_.size()) return false;
            if (s_[pos_] == ',') { ++pos_; continue; }
            if (s_[pos_] == '}') { ++pos_; return true; }
            return false;
        }
    }
    bool array(Value& out, int depth) {
        out.kind = Value::Array;
        ++pos_;
        skip();
        if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
        for (;;) {
            Value item;
            if (!value(item, depth + 1)) return false;
            out.items.push_back(std::move(item));
            skip();
            if (pos_ >= s_.size()) return false;
            if (s_[pos_] == ',') { ++pos_; continue; }
            if (s_[pos_] == ']') { ++pos_; return true; }
            return false;
        }
    }
    static int hexDigit(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }
    bool hex4(unsigned& out) {
        if (pos_ + 4 > s_.size()) return false;
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const int d = hexDigit(s_[pos_++]);
            if (d < 0) return false;
            out = out * 16 + static_cast<unsigned>(d);
        }
        return true;
    }
    bool string(std::wstring& out) {
        ++pos_;  // opening quote
        std::string raw;
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') { out = fromUtf8(raw); return true; }
            if (static_cast<unsigned char>(c) < 0x20) return false;
            if (c != '\\') { raw.push_back(c); continue; }
            if (pos_ >= s_.size()) return false;
            const char e = s_[pos_++];
            switch (e) {
            case '"': raw.push_back('"'); break;
            case '\\': raw.push_back('\\'); break;
            case '/': raw.push_back('/'); break;
            case 'b': raw.push_back('\b'); break;
            case 'f': raw.push_back('\f'); break;
            case 'n': raw.push_back('\n'); break;
            case 'r': raw.push_back('\r'); break;
            case 't': raw.push_back('\t'); break;
            case 'u': {
                unsigned code = 0;
                if (!hex4(code)) return false;
                if (code >= 0xD800 && code <= 0xDBFF) {
                    unsigned low = 0;
                    if (pos_ + 2 > s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u') return false;
                    pos_ += 2;
                    if (!hex4(low) || low < 0xDC00 || low > 0xDFFF) return false;
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                } else if (code >= 0xDC00 && code <= 0xDFFF) return false;
                std::wstring one;
                if (sizeof(wchar_t) == 2 && code >= 0x10000) {
                    one.push_back(static_cast<wchar_t>(0xD800 + ((code - 0x10000) >> 10)));
                    one.push_back(static_cast<wchar_t>(0xDC00 + ((code - 0x10000) & 0x3FF)));
                } else one.push_back(static_cast<wchar_t>(code));
                raw += toUtf8(one);
                break;
            }
            default: return false;
            }
        }
        return false;
    }
    bool number(Value& out) {
        const std::size_t start = pos_;
        if (pos_ < s_.size() && s_[pos_] == '-') ++pos_;
        bool digits = false, fraction = false;
        while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') { ++pos_; digits = true; }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            fraction = true; ++pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            fraction = true; ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (!digits) return false;
        const std::string text(s_.substr(start, pos_ - start));
        out.kind = Value::Number;
        if (!fraction) {
            // Exact 64-bit parse: affinity masks use every bit, and -1 means all 64 CPUs.
            bool negative = text[0] == '-';
            unsigned long long magnitude = 0;
            for (std::size_t i = negative ? 1 : 0; i < text.size(); ++i) {
                const unsigned d = static_cast<unsigned>(text[i] - '0');
                if (magnitude > (~0ull - d) / 10) return false;
                magnitude = magnitude * 10 + d;
            }
            if (negative) {
                if (magnitude > (1ull << 63)) return false;
                out.integer = magnitude == (1ull << 63) ? static_cast<long long>(0x8000000000000000ull)
                                                       : -static_cast<long long>(magnitude);
            } else {
                if (magnitude > static_cast<unsigned long long>(0x7fffffffffffffffll)) return false;
                out.integer = static_cast<long long>(magnitude);
            }
            out.integral = true;
            out.number = static_cast<long double>(out.integer);
        } else {
            out.number = std::stold(text);
        }
        return true;
    }
};

void escape(std::string& out, std::wstring_view text) {
    const std::string utf8 = toUtf8(text);
    out.push_back('"');
    for (const char c : utf8) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                static const char digits[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(digits[(static_cast<unsigned char>(c) >> 4) & 15]);
                out.push_back(digits[static_cast<unsigned char>(c) & 15]);
            } else out.push_back(c);
        }
    }
    out.push_back('"');
}

}  // namespace

const wchar_t* priorityName(Priority priority) {
    for (const auto& p : kPriorities) if (p.value == priority) return p.name;
    return L"";
}
const wchar_t* priorityLabel(Priority priority) {
    for (const auto& p : kPriorities) if (p.value == priority) return p.label;
    return L"Leave unchanged";
}
bool parsePriority(std::wstring_view text, Priority& out) {
    for (const auto& p : kPriorities)
        if (equalNoCase(text, p.name) || equalNoCase(text, p.label)) { out = p.value; return true; }
    return false;
}
unsigned long priorityClass(Priority priority) {
    for (const auto& p : kPriorities) if (p.value == priority) return p.cls;
    return 0;
}

std::wstring normalizeRuleName(std::wstring_view input) {
    std::size_t begin = 0, end = input.size();
    while (begin < end && std::iswspace(input[begin])) ++begin;
    while (end > begin && std::iswspace(input[end - 1])) --end;
    std::wstring_view name = input.substr(begin, end - begin);
    if (name.size() >= 2 && name.front() == L'"' && name.back() == L'"') name = name.substr(1, name.size() - 2);
    const auto slash = name.find_last_of(L"\\/");
    if (slash != std::wstring_view::npos) name = name.substr(slash + 1);
    if (name.size() >= 4 && equalNoCase(name.substr(name.size() - 4), L".exe")) name.remove_suffix(4);
    while (!name.empty() && std::iswspace(name.back())) name.remove_suffix(1);
    return std::wstring(name);
}
bool sameRuleName(std::wstring_view a, std::wstring_view b) { return equalNoCase(a, b); }

std::uint64_t fullMask(unsigned cpuCount) {
    if (cpuCount == 0 || cpuCount >= 64) return ~0ull;
    return (1ull << cpuCount) - 1ull;
}

std::wstring describeAffinity(std::uint64_t mask, unsigned cpuCount) {
    if (cpuCount == 0) cpuCount = 64;
    if (cpuCount > 64) cpuCount = 64;
    const auto full = fullMask(cpuCount);
    if ((mask & full) == full) return L"All CPUs";
    std::vector<unsigned> cpus;
    for (unsigned i = 0; i < cpuCount; ++i) if (mask & (1ull << i)) cpus.push_back(i);
    if (cpus.empty()) return L"(none)";
    std::wstring out = L"CPU ";
    std::size_t i = 0;
    bool first = true;
    while (i < cpus.size()) {
        std::size_t j = i;
        while (j + 1 < cpus.size() && cpus[j + 1] == cpus[j] + 1) ++j;
        if (!first) out += L", ";
        first = false;
        out += std::to_wstring(cpus[i]);
        if (j > i) out += L"-" + std::to_wstring(cpus[j]);
        i = j + 1;
    }
    return out;
}

bool parseRules(std::string_view utf8, RuleSet& out) {
    Value root;
    if (!Parser(utf8).parse(root) || root.kind != Value::Object) return false;
    RuleSet result;
    if (const auto* reapply = root.get(L"ReapplyContinuously"))
        if (reapply->kind == Value::Bool) result.reapplyContinuously = reapply->boolean;
    if (const auto* rules = root.get(L"Rules")) {
        if (rules->kind != Value::Array && rules->kind != Value::Null) return false;
        for (const auto& item : rules->items) {
            if (item.kind != Value::Object) continue;
            PriorityRule rule;
            const auto* name = item.get(L"Name");
            if (!name || name->kind != Value::String) continue;
            rule.name = normalizeRuleName(name->text);
            if (const auto* priority = item.get(L"Priority"))
                if (priority->kind == Value::String && !priority->text.empty()) {
                    Priority parsed{};
                    if (parsePriority(priority->text, parsed)) rule.priority = parsed;
                }
            if (const auto* affinity = item.get(L"Affinity"))
                if (affinity->kind == Value::Number && affinity->integral && affinity->integer != 0) {
                    rule.hasAffinity = true;
                    rule.affinity = static_cast<std::uint64_t>(affinity->integer);
                }
            // A rule from a file that predates "Enabled" stays enabled.
            if (const auto* enabled = item.get(L"Enabled"))
                if (enabled->kind == Value::Bool) rule.enabled = enabled->boolean;
            if (validRule(rule) && !findRule(result, rule.name)) result.rules.push_back(std::move(rule));
        }
    }
    out = std::move(result);
    return true;
}

bool parseLegacySettings(std::string_view utf8, bool& reapplyContinuously) {
    Value root;
    if (!Parser(utf8).parse(root) || root.kind != Value::Object) return false;
    if (const auto* reapply = root.get(L"ReapplyContinuously"))
        if (reapply->kind == Value::Bool) reapplyContinuously = reapply->boolean;
    return true;
}

std::string serializeRules(const RuleSet& rules) {
    std::string out = "{\r\n  \"ReapplyContinuously\": ";
    out += rules.reapplyContinuously ? "true" : "false";
    out += ",\r\n  \"Rules\": [";
    bool first = true;
    for (const auto& rule : rules.rules) {
        out += first ? "\r\n    {" : ",\r\n    {";
        first = false;
        out += "\"Name\": ";
        escape(out, rule.name);
        if (rule.hasPriority()) {
            out += ", \"Priority\": ";
            escape(out, priorityName(rule.priority));
        }
        if (rule.hasAffinity) {
            out += ", \"Affinity\": ";
            out += std::to_string(static_cast<long long>(rule.affinity));
        }
        out += ", \"Enabled\": ";
        out += rule.enabled ? "true" : "false";
        out += "}";
    }
    out += first ? "]\r\n}\r\n" : "\r\n  ]\r\n}\r\n";
    return out;
}

const PriorityRule* findRule(const RuleSet& rules, std::wstring_view name) {
    for (const auto& rule : rules.rules) if (sameRuleName(rule.name, name)) return &rule;
    return nullptr;
}

bool validRule(const PriorityRule& rule) {
    if (rule.name.empty() || rule.name.size() > 260) return false;
    if (rule.hasAffinity && rule.affinity == 0) return false;
    return rule.hasPriority() || rule.hasAffinity;
}

bool upsertRule(RuleSet& rules, PriorityRule rule) {
    rule.name = normalizeRuleName(rule.name);
    if (!validRule(rule)) return false;
    removeRule(rules, rule.name);
    rules.rules.push_back(std::move(rule));
    return true;
}

bool removeRule(RuleSet& rules, std::wstring_view name) {
    const auto before = rules.rules.size();
    rules.rules.erase(std::remove_if(rules.rules.begin(), rules.rules.end(),
        [&](const PriorityRule& rule) { return sameRuleName(rule.name, name); }), rules.rules.end());
    return rules.rules.size() != before;
}

std::string toUtf8(std::wstring_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        unsigned long code = static_cast<unsigned long>(text[i]);
        if (sizeof(wchar_t) == 2 && code >= 0xD800 && code <= 0xDBFF && i + 1 < text.size()) {
            const unsigned long low = static_cast<unsigned long>(text[i + 1]);
            if (low >= 0xDC00 && low <= 0xDFFF) { code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00); ++i; }
        }
        if ((code >= 0xD800 && code <= 0xDFFF) || code > 0x10FFFF) code = 0xFFFD;
        if (code < 0x80) out.push_back(static_cast<char>(code));
        else if (code < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else if (code < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (code >> 18)));
            out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
    }
    return out;
}

std::wstring fromUtf8(std::string_view text) {
    std::wstring out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        unsigned long code = 0xFFFD;
        std::size_t extra = 0;
        if (c < 0x80) { code = c; }
        else if ((c & 0xE0) == 0xC0) { code = c & 0x1F; extra = 1; }
        else if ((c & 0xF0) == 0xE0) { code = c & 0x0F; extra = 2; }
        else if ((c & 0xF8) == 0xF0) { code = c & 0x07; extra = 3; }
        else { out.push_back(static_cast<wchar_t>(0xFFFD)); ++i; continue; }
        if (extra && i + extra >= text.size()) { out.push_back(static_cast<wchar_t>(0xFFFD)); break; }
        bool ok = true;
        for (std::size_t k = 1; k <= extra; ++k) {
            const unsigned char cc = static_cast<unsigned char>(text[i + k]);
            if ((cc & 0xC0) != 0x80) { ok = false; break; }
            code = (code << 6) | (cc & 0x3F);
        }
        if (!ok) { out.push_back(static_cast<wchar_t>(0xFFFD)); ++i; continue; }
        i += extra + 1;
        if ((extra == 1 && code < 0x80) || (extra == 2 && code < 0x800) || (extra == 3 && code < 0x10000) ||
            code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) code = 0xFFFD;
        if (sizeof(wchar_t) == 2 && code >= 0x10000) {
            out.push_back(static_cast<wchar_t>(0xD800 + ((code - 0x10000) >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 + ((code - 0x10000) & 0x3FF)));
        } else out.push_back(static_cast<wchar_t>(code));
    }
    return out;
}

}  // namespace pm
