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
enum class NativeEvent { Before, After, Load };
enum class NativeResult { Continue, ReturnTrue, ReturnFalse, Return, Word, Value };
enum class NativeValue { Cpu, Pc, SourceRam, WritableSourceRam, Word, Doubleword, Constant, Loaded, Symbol };
struct NativeArgument {
    NativeValue kind;
    std::uint32_t value{};
    std::string symbol;
};
struct NativeCall {
    NativeEvent event;
    std::uint32_t word;
    std::string header, callee;
    NativeResult result;
    std::vector<NativeArgument> arguments;
    std::uint32_t result_register{};
};
using NativePlan = std::map<std::uint32_t, std::vector<NativeCall>>;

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
        if (values.size() < 6 || (values[0] != "before" && values[0] != "after" && values[0] != "load"))
            throw std::runtime_error("invalid native plan event");
        const auto pc = number(values[1], 16);
        NativeCall call{values[0] == "before" ? NativeEvent::Before :
                        values[0] == "after" ? NativeEvent::After : NativeEvent::Load,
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
        plan[pc].push_back(std::move(call));
    }
    if (!input.eof()) throw std::runtime_error("cannot read native plan");
    return plan;
}

}
