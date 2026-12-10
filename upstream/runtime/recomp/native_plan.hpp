#pragma once

#include "ps2/os.hpp"

#include <cstdint>
#include <cctype>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace recomp {

// Native integration names guest instructions and ABI values. It never names
// generated labels, C++ statements, unit numbers or dispatch-entry ordinals.
enum class NativeEvent { Before, After, Load, Replace };
enum class NativeResult { Continue, ReturnTrue, ReturnFalse, Return, GuestReturn, Jump, JumpTrue, JumpFalse, CallTrue, Word, Value };
enum class NativeValue { Cpu, Pc, SourceRam, WritableSourceRam, Word, Doubleword, Constant, Loaded, Symbol, GuestCall };
struct NativeArgument {
    NativeValue kind;
    std::uint32_t value{};
    std::string symbol{};
    std::uint32_t resume{};
};
struct NativeCall {
    NativeEvent event;
    std::uint32_t word;
    std::string header, callee;
    NativeResult result;
    std::vector<NativeArgument> arguments;
    std::uint32_t result_register{};
    std::uint32_t target{};
    std::uint32_t resume{};
    std::uint32_t condition_register = 32;
    std::uint32_t condition_value{};
    std::uint32_t budget{};
};
struct NativeRange {
    std::uint32_t end;
    bool trap;
};
struct NativePlan {
    std::map<std::uint32_t, std::vector<NativeCall>> calls;
    std::map<std::uint32_t, NativeRange> ranges;

    const NativeRange *range_at(std::uint32_t pc) const {
        auto range = ranges.upper_bound(pc);
        if (range == ranges.begin()) return nullptr;
        --range;
        return pc < range->second.end ? &range->second : nullptr;
    }
};

inline NativePlan read_native_plan(const std::string &path) {
    std::ifstream input(ps2::os::path(path));
    std::string row;
    if (!input || !std::getline(input, row) || row != "at1-native-plan-v1")
        throw std::runtime_error("invalid native plan version");
    NativePlan plan;
    auto number = [](const std::string &value, int base) {
        if (value.empty() || value.size() > 8 || value.find_first_not_of(
                base == 16 ? "0123456789abcdefABCDEF" : "0123456789") != std::string::npos)
            throw std::runtime_error("invalid native plan number");
        return static_cast<std::uint32_t>(std::stoul(value, nullptr, base));
    };
    auto symbol = [](const std::string &value) {
        std::size_t first = 0;
        while (first < value.size()) {
            const auto end = value.find("::", first);
            const auto part = value.substr(first, end - first);
            if (part.empty() || !(std::isalpha(static_cast<unsigned char>(part[0])) || part[0] == '_') ||
                    part.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string::npos)
                return false;
            if (end == std::string::npos) return true;
            first = end + 2;
        }
        return false;
    };
    while (std::getline(input, row)) {
        std::istringstream fields(row);
        std::vector<std::string> values;
        for (std::string value; std::getline(fields, value, '\t');) values.push_back(value);
        if (values.size() == 4 && values[0] == "range") {
            const auto first = number(values[1], 16), end = number(values[2], 16);
            if ((first | end) & 3u || end <= first || (values[3] != "trap" && values[3] != "remove") ||
                    !plan.ranges.emplace(first, NativeRange{end, values[3] == "trap"}).second)
                throw std::runtime_error("invalid native plan range");
            continue;
        }
        if (values.size() < 6 || (values[0] != "before" && values[0] != "after" &&
                                values[0] != "load" && values[0] != "replace"))
            throw std::runtime_error("invalid native plan event");
        const auto pc = number(values[1], 16);
        NativeCall call{values[0] == "before" ? NativeEvent::Before :
                        values[0] == "after" ? NativeEvent::After :
                        values[0] == "load" ? NativeEvent::Load : NativeEvent::Replace,
                        number(values[2], 16), values[3], values[4], NativeResult::Continue, {}};
        if (pc & 3u || call.header.empty() || call.header.find("..") != std::string::npos ||
                call.header.front() == '/' || call.header.find_first_not_of(
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_/.") != std::string::npos ||
                call.callee.empty() || call.callee.find_first_not_of(
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_:().") != std::string::npos)
            throw std::runtime_error("invalid native plan binding");
        if (values[5] == "return_true") call.result = NativeResult::ReturnTrue;
        else if (values[5] == "return_false") call.result = NativeResult::ReturnFalse;
        else if (values[5] == "return") call.result = NativeResult::Return;
        else if (values[5] == "guest_return") call.result = NativeResult::GuestReturn;
        else if (values[5].starts_with("jump:") || values[5].starts_with("jump_true:") ||
                 values[5].starts_with("jump_false:") || values[5].starts_with("call_true:")) {
            const auto colon = values[5].find(':');
            const auto kind = values[5].substr(0, colon);
            const auto target = values[5].substr(colon + 1);
            const auto split = target.find(':');
            call.result = kind == "jump" ? NativeResult::Jump : kind == "jump_true" ? NativeResult::JumpTrue :
                kind == "jump_false" ? NativeResult::JumpFalse : NativeResult::CallTrue;
            call.target = number(target.substr(0, split), 16);
            if (call.target & 3u) throw std::runtime_error("unaligned native plan jump");
            if (call.result == NativeResult::CallTrue) {
                if (split == std::string::npos) throw std::runtime_error("native call requires a source resume");
                call.resume = number(target.substr(split + 1), 16);
                if (call.resume & 3u) throw std::runtime_error("unaligned native call resume");
            } else if (split != std::string::npos) throw std::runtime_error("invalid native jump target");
        }
        else if (values[5] == "value") call.result = NativeResult::Value;
        else if (values[5].starts_with("word:")) {
            call.result = NativeResult::Word;
            call.result_register = number(values[5].substr(5), 10);
            if (call.result_register >= 32) throw std::runtime_error("invalid native plan result register");
        }
        else if (values[5] != "continue") throw std::runtime_error("invalid native plan result");
        for (std::size_t n = 6; n < values.size(); ++n) {
            const auto &value = values[n];
            if (value == "cpu") call.arguments.push_back({NativeValue::Cpu});
            else if (value == "pc") call.arguments.push_back({NativeValue::Pc});
            else if (value == "source_ram") call.arguments.push_back({NativeValue::SourceRam});
            else if (value == "writable_source_ram") call.arguments.push_back({NativeValue::WritableSourceRam});
            else if (value == "loaded") call.arguments.push_back({NativeValue::Loaded});
            else if (value.starts_with("budget:")) {
                if (call.budget) throw std::runtime_error("duplicate native budget");
                call.budget = number(value.substr(7), 10);
                if (!call.budget || call.budget > 0x7fffffffu) throw std::runtime_error("invalid native budget");
            }
            else if (value.starts_with("when:")) {
                const auto split = value.find(':', 5);
                if (call.condition_register != 32 || split == std::string::npos)
                    throw std::runtime_error("invalid native predicate");
                call.condition_register = number(value.substr(5, split - 5), 10);
                call.condition_value = number(value.substr(split + 1), 16);
                if (call.condition_register >= 32) throw std::runtime_error("invalid native predicate register");
            }
            else if (value.starts_with("call:")) {
                const auto split = value.find(':', 5);
                if (split == std::string::npos) throw std::runtime_error("native callable requires a source resume");
                const auto target = number(value.substr(5, split - 5), 16), resume = number(value.substr(split + 1), 16);
                if ((target | resume) & 3u) throw std::runtime_error("unaligned native callable");
                call.arguments.push_back({NativeValue::GuestCall, target, {}, resume});
            }
            else if (value.starts_with("symbol:")) {
                const auto name = value.substr(7);
                if (!symbol(name)) throw std::runtime_error("invalid native plan symbol");
                call.arguments.push_back({NativeValue::Symbol, 0, name});
            }
            else {
                const auto colon = value.find(':');
                if (colon == std::string::npos) throw std::runtime_error("invalid native plan argument");
                const auto kind = value.substr(0, colon);
                const auto value_number = number(value.substr(colon + 1), kind == "constant" ? 16 : 10);
                if (kind == "constant") call.arguments.push_back({NativeValue::Constant, value_number});
                else if ((kind == "word" || kind == "doubleword") && value_number < 32)
                    call.arguments.push_back({kind == "word" ? NativeValue::Word : NativeValue::Doubleword, value_number});
                else throw std::runtime_error("invalid native plan argument kind/register");
            }
        }
        plan.calls[pc].push_back(std::move(call));
    }
    if (!input.eof()) throw std::runtime_error("cannot read native plan");
    std::uint32_t end = 0;
    for (const auto &[first, range] : plan.ranges) {
        if (first < end) throw std::runtime_error("overlapping native plan ranges");
        end = range.end;
    }
    return plan;
}

}
