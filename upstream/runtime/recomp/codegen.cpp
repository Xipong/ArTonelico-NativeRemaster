#include "codegen.hpp"
#include "generated_output.hpp"

#include "ps2/os.hpp"
#include "ps2/vu_decode.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <iterator>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace recomp {

namespace {

namespace fs = std::filesystem;
using enum Op;

std::string hex(std::uint32_t v) { return std::format("0x{:08X}u", v); }
std::string label(std::uint32_t v) { return std::format("L_{:08X}", v); }
std::string w(std::uint32_t r) { return r ? std::format("c.r[{}].w[0]", r) : "0u"; }
std::string d(std::uint32_t r) { return r ? std::format("c.r[{}].d[0]", r) : "0ull"; }
std::string sd(std::uint32_t r) { return r ? std::format("c.r[{}].sd[0]", r) : "0ll"; }
std::string reg(std::uint32_t r) { return std::format("c.r[{}]", r); }
std::string f(std::uint32_t r) { return std::format("c.f[{}]", r); }
std::string vf(std::uint32_t r) { return std::format("c.vu0.vf[{}]", r); }
std::string vi(std::uint32_t r) { return std::format("c.vu0.vi[{}]", r); }

const NativeCall *event_at(const NativePlan &plan, std::uint32_t pc, NativeEvent event) {
    if (const auto calls = plan.calls.find(pc); calls != plan.calls.end())
        for (const auto &call : calls->second)
            if (call.event == event) return &call;
    return nullptr;
}

const NativeCall *replacement_at(const NativePlan &plan, std::uint32_t pc) {
    if (const auto call = event_at(plan, pc, NativeEvent::Replace)) return call;
    if (const auto range = plan.range_at(pc); range && range->owner) return &*range->owner;
    return nullptr;
}

// Integer helpers use the instruction mnemonic with its leading letter lowered.
std::string helper_name(Op op) {
    std::string result = name(op);
    result[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(result[0])));
    return result;
}

std::string offset(std::int32_t imm) {
    if (imm < 0) return std::format(" - {}u", -static_cast<std::int64_t>(imm));
    if (imm > 0) return std::format(" + {}u", imm);
    return "";
}

class Layout {
public:
    Layout(const Program &p, std::uint32_t bits) : bits_(bits) {
        origin_ = p.base & ~(size() - 1);
        count_ = ((p.end - origin_) + size() - 1) >> bits;
    }

    std::uint32_t size() const { return 1u << bits_; }
    std::uint32_t origin() const { return origin_; }
    std::uint32_t count() const { return count_; }
    std::uint32_t unit_of(std::uint32_t a) const { return (a - origin_) >> bits_; }
    std::uint32_t base_of(std::uint32_t u) const { return origin_ + (u << bits_); }

private:
    std::uint32_t bits_;
    std::uint32_t origin_{};
    std::uint32_t count_{};
};

struct UnitRow {
    std::uint32_t base;
    std::uint32_t size;
    std::string function;
    std::string table;
};

constexpr unsigned kMaxNesting = 8;

class Generator {
public:
    Generator(const Translation &t, const CodegenOptions &options)
        : image_(*t.image), p_(*t.program), prefix_(t.prefix), options_(options),
          layout_(p_, options.unit_bits), ids_(layout_.count()), has_code_(layout_.count()) {}

    std::vector<UnitRow> run() {
        add_required_entries();
        assign_ids();
        std::vector<UnitRow> rows;
        for (std::uint32_t u = 0; u < layout_.count(); ++u)
            if (has_code_[u]) {
                write_unit(u);
                rows.push_back({layout_.base_of(u), layout_.size(), unit_name(u), table_name(u)});
            }
        if (unserved_ && !options_.quiet)
            std::fprintf(stderr, "eerecomp: note: %zu branch targets of %s had no label in their unit and leave through the dispatcher\n", unserved_,
                         prefix_.empty() ? "the program" : prefix_.c_str());
        return rows;
    }

    void write_fixture(std::ostream &out, const std::string &name, std::uint32_t first) {
        const auto rows = run();
        const auto &plan = *options_.fixture_plan;
        for (const auto &header : native_headers_) out << "#include \"" << header << "\"\n";
        out << "namespace " << plan.name << " { namespace group_" << name << " {\nusing namespace ps2;\n";
        for (const auto &row : rows)
            out << "void " << row.function << "(Cpu &, std::uint32_t, std::uint32_t);\n";
        // Function pointer names suppress ADL into the unbounded game dispatcher.
        out << "void route(Cpu &, std::uint32_t, std::uint32_t);\n"
               "constexpr auto dispatch = &route;\n"
               "constexpr auto call = +[](Cpu &c, std::uint32_t pc, std::uint32_t depth) {\n"
               "    c.pc = pc; if (depth <= kMaxDepth) route(c, 0, depth);\n};\n"
            << fixture_units_.str()
            << "void route(Cpu &c, std::uint32_t, std::uint32_t depth) {\n"
               "    if (!(c.pc & 3u)) switch (c.pc >> " << options_.unit_bits << ") {\n";
        for (const auto &row : rows)
            out << std::format("    case {}: if (auto entry = {}[(c.pc - {}) >> 2]) "
                               "[[clang::musttail]] return {}(c, entry, depth); break;\n",
                               row.base >> options_.unit_bits, row.table, hex(row.base), row.function);
        out << "    }\n    ::" << plan.boundary << "(c, c.pc, depth);\n}\n}\n"
            << "void " << name << "(ps2::Cpu &c, std::uint32_t pc = 0, std::uint32_t depth = 0) {\n"
            << "    c.pc = pc ? pc : " << hex(first) << "; group_" << name << "::route(c, 0, depth);\n}\n}\n";
    }

private:
    std::string unit_name(std::uint32_t u) const { return std::format("{}unit_{:04X}", prefix_, u); }
    std::string table_name(std::uint32_t u) const { return std::format("{}entries_{:04X}", prefix_, u); }
    std::string address(const Insn &i) const { return "(" + w(i.rs()) + offset(i.simm()) + ")"; }

    std::string uimm(const Insn &i) const {
        return std::format("{}ull", i.uimm());
    }

    Insn at(std::uint32_t a) const { return decode(*image_.word(a), a); }

    // The instruction at a that is executed there even if analysis never walked it: a branch in a delay slot sends
    // the fetch to the target of the branch before it, which can be the first instruction of unwalked code.
    Insn fetch(std::uint32_t a) const {
        if (p_.is_code(a)) return at(a);
        if (options_.fixture_plan) return Insn{a, 0, Invalid};
        if ((a & 3u) == 0 && a >= p_.base && a < p_.end)
            if (const auto word = image_.word(a)) return decode(*word, a);
        return Insn{a, 0, Invalid};
    }

    void add_entry(std::uint32_t pc) {
        if (p_.is_code(pc)) ids_[layout_.unit_of(pc)].try_emplace(pc, 0);
    }

    void add_required_entries() {
        for (std::uint32_t a = p_.base; a < p_.end; a += 4) {
            if (!p_.is_code(a)) continue;
            const auto unit = layout_.unit_of(a);
            has_code_[unit] = true;
            const Insn i = at(a);
            const Flow fl = flow(i.op);
            if (fl == Flow::Branch || fl == Flow::BranchLikely || fl == Flow::Jump || i.op == Jal) {
                const std::uint32_t t = i.branch_target_of();
                if (layout_.unit_of(t) != unit) add_entry(t);
            }
            const std::uint32_t next = a + 4;
            if (layout_.unit_of(next) != unit) add_entry(next);
            if (has_delay_slot(i.op) && layout_.unit_of(a + 8) != unit) add_entry(a + 8);
            if (has_delay_slot(i.op) && p_.is_code(a + 4) && complex_slot(at(a + 4))) {
                reach_of(i);
                for (const std::uint32_t t : reached_)
                    if (layout_.unit_of(t) != unit) add_entry(t);
                for (const std::uint32_t t : called_)
                    add_entry(t);
                for (const std::uint32_t t : resumes_)
                    add_entry(t);
            }
        }
    }

    void assign_ids() {
        for (auto pc : p_.entries) add_entry(pc);
        for (auto &unit : ids_) {
            std::uint16_t next = 0;
            for (auto &[pc, id] : unit) id = ++next;
        }
    }

    std::uint16_t id_of(std::uint32_t a) const {
        const auto &unit = ids_[layout_.unit_of(a)];
        const auto it = unit.find(a);
        if (it == unit.end()) throw std::runtime_error(std::format("no entry for {:08X}", a));
        return it->second;
    }

    bool in_unit(std::uint32_t a) const { return a >= base_ && a < base_ + layout_.size(); }

    const NativeRange *native_range(std::uint32_t pc) const {
        return prefix_.empty() ? options_.native_plan.range_at(pc) : nullptr;
    }

    const NativeCall *replacement(std::uint32_t pc) const {
        return prefix_.empty() ? replacement_at(options_.native_plan, pc) : nullptr;
    }

    bool live_entry(std::uint32_t pc) const {
        const auto range = native_range(pc);
        return !range || range->trap || replacement(pc);
    }

    void write_unit(std::uint32_t u) {
        base_ = layout_.base_of(u);
        labels_.clear();
        for (const auto &[a, id] : ids_[u]) labels_.insert(a);
        const std::uint32_t end = base_ + layout_.size();
        for (std::uint32_t a = base_; a < end; a += 4) {
            if (!p_.is_code(a)) continue;
            const Insn i = at(a);
            const Flow fl = flow(i.op);
            if (fl == Flow::Branch || fl == Flow::BranchLikely || fl == Flow::Jump) {
                const std::uint32_t t = i.branch_target_of();
                if (in_unit(t) && p_.is_code(t)) labels_.insert(t);
            }
            if (has_delay_slot(i.op) && p_.is_code(a + 4) && complex_slot(at(a + 4))) {
                reach_of(i);
                for (const std::uint32_t t : reached_)
                    if (in_unit(t) && p_.is_code(t)) labels_.insert(t);
            }
            if (has_delay_slot(i.op) && labels_.count(a + 4) && in_unit(a + 8)) labels_.insert(a + 8);
        }
        if (prefix_.empty()) for (const auto &[pc, calls] : options_.native_plan.calls) {
            for (const auto &call : calls) {
                if (call.event == NativeEvent::Replace && in_unit(pc)) labels_.insert(pc);
                const auto target = call.result == NativeResult::CallTrue ? call.resume : call.target;
                if (target && in_unit(target)) labels_.insert(target);
                for (auto target : call.targets) if (in_unit(target)) labels_.insert(target);
            }
        }
        if (prefix_.empty()) for (const auto &[pc, range] : options_.native_plan.ranges) {
            if (!range.owner) continue;
            if (in_unit(pc)) labels_.insert(pc);
            if (range.owner->target && in_unit(range.owner->target)) labels_.insert(range.owner->target);
            for (auto target : range.owner->targets) if (in_unit(target)) labels_.insert(target);
        }
        label_after_slots();

        out_.str({});
        if (!options_.fixture_plan) native_headers_.clear();
        if (prefix_.empty()) for (const auto &[pc, includes] : options_.native_plan.includes)
            if (in_unit(pc)) for (const auto &[word, header] : includes) native_headers_.insert(header);
        native_traps_ = false;
        if (!options_.fixture_plan) out_ << "#include \"units.hpp\"\n\nnamespace gen {\n\nusing namespace ps2;\n\n";
        if (options_.fixture_plan) {
            out_ << "constexpr auto " << table_name(u) << " = [] { std::array<std::uint16_t, "
                 << layout_.size() / 4 << "> ids{};\n";
            for (const auto &[a, id] : ids_[u])
                if (live_entry(a)) out_ << "    ids[" << ((a - base_) >> 2) << "] = " << id << ";\n";
            out_ << "    return ids; }();\n";
        } else {
            out_ << "const std::uint16_t " << table_name(u) << "[" << (layout_.size() / 4) << "] = {";
            // Ordered entries need explicit holes only up to the last live
            // slot. C++ zero-initializes the remaining fixed-size array.
            std::size_t next = 0;
            const auto emit = [&](std::uint16_t id) {
                out_ << (next++ % 32 ? " " : "\n    ") << id << ",";
            };
            for (const auto &[a, id] : ids_[u]) {
                if (!live_entry(a)) continue;
                while (next < ((a - base_) >> 2)) emit(0);
                emit(id);
            }
            out_ << "\n};\n\n";
        }
        out_ << "void " << unit_name(u) << "(Cpu &c, std::uint32_t entry, std::uint32_t depth) {\n";
        out_ << "dispatch_entry:\n    switch (entry) {\n";
        for (const auto &[a, id] : ids_[u])
            if (live_entry(a)) out_ << "    case " << id << "u: goto " << label(a) << ";\n";
        if (options_.fixture_plan) out_ << "    default: throw std::runtime_error(\"invalid bounded entry\");\n    }\n";
        else out_ << "    default: bad_entry(c, " << hex(base_) << "); return;\n    }\n";

        pending_ = 0;
        bool falls = false, skip = false;
        for (std::uint32_t a = base_; a < end; a += 4) {
            if (!p_.is_code(a)) {
                if (falls) exit_to(a);
                falls = skip = false;
                continue;
            }
            const bool labelled = labels_.count(a) != 0;
            if (skip && !labelled) {
                skip = false;
                continue;
            }
            skip = false;
            const auto range = native_range(a);
            const auto replace = replacement(a);
            if (range && !range->trap && !replace) {
                if (falls) throw std::runtime_error("fallthrough into removed native range: " + hex(a));
                continue;
            }
            if (labelled) {
                flush();
                out_ << label(a) << ":\n";
            }
            if (range) {
                if (range->owner && !labelled && !falls) {
                    if (options_.native_plan.calls.count(a))
                        throw std::runtime_error("native event is not an entry of its range owner: " + hex(a));
                    continue;
                }
                if (replace) {
                    if (!labelled) throw std::runtime_error("native replacement requires an original source label: " + hex(a));
                    native_events(a, NativeEvent::Before);
                    native_events(a, NativeEvent::Replace);
                } else if (labelled || falls) {
                    native_traps_ = true;
                    line("throw std::runtime_error(\"Retired native continuation\");");
                }
                falls = false;
                continue;
            }
            native_events(a, NativeEvent::Before);
            if (options_.probes.count(a)) line(std::format("probe(c, {});", hex(a)));
            const Insn i = at(a);
            const Flow fl = flow(i.op);
            if (fl == Flow::None) {
                flags_dead_ = !(prefix_.empty() && options_.native_plan.calls.count(a)) && vu0_flags_unseen(i);
                simple(i);
                ++pending_;
                native_events(a, NativeEvent::After);
                flags_dead_ = false;
                falls = true;
            } else if (i.op == Eret) {
                flush();
                line("{ const std::uint32_t t = eret(c); c.pc = t; [[clang::musttail]] return dispatch(c, 0u, depth); }");
                falls = false;
            } else if (fl == Flow::Stop) {
                flush();
                line(std::format("stop(c, {}, \"{}\"); return;", hex(a), name(i.op)));
                falls = false;
            } else {
                const Insn ds = p_.is_code(a + 4) ? at(a + 4) : Insn{a + 4, 0, Invalid};
                control(i, ds);
                falls = !complex_slot(ds) && fl != Flow::Jump && fl != Flow::JumpRegister;
                skip = true;
                if (falls && (labels_.count(a + 4) || !in_unit(a + 4))) {
                    if (in_unit(a + 8) && p_.is_code(a + 8) && have_label(a + 8)) line("goto " + label(a + 8) + ";");
                    else if (in_unit(a + 8) && p_.is_code(a + 8)) leave_by_dispatch(a + 8);
                    else exit_to(a + 8);
                    falls = false;
                }
            }
        }
        if (falls) exit_to(end);
        if (options_.fixture_plan) {
            fixture_units_ << out_.str() << "}\n\n";
            return;
        }
        out_ << "}\n\n}\n";
        std::string includes = native_traps_ ? "#include <stdexcept>\n" : "";
        for (const auto &header : native_headers_) includes += "#include \"" + header + "\"\n";
        write_generated(ps2::os::path(options_.output) / std::format("{}.cpp", unit_name(u)), includes + out_.str());
    }

    // Branches skip separately addressable delay slots. Each added label
    // follows the slot that required it, so one forward scan closes the chain.
    void label_after_slots() {
        const std::uint32_t end = base_ + layout_.size();
        for (std::uint32_t a = base_; a < end; a += 4) {
            if (!p_.is_code(a) || !p_.is_code(a + 4) || !labels_.count(a + 4) || labels_.count(a + 8) || !in_unit(a + 8) || !p_.is_code(a + 8)) continue;
            const Insn i = at(a);
            const Flow fl = flow(i.op);
            if (!has_delay_slot(i.op) || fl == Flow::Jump || fl == Flow::JumpRegister || complex_slot(at(a + 4))) continue;
            labels_.insert(a + 8);
        }
    }

    void line(const std::string &text) {
        if (collecting_) return;
        if (capture_) *capture_ += text + " ";
        else out_ << "    " << text << "\n";
    }

    std::string native_expression(std::uint32_t pc, const NativeCall &call, const std::string &loaded = {},
                                  const std::string &continuation = {}) {
        if (call.callee.empty()) return {};
        native_headers_.insert(call.header);
        std::string expression = call.callee + "(";
        for (std::size_t n = 0; n < call.arguments.size(); ++n) {
            if (n) expression += ", ";
            const auto &argument = call.arguments[n];
            switch (argument.kind) {
            case NativeValue::Cpu: expression += "c"; break;
            case NativeValue::Pc: expression += hex(pc); break;
            case NativeValue::Depth: expression += "depth"; break;
            case NativeValue::SourceRam:
            case NativeValue::WritableSourceRam:
                native_headers_.insert("at1_guest_source_ram.hpp");
                expression += argument.kind == NativeValue::SourceRam ?
                    "ps2::guest_source_ram()" : "ps2::writable_guest_source_ram()";
                break;
            case NativeValue::Word: expression += w(argument.value); break;
            case NativeValue::FloatWord: expression += f(argument.value); break;
            case NativeValue::Doubleword: expression += d(argument.value); break;
            case NativeValue::Constant: expression += hex(argument.value); break;
            case NativeValue::Loaded: expression += loaded; break;
            case NativeValue::Symbol: expression += argument.symbol; break;
            case NativeValue::GuestCall: {
                if (!live_entry(argument.value) || !live_entry(argument.resume))
                    throw std::runtime_error("native callable uses a retired entry");
                if (!options_.fixture_plan || p_.is_code(argument.resume)) (void)id_of(argument.resume);
                expression += "[&]() { c.r[31].sd[0] = static_cast<std::int32_t>(" + hex(argument.resume) +
                    "); " + guest_call(argument.value, argument.resume) + " }";
                break;
            }
            }
        }
        if (!continuation.empty()) {
            if (!call.arguments.empty()) expression += ", ";
            expression += "[&]() { " + continuation + " }";
        }
        return expression + ")";
    }

    std::string native_load(const Insn &i, const std::string &loaded) {
        if (prefix_.empty())
            if (const auto event = options_.native_plan.calls.find(i.pc); event != options_.native_plan.calls.end())
                for (const auto &call : event->second)
                    if (call.event == NativeEvent::Load) return native_expression(i.pc, call, loaded);
        return loaded;
    }

    void native_events(std::uint32_t pc, NativeEvent kind) {
        if (!prefix_.empty()) return;
        const auto emit = [&](const NativeCall &call) {
            const auto expression = native_expression(pc, call);
            if (call.result != NativeResult::Continue && call.result != NativeResult::Word &&
                call.result != NativeResult::FloatWord) flush();
            if (call.condition_register < 32)
                line("if (" + w(call.condition_register) + " == " + hex(call.condition_value) + ") {");
            if (call.budget) line("c.budget -= " + std::to_string(call.budget) + ";");
            switch (call.result) {
            case NativeResult::Continue: if (!expression.empty()) line(expression + ";"); break;
            case NativeResult::ReturnTrue: line("if (" + expression + ") return;"); break;
            case NativeResult::ReturnFalse: line("if (!" + expression + ") return;"); break;
            case NativeResult::Return: line(expression + "; return;"); break;
            case NativeResult::GuestReturn:
                line(expression + "; c.pc = c.r[31].w[0]; return;");
                break;
            case NativeResult::Alias:
                if (!in_unit(call.target)) throw std::runtime_error("native alias crosses a unit");
                line(p_.is_code(call.target) ? "goto " + label(call.target) + ";" : unserved(call.target));
                break;
            case NativeResult::Jump:
                if (call.target <= pc && (!options_.fixture_plan || p_.is_code(call.target))) (void)id_of(call.target);
                line((expression.empty() ? "" : expression + "; ") + jump(call.target, pc));
                break;
            case NativeResult::JumpTrue:
            case NativeResult::JumpFalse:
                if (call.target <= pc && (!options_.fixture_plan || p_.is_code(call.target))) (void)id_of(call.target);
                line("if (" + std::string(call.result == NativeResult::JumpFalse ? "!" : "") + expression + ") { " +
                     jump(call.target, pc) + " }");
                break;
            case NativeResult::CallTrue:
                if (!options_.fixture_plan || p_.is_code(call.resume)) (void)id_of(call.resume);
                line("if (" + expression + ") { c.r[31].sd[0] = static_cast<std::int32_t>(" + hex(call.resume) + "); " +
                     call_to(call.target, call.resume) + " " + jump(call.resume, pc) + " }");
                break;
            case NativeResult::Select:
                native_traps_ = true;
                line("switch (" + expression + ") {");
                line("case 0u: return;");
                for (auto target : call.targets) {
                    if (target <= pc && (!options_.fixture_plan || p_.is_code(target))) (void)id_of(target);
                    line("case " + hex(target) + ": " + jump(target, pc));
                }
                line("default: throw std::runtime_error(\"Invalid native continuation\"); }");
                break;
            case NativeResult::FloatWord:
                line(f(call.result_register) + " = " + expression + ";");
                break;
            case NativeResult::Word:
                if (call.result_register) set_w(call.result_register, expression);
                else line("(void)" + expression + ";");
                break;
            case NativeResult::Value: case NativeResult::NotValue:
                throw std::runtime_error("native value filter used as native event");
            }
            if (call.condition_register < 32) line("}");
        };
        if (const auto event = options_.native_plan.calls.find(pc); event != options_.native_plan.calls.end())
            for (const auto &call : event->second) if (call.event == kind) emit(call);
        if (kind == NativeEvent::Replace)
            if (const auto range = native_range(pc); range && range->owner) emit(*range->owner);
    }

    void flush() {
        if (pending_) line(std::format("c.budget -= {};", pending_));
        pending_ = 0;
    }

    void exit_to(std::uint32_t a) {
        flush();
        if (p_.is_code(a)) {
            line(std::format("[[clang::musttail]] return {}(c, {}u, depth);", unit_name(layout_.unit_of(a)), id_of(a)));
        } else {
            line(std::format("c.pc = {}; [[clang::musttail]] return dispatch(c, 0u, depth);", hex(a)));
        }
    }

    // The last line of defence against a goto to a label that the unit does not have, which the C++ compiler rejects and so
    // stops the build of the whole game (issue #55): code of this unit that no scan of write_unit labelled leaves through the
    // dispatcher, like any address the translation does not serve. Which one does shows in the note generate() prints.
    bool have_label(std::uint32_t a) const { return labels_.count(a) != 0 && live_entry(a); }

    std::string unserved(std::uint32_t t) {
        ++unserved_;
        return std::format("c.pc = {}; [[clang::musttail]] return dispatch(c, 0u, depth);", hex(t));
    }

    void leave_by_dispatch(std::uint32_t t) {
        flush();
        line(unserved(t));
    }

    std::string jump(std::uint32_t t, std::uint32_t from) {
        std::string check;
        if (t <= from) {
            const auto *scope = prefix_.empty() ? event_at(options_.native_plan, from, NativeEvent::Scope) : nullptr;
            const auto test = scope ? "!" + native_expression(from, *scope, {}, "return !preempt(c);") : "preempt(c)";
            check = std::format("if (c.budget < 0 && {}) {{ c.pc = {} | kUnwind; return; }} ", test, hex(t));
        }
        if (in_unit(t) && p_.is_code(t)) {
            if (have_label(t)) return check + "goto " + label(t) + ";";
            return check + unserved(t);
        }
        if (p_.is_code(t))
            return check + std::format("[[clang::musttail]] return {}(c, {}u, depth);", unit_name(layout_.unit_of(t)), id_of(t));
        return std::format("c.pc = {}; [[clang::musttail]] return dispatch(c, 0u, depth);", hex(t));
    }

    std::string guest_call(std::uint32_t target, std::uint32_t resume) {
        auto invoke = p_.is_code(target) ?
            std::format("if (depth < kMaxDepth) {}(c, {}u, depth + 1u); else {{ c.pc = {}; return false; }}",
                        unit_name(layout_.unit_of(target)), id_of(target), hex(target)) :
            std::format("call(c, {}, depth + 1u);", hex(target));
        return invoke + " return c.pc == " + hex(resume) + ";";
    }

    std::string call_to(std::uint32_t t, std::uint32_t ret) {
        std::string invoke;
        if (p_.is_code(t))
            invoke = std::format("if (depth < kMaxDepth) {}(c, {}u, depth + 1u); else {{ c.pc = {}; return; }}",
                                 unit_name(layout_.unit_of(t)), id_of(t), hex(t));
        else
            invoke = std::format("call(c, {}, depth + 1u);", hex(t));
        return invoke + std::format(" if (c.pc != {}) [[unlikely]] return;", hex(ret));
    }

    std::string condition(const Insn &i) {
        if (prefix_.empty() && !collecting_)
            if (const auto event = options_.native_plan.calls.find(i.pc); event != options_.native_plan.calls.end())
                for (const auto &call : event->second)
                    if (call.event == NativeEvent::Branch)
                        return (call.result == NativeResult::NotValue ? "!" : "") + native_expression(i.pc, call);
        switch (i.op) {
        case Beq: case Beql: return d(i.rs()) + " == " + d(i.rt());
        case Bne: case Bnel: return d(i.rs()) + " != " + d(i.rt());
        case Blez: case Blezl: return sd(i.rs()) + " <= 0";
        case Bgtz: case Bgtzl: return sd(i.rs()) + " > 0";
        case Bltz: case Bltzl: case Bltzal: case Bltzall: return sd(i.rs()) + " < 0";
        case Bgez: case Bgezl: case Bgezal: case Bgezall: return sd(i.rs()) + " >= 0";
        case Bc0f: case Bc0fl: return "!cpcond0(c)";
        case Bc0t: case Bc0tl: return "cpcond0(c)";
        case Bc1f: case Bc1fl: return "!(c.fcr31 & kFpuCondition)";
        case Bc1t: case Bc1tl: return "(c.fcr31 & kFpuCondition) != 0";
        case Bc2f: case Bc2fl: return "!vu0_busy(c)";
        case Bc2t: case Bc2tl: return "vu0_busy(c)";
        default: throw std::runtime_error(std::string("no condition for ") + name(i.op));
        }
    }

    std::string delay(const Insn &ds) {
        if (ds.op == Invalid) return std::format("stop(c, {}, \"unsupported delay slot\"); return;", hex(ds.pc));
        std::string text;
        capture_ = &text;
        native_events(ds.pc, NativeEvent::Before);
        simple(ds);
        native_events(ds.pc, NativeEvent::After);
        capture_ = nullptr;
        return text;
    }

    // A branch or a syscall in a delay slot. The slot is not one instruction that can be pasted before the transfer
    // any more: what follows depends on the branch outcome, so slot_flow() writes the code of every path.
    static bool complex_slot(const Insn &ds) { return has_delay_slot(ds.op) || ds.op == Syscall; }

    // Where the flow of control goes once the instruction in hand has run.
    struct Next {
        enum Kind { Jump, Call, Return, Indirect, IndirectCall };
        Kind kind;
        std::uint32_t pc;   // Jump, Call: the target
        std::uint32_t ret;  // Call, IndirectCall: where the callee returns to
        std::string var;    // Return, Indirect, IndirectCall: the variable that holds the target
        bool known() const { return kind == Jump || kind == Call; }
    };

    std::string where(const Next &n) const { return n.known() ? hex(n.pc) : n.var; }

    // Collects the addresses slot_flow() reaches from a branch with a complex slot: labels and entries to provide.
    void reach_of(const Insn &branch) {
        collecting_ = true;
        reached_.clear();
        called_.clear();
        resumes_.clear();
        slot_flow(branch.pc, Next{Next::Jump, branch.pc + 4, 0, {}}, 0);
        collecting_ = false;
    }

    void transfer(const Next &n, std::uint32_t from) {
        if (collecting_) {
            if (n.known()) reached_.insert(n.pc);
            if (n.kind == Next::Call) called_.insert(n.pc);
            if (n.kind == Next::Call || n.kind == Next::IndirectCall) reached_.insert(n.ret);
            return;
        }
        switch (n.kind) {
        case Next::Jump:
            line(jump(n.pc, from));
            break;
        case Next::Call:
            line(call_to(n.pc, n.ret));
            line(jump(n.ret, from));
            break;
        case Next::Return:
            line(std::format("c.pc = {}; return;", n.var));
            break;
        case Next::Indirect:
            line(std::format("c.pc = {0}; if ({0} - {1} < {2}u) {{ entry = {3}[({0} - {1}) >> 2]; if (entry) goto dispatch_entry; }} [[clang::musttail]] return dispatch(c, 0u, depth);",
                             n.var, hex(base_), layout_.size(), table_name(layout_.unit_of(base_))));
            break;
        case Next::IndirectCall:
            line(std::format("c.pc = {0}; call(c, {0}, depth + 1u); if (c.pc != {1}) [[unlikely]] return;", n.var, hex(n.ret)));
            line(jump(n.ret, from));
            break;
        }
    }

    // Runs the instruction at p as the delay slot of the pending transfer `next`, then makes the transfer. A branch
    // there does what ps2autotests recorded on a console: the first branch has already sent the fetch to its target,
    // so the instruction at that target becomes the delay slot of the second branch, which then goes to its own
    // target ("beq: delay branch"). A branch-likely that is not taken drops that instruction instead. BC1T and BC1F
    // are the exception in the recording ("bc1t: delay branch"): the result is that of the last branch of the chain,
    // as if each one replaced the earlier target and took the instruction after it in memory as its delay slot.
    // A syscall in a delay slot resumes at the destination of the branch.
    void slot_flow(std::uint32_t p, const Next &next, unsigned depth) {
        if (depth && native_range(p))
            throw std::runtime_error("native range reached through a complex delay slot: " + hex(p));
        const std::string unsupported = std::format("stop(c, {}, \"unsupported delay slot\"); return;", hex(p));
        const Insn x = fetch(p);
        if (x.op == Invalid || depth > kMaxNesting) {
            line(unsupported);
            return;
        }
        if (!collecting_ && depth) native_events(p, NativeEvent::Before);
        if (!has_delay_slot(x.op)) {
            if (x.op != Syscall) {
                if (!collecting_) simple(x);
            } else if (collecting_) {
                if (next.known()) resumes_.insert(next.pc);
            } else {
                line(std::format("c.pc = {0}; syscall(c, {1}); if (c.pc != {0}) return;", where(next), hex(p)));
            }
            if (!collecting_) native_events(p, NativeEvent::After);
            transfer(next, p);
            return;
        }

        const std::uint32_t ret = p + 8, target = x.branch_target_of();
        const std::string go = std::format("go{}", depth), dst = std::format("dst{}", depth);
        const std::string link = std::format("c.r[31].sd[0] = static_cast<std::int32_t>({});", hex(ret));
        const bool likely = flow(x.op) == Flow::BranchLikely || x.op == Bltzall || x.op == Bgezall;
        std::string cond, head;
        Next to{Next::Jump, target, 0, {}};
        switch (x.op) {
        case J:
            break;
        case Jal:
            head = link;
            to = Next{Next::Call, target, ret, {}};
            break;
        case Jr:
            head = std::format("const std::uint32_t {} = {};", dst, w(x.rs()));
            to = Next{x.rs() == 31 ? Next::Return : Next::Indirect, 0, 0, dst};
            break;
        case Jalr:
            head = std::format("const std::uint32_t {} = {};", dst, w(x.rs()));
            if (x.rd()) head += std::format(" c.r[{}].sd[0] = static_cast<std::int32_t>({});", x.rd(), hex(ret));
            to = Next{Next::IndirectCall, 0, ret, dst};
            break;
        case Bltzal: case Bgezal: case Bltzall: case Bgezall:
            cond = condition(x);
            head = link;
            to = Next{Next::Call, target, ret, {}};
            break;
        default:
            cond = condition(x);
            break;
        }

        line("{");
        if (!cond.empty()) line(std::format("const bool {} = {};", go, cond));
        if (!head.empty()) line(head);
        if (!cond.empty()) line(std::format("if ({}) {{", go));
        if (x.op == Bc1f || x.op == Bc1t) slot_flow(p + 4, to, depth + 1);
        else if (next.known()) slot_flow(next.pc, to, depth + 1);
        else line(unsupported);
        if (!cond.empty()) {
            line("} else {");
            if (!likely) {
                transfer(next, p);
            } else if (next.known()) {
                Next skipped = next;
                skipped.pc += 4;
                transfer(skipped, p);
            } else {
                line(unsupported);
            }
            line("}");
        }
        line("}");
    }

    // A delay loop: the branch at i goes back to t over nothing but one `addiu rX, rX, -1` and nops, its delay slot is a nop,
    // and it loops while rX is not zero. Returns X, or 0 when the branch is anything else. Such a loop only counts down and
    // uses up cycles; games wait in them (God of War: 2000 turns between two looks at a counter that an interrupt raises).
    std::uint32_t countdown_register(const Insn &i, const Insn &ds) {
        if (countdown_off_ || i.op != Bne || ds.word != 0u) return 0;
        const std::uint32_t x = i.rt() == 0 ? i.rs() : i.rs() == 0 ? i.rt() : 0u;
        const std::uint32_t t = i.branch_target(), a = i.pc;
        if (x == 0 || t >= a || !in_unit(t) || !have_label(t)) return 0;
        const auto native = options_.native_plan.calls.lower_bound(t);
        if (prefix_.empty() && native != options_.native_plan.calls.end() && native->first <= a + 4) return 0;
        if (options_.probes.count(a) || options_.probes.count(a + 4)) return 0;
        int counts = 0;
        for (std::uint32_t p = t; p < a; p += 4) {
            if (!p_.is_code(p) || (p != t && labels_.count(p)) || options_.probes.count(p)) return 0;
            const Insn s = at(p);
            if (s.word == 0u) continue;
            if ((s.op != Addiu && s.op != Addi) || s.rs() != x || s.rt() != x || s.simm() != -1) return 0;
            ++counts;
        }
        return counts == 1 ? x : 0u;
    }

    void control(const Insn &i, const Insn &ds) {
        const std::uint32_t a = i.pc, ret = a + 8;
        const std::uint32_t cost = pending_ + 2;
        line(std::format("c.budget -= {};", cost));
        // Turns of a delay loop (countdown_register) that end before the budget runs out are done at once: the loop takes
        // rX down by one and the budget by `cost` every turn and asks preempt() only once the budget is below zero, so
        // running s turns here, as long as rX does not reach zero and the budget stays at zero or above, leaves rX and the
        // budget as the turns would, and the loop goes on from there as before (the last turn, or the one that preempts).
        if (const std::uint32_t x = countdown_register(i, ds))
            line(std::format("{{ const std::uint32_t n = c.r[{0}].w[0]; if (n > 1u && c.budget >= {1}) {{ const std::uint32_t q = static_cast<std::uint32_t>(c.budget) / {1}u, "
                             "s = n - 1u < q ? n - 1u : q; set32(c.r[{0}], n - s); c.budget -= static_cast<std::int32_t>(s * {1}u); }} }}",
                             x, cost));
        pending_ = 0;
        if (complex_slot(ds)) {
            slot_flow(a, Next{Next::Jump, a + 4, 0, {}}, 0);
            return;
        }
        const std::string slot = delay(ds);
        const std::string link = std::format("c.r[31].sd[0] = static_cast<std::int32_t>({});", hex(ret));
        const std::uint32_t t = i.branch_target_of();
        switch (i.op) {
        case Jal:
            if (const auto call = prefix_.empty() ? event_at(options_.native_plan, a, NativeEvent::Call) : nullptr) {
                line(std::format("{{ {} {} {}; c.pc = {}; }}", link, slot, native_expression(a, *call), hex(ret)));
                return;
            }
            if (const auto *scope = prefix_.empty() ? event_at(options_.native_plan, a, NativeEvent::Scope) : nullptr) {
                line(std::format("{{ {} {} if (!{}) return; }}", link, slot,
                                 native_expression(a, *scope, {}, guest_call(t, ret))));
            } else line(std::format("{{ {} {} {} }}", link, slot, call_to(t, ret)));
            return;
        case Bltzal: case Bgezal:
            line(std::format("{{ const bool t = {}; {} {} if (t) {{ {} }} }}", condition(i), link, slot, call_to(t, ret)));
            return;
        case Bltzall: case Bgezall:
            line(std::format("{{ const bool t = {}; {} if (t) {{ {} {} }} }}", condition(i), link, slot, call_to(t, ret)));
            return;
        default:
            break;
        }
        switch (flow(i.op)) {
        case Flow::Branch:
            line(std::format("{{ const bool t = {}; {} if (t) {{ {} }} }}", condition(i), slot, jump(t, a)));
            break;
        case Flow::BranchLikely:
            line(std::format("if ({}) {{ {} {} }}", condition(i), slot, jump(t, a)));
            break;
        case Flow::Jump:
            line(std::format("{{ {} {} }}", slot, jump(t, a)));
            break;
        case Flow::JumpRegister:
            if (i.rs() == 31) {
                line(std::format("{{ const std::uint32_t t = {}; {} c.pc = t; return; }}", w(31), slot));
            } else {
                line(std::format("{{ const std::uint32_t t = {}; {} c.pc = t; if (t - {} < {}u) {{ entry = {}[(t - {}) >> 2]; if (entry) goto dispatch_entry; }} [[clang::musttail]] return dispatch(c, 0u, depth); }}",
                                 w(i.rs()), slot, hex(base_), layout_.size(), table_name(layout_.unit_of(base_)), hex(base_)));
            }
            break;
        case Flow::CallRegister: {
            const std::string set = i.rd() ? std::format("c.r[{}].sd[0] = static_cast<std::int32_t>({});", i.rd(), hex(ret)) : "";
            line(std::format("{{ const std::uint32_t t = {}; {} {} c.pc = t; call(c, t, depth + 1u); if (c.pc != {}) [[unlikely]] return; }}",
                             w(i.rs()), set, slot, hex(ret)));
            break;
        }
        default:
            throw std::runtime_error("unexpected control flow");
        }
    }

    void set_d(std::uint32_t r, const std::string &value) {
        if (r) line(std::format("c.r[{}].d[0] = {};", r, value));
    }

    void set_w(std::uint32_t r, const std::string &value) {
        if (r) line(std::format("set32(c.r[{}], {});", r, value));
    }

    void mmi3(const Insn &i) {
        if (i.rd()) line(std::format("mmi::{}({}, {}, {});", helper_name(i.op), reg(i.rd()), reg(i.rs()), reg(i.rt())));
    }

    void mmi2(const Insn &i) {
        if (i.rd()) line(std::format("mmi::{}({}, {});", helper_name(i.op), reg(i.rd()), reg(i.rt())));
    }

    std::string dest_reg(const Insn &i) { return i.rd() ? reg(i.rd()) : "scratch"; }

    // True when nothing can see the MAC register and the low status bits that this instruction of the first vector unit
    // sets: on the straight line after it, inside this unit, another instruction sets them again before anything that
    // could read them (recomp::vu0_flags_dead). The line ends at everything the code can be entered at or leaves through,
    // and at a probe. Only write_unit asks, for an instruction it writes in its place: a delay
    // slot keeps its flags, the branch it belongs to comes between it and whatever follows.
    bool vu0_flags_unseen(const Insn &i) {
        if (vu0_flag_effect(i) != Vu0Flags::Sets) return false;
        return vu0_flags_dead(i.pc, [&](std::uint32_t a, Insn &next) {
            if (!in_unit(a) || !p_.is_code(a) || labels_.count(a) || options_.probes.count(a) ||
                    (prefix_.empty() && options_.native_plan.calls.count(a))) return false;
            next = at(a);
            return flow(next.op) == Flow::None;
        });
    }

    // The name of a helper of the first vector unit (runtime/include/ps2/vu.hpp). The four-lane forms end in 4; the ones
    // that set flags take whether the flags are wanted as a template argument.
    std::string vu_name(std::string_view op, bool sets_flags = true) const {
        const std::string name = op == "mr32" ? "mr32_4" : std::string(op) + "4";
        return sets_flags ? name + (flags_dead_ ? "<0>" : "<1>") : name;
    }

    void vector_arithmetic(const Insn &i, const ps2::vu::UpperInstruction &insn) {
        using enum ps2::vu::UpperOp;
        using enum ps2::vu::UpperSource;
        const auto [op, source] = insn.opcode;
        std::string helper;
        switch (op) {
        case Add: helper = "add"; break;
        case Sub: helper = "sub"; break;
        case Mul: helper = "mul"; break;
        case Madd: helper = "madd"; break;
        case Msub: helper = "msub"; break;
        case Max: helper = "max"; break;
        case Min: helper = "mini"; break;
        case Opmula:
            line(std::format("vu::{}(c.vu0, {}u, {}u);", vu_name("opmula"), i.fs(), i.ft()));
            return;
        case Opmsub:
            line(std::format("vu::{}(c.vu0, {}u, {}u, {}u);", vu_name("opmsub"), i.fd(), i.fs(), i.ft()));
            return;
        case Itof: case Ftoi:
            line(std::format("vu::{}(c.vu0, {}u, {}u, {}u, {});", op == Itof ? "itof" : "ftoi4",
                             insn.mask, insn.target, i.fs(), insn.fraction));
            return;
        case Abs:
            line(std::format("vu::abs4(c.vu0, {}u, {}u, {}u);", insn.mask, insn.target, i.fs()));
            return;
        case Clip:
            line(std::format("vu::clip(c.vu0, {}u, {}u);", i.fs(), i.ft()));
            return;
        case Nop: return;
        }

        const bool accumulator = insn.target == ps2::vu::kAcc;
        if (accumulator) helper += 'a';
        if (source != Vec) helper += "bc";
        std::string operand;
        switch (source) {
        case Vec: operand = std::format("{}u", i.ft()); break;
        case Bc: operand = std::format("{}.w[{}]", vf(i.ft()), i.bc()); break;
        case I: operand = "c.vu0.i"; break;
        case Q: operand = "c.vu0.q"; break;
        }
        const auto dst = accumulator ? std::string{} : std::format("{}u, ", insn.target);
        line(std::format("vu::{}(c.vu0, {}u, {}{}u, {});", vu_name(helper, insn.flags), insn.mask, dst, i.fs(), operand));
    }

    void simple(const Insn &i) {
        if (prefix_.empty() && !collecting_)
            if (const auto event = options_.native_plan.calls.find(i.pc); event != options_.native_plan.calls.end())
                for (const auto &call : event->second)
                    if (call.event == NativeEvent::Instruction) {
                        native_events(i.pc, NativeEvent::Instruction);
                        return;
                    }
        const auto upper = ps2::vu::macro_instruction(i.word);
        if (upper.opcode.op != ps2::vu::UpperOp::Nop) {
            vector_arithmetic(i, upper);
            return;
        }
        const std::uint32_t rs = i.rs(), rt = i.rt(), rd = i.rd(), sa = i.sa();
        const std::uint32_t fsf = (i.word >> 21) & 3u, ftf = (i.word >> 23) & 3u;
        switch (i.op) {
        case Sll: if (i.word) set_w(rd, std::format("{} << {}", w(rt), sa)); break;
        case Srl: set_w(rd, std::format("{} >> {}", w(rt), sa)); break;
        case Sra: set_w(rd, std::format("static_cast<std::uint32_t>(static_cast<std::int32_t>({}) >> {})", w(rt), sa)); break;
        case Sllv: set_w(rd, std::format("{} << ({} & 31u)", w(rt), w(rs))); break;
        case Srlv: set_w(rd, std::format("{} >> ({} & 31u)", w(rt), w(rs))); break;
        case Srav: set_w(rd, std::format("static_cast<std::uint32_t>(static_cast<std::int32_t>({}) >> ({} & 31u))", w(rt), w(rs))); break;
        case Movz: if (rd) line(std::format("if ({} == 0) c.r[{}].d[0] = {};", d(rt), rd, d(rs))); break;
        case Movn: if (rd) line(std::format("if ({} != 0) c.r[{}].d[0] = {};", d(rt), rd, d(rs))); break;
        case Syscall:
            flush();
            line(std::format("c.pc = {}; syscall(c, {}); if (c.pc != {}) return;", hex(i.pc + 4), hex(i.pc), hex(i.pc + 4)));
            break;
        case Break: line(std::format("breakpoint(c, {});", hex(i.pc))); break;
        case Sync: case Cache: case Pref: break;
        case Mfhi: set_d(rd, "c.hi.d[0]"); break;
        case Mflo: set_d(rd, "c.lo.d[0]"); break;
        case Mfhi1: set_d(rd, "c.hi.d[1]"); break;
        case Mflo1: set_d(rd, "c.lo.d[1]"); break;
        case Mthi: line("c.hi.d[0] = " + d(rs) + ";"); break;
        case Mtlo: line("c.lo.d[0] = " + d(rs) + ";"); break;
        case Mthi1: line("c.hi.d[1] = " + d(rs) + ";"); break;
        case Mtlo1: line("c.lo.d[1] = " + d(rs) + ";"); break;
        case Dsllv: set_d(rd, std::format("{} << ({} & 63u)", d(rt), w(rs))); break;
        case Dsrlv: set_d(rd, std::format("{} >> ({} & 63u)", d(rt), w(rs))); break;
        case Dsrav: set_d(rd, std::format("static_cast<std::uint64_t>({} >> ({} & 63u))", sd(rt), w(rs))); break;
        case Mult: case Multu: case Mult1: case Multu1: case Madd: case Maddu: case Madd1: case Maddu1: {
            const bool one = i.op == Mult1 || i.op == Multu1 || i.op == Madd1 || i.op == Maddu1;
            const char *fn = (i.op == Mult || i.op == Mult1) ? "mult" : (i.op == Multu || i.op == Multu1) ? "multu"
                           : (i.op == Madd || i.op == Madd1) ? "madd" : "maddu";
            line(std::format("mmi::{}(c, {}, {}, {});", fn, one ? 1 : 0, w(rs), w(rt)));
            set_d(rd, std::format("c.lo.d[{}]", one ? 1 : 0));
            break;
        }
        case Div: line(std::format("mmi::div(c, 0, {}, {});", w(rs), w(rt))); break;
        case Divu: line(std::format("mmi::divu(c, 0, {}, {});", w(rs), w(rt))); break;
        case Div1: line(std::format("mmi::div(c, 1, {}, {});", w(rs), w(rt))); break;
        case Divu1: line(std::format("mmi::divu(c, 1, {}, {});", w(rs), w(rt))); break;
        case Add: case Addu: set_w(rd, w(rs) + " + " + w(rt)); break;
        case Sub: case Subu: set_w(rd, w(rs) + " - " + w(rt)); break;
        case And: set_d(rd, d(rs) + " & " + d(rt)); break;
        case Or: set_d(rd, d(rs) + " | " + d(rt)); break;
        case Xor: set_d(rd, d(rs) + " ^ " + d(rt)); break;
        case Nor: set_d(rd, "~(" + d(rs) + " | " + d(rt) + ")"); break;
        case Mfsa: set_d(rd, "c.sa"); break;
        case Mtsa: line(std::format("c.sa = {} & 15u;", w(rs))); break;
        case Mtsab: line(std::format("c.sa = ({} ^ {}u) & 15u;", w(rs), i.uimm())); break;
        case Mtsah: line(std::format("c.sa = (({} ^ {}u) & 7u) * 2u;", w(rs), i.uimm())); break;
        case Slt: set_d(rd, std::format("{} < {} ? 1ull : 0ull", sd(rs), sd(rt))); break;
        case Sltu: set_d(rd, std::format("{} < {} ? 1ull : 0ull", d(rs), d(rt))); break;
        case Dadd: case Daddu:
            if (rs && rt) set_d(rd, d(rs) + " + " + d(rt));
            else if (const auto source = rs ? rs : rt; rd != source) set_d(rd, d(source));
            break;
        case Dsub: case Dsubu: set_d(rd, d(rs) + " - " + d(rt)); break;
        case Tge: line(std::format("if ({} >= {}) trap(c, {});", sd(rs), sd(rt), hex(i.pc))); break;
        case Tgeu: line(std::format("if ({} >= {}) trap(c, {});", d(rs), d(rt), hex(i.pc))); break;
        case Tlt: line(std::format("if ({} < {}) trap(c, {});", sd(rs), sd(rt), hex(i.pc))); break;
        case Tltu: line(std::format("if ({} < {}) trap(c, {});", d(rs), d(rt), hex(i.pc))); break;
        case Teq: line(std::format("if ({} == {}) trap(c, {});", d(rs), d(rt), hex(i.pc))); break;
        case Tne: line(std::format("if ({} != {}) trap(c, {});", d(rs), d(rt), hex(i.pc))); break;
        case Tgei: line(std::format("if ({} >= {}ll) trap(c, {});", sd(rs), i.simm(), hex(i.pc))); break;
        case Tgeiu: line(std::format("if ({} >= static_cast<std::uint64_t>({}ll)) trap(c, {});", d(rs), i.simm(), hex(i.pc))); break;
        case Tlti: line(std::format("if ({} < {}ll) trap(c, {});", sd(rs), i.simm(), hex(i.pc))); break;
        case Tltiu: line(std::format("if ({} < static_cast<std::uint64_t>({}ll)) trap(c, {});", d(rs), i.simm(), hex(i.pc))); break;
        case Teqi: line(std::format("if ({} == {}ll) trap(c, {});", sd(rs), i.simm(), hex(i.pc))); break;
        case Tnei: line(std::format("if ({} != {}ll) trap(c, {});", sd(rs), i.simm(), hex(i.pc))); break;
        case Dsll: set_d(rd, std::format("{} << {}", d(rt), sa)); break;
        case Dsrl: set_d(rd, std::format("{} >> {}", d(rt), sa)); break;
        case Dsra: set_d(rd, std::format("static_cast<std::uint64_t>({} >> {})", sd(rt), sa)); break;
        case Dsll32: set_d(rd, std::format("{} << {}", d(rt), sa + 32)); break;
        case Dsrl32: set_d(rd, std::format("{} >> {}", d(rt), sa + 32)); break;
        case Dsra32: set_d(rd, std::format("static_cast<std::uint64_t>({} >> {})", sd(rt), sa + 32)); break;
        case Addi: case Addiu:
            // set32 still sign-extends the result, including a zero immediate.
            set_w(rt, rs ? w(rs) + offset(i.simm()) : std::format("{}u", i.simm()));
            break;
        case Slti: set_d(rt, std::format("{} < {}ll ? 1ull : 0ull", sd(rs), i.simm())); break;
        case Sltiu: set_d(rt, std::format("{} < static_cast<std::uint64_t>({}ll) ? 1ull : 0ull", d(rs), i.simm())); break;
        case Andi: set_d(rt, std::format("{} & {}", d(rs), uimm(i))); break;
        case Ori: set_d(rt, std::format("{} | {}", d(rs), uimm(i))); break;
        case Xori: set_d(rt, std::format("{} ^ {}", d(rs), uimm(i))); break;
        case Lui:
            if (!rt) break;
            line(std::format("c.r[{}].sd[0] = static_cast<std::int32_t>({});", rt, hex(i.uimm() << 16)));
            break;
        case Daddi: case Daddiu:
            set_d(rt, std::format("{} + static_cast<std::uint64_t>({}ll)", d(rs), i.simm()));
            break;
        case Ldl: case Ldr: case Lwl: case Lwr:
            if (rt) line(std::format("{}({}, {});", helper_name(i.op), reg(rt), address(i)));
            break;
        case Sdl: case Sdr: case Swl: case Swr:
            line(std::format("{}({}, {});", helper_name(i.op), reg(rt), address(i)));
            break;
        case Lq:
            if (rt) line(std::format("ld128({} & ~15u, {});", address(i), reg(rt)));
            else line(std::format("{{ Reg128 scratch; ld128({} & ~15u, scratch); }}", address(i)));
            break;
        case Sq: line(std::format("st128({} & ~15u, {});", address(i), reg(rt))); break;
        case Lb: if (rt) line(std::format("c.r[{}].sd[0] = static_cast<std::int8_t>({});", rt, native_load(i, "ld8(" + address(i) + ")"))); else line(std::format("(void)ld8({});", address(i))); break;
        case Lbu: if (rt) line(std::format("c.r[{}].d[0] = {};", rt, native_load(i, "ld8(" + address(i) + ")"))); else line(std::format("(void)ld8({});", address(i))); break;
        case Lh: if (rt) line(std::format("c.r[{}].sd[0] = static_cast<std::int16_t>({});", rt, native_load(i, "ld16(" + address(i) + ")"))); else line(std::format("(void)ld16({});", address(i))); break;
        case Lhu: if (rt) line(std::format("c.r[{}].d[0] = {};", rt, native_load(i, "ld16(" + address(i) + ")"))); else line(std::format("(void)ld16({});", address(i))); break;
        case Lw: if (rt) line(std::format("set32(c.r[{}], {});", rt, native_load(i, "ld32(" + address(i) + ")"))); else line(std::format("(void)ld32({});", address(i))); break;
        case Lwu: if (rt) line(std::format("c.r[{}].d[0] = {};", rt, native_load(i, "ld32(" + address(i) + ")"))); else line(std::format("(void)ld32({});", address(i))); break;
        case Ld: if (rt) line(std::format("c.r[{}].d[0] = {};", rt, native_load(i, "ld64(" + address(i) + ")"))); else line(std::format("(void)ld64({});", address(i))); break;
        case Sb: line(std::format("st8({}, static_cast<std::uint8_t>({}));", address(i), w(rt))); break;
        case Sh: line(std::format("st16({}, static_cast<std::uint16_t>({}));", address(i), w(rt))); break;
        case Sw: line(std::format("st32({}, {});", address(i), w(rt))); break;
        case Sd: line(std::format("st64({}, {});", address(i), d(rt))); break;
        case Lwc1: line(std::format("{} = ld32({});", f(i.ft()), address(i))); break;
        case Swc1: line(std::format("st32({}, {});", address(i), f(i.ft()))); break;
        case Lqc2:
            if (i.ft()) line(std::format("ld128({} & ~15u, {});", address(i), vf(i.ft())));
            else line(std::format("{{ Reg128 scratch; ld128({} & ~15u, scratch); }}", address(i)));
            break;
        case Sqc2: line(std::format("st128({} & ~15u, {});", address(i), vf(i.ft()))); break;

        case Plzcw: if (rd) line(std::format("mmi::plzcw({}, {});", reg(rd), reg(rs))); break;
        case Pmfhl: if (rd) line(std::format("mmi::pmfhl(c, {}, {}u);", reg(rd), sa)); break;
        case Pmthl: line(std::format("mmi::pmthl(c, {});", reg(rs))); break;
        case Psllh: case Psrlh: case Psrah: case Psllw: case Psrlw: case Psraw:
            if (rd) line(std::format("mmi::{}({}, {}, {}u);", helper_name(i.op), reg(rd), reg(rt), sa));
            break;
        case Paddw: case Psubw: case Pcgtw: case Pmaxw:
        case Paddh: case Psubh: case Pcgth: case Pmaxh:
        case Paddb: case Psubb: case Pcgtb:
        case Paddsw: case Psubsw: case Pextlw: case Ppacw:
        case Paddsh: case Psubsh: case Pextlh: case Ppach:
        case Paddsb: case Psubsb: case Pextlb: case Ppacb:
        case Pceqw: case Pminw: case Padsbh: case Pceqh: case Pminh: case Pceqb:
        case Padduw: case Psubuw: case Pextuw:
        case Padduh: case Psubuh: case Pextuh:
        case Paddub: case Psubub: case Pextub:
        case Psllvw: case Psrlvw: case Psravw:
        case Pinth: case Pinteh: case Pcpyld: case Pcpyud:
        case Pand: case Pxor: case Por: case Pnor:
            mmi3(i);
            break;
        case Pext5: case Ppac5: case Pabsw: case Pabsh:
        case Pexeh: case Prevh: case Pexew: case Prot3w:
        case Pexch: case Pcpyh: case Pexcw:
            mmi2(i);
            break;
        case Qfsrv: if (rd) line(std::format("mmi::qfsrv({}, {}, {}, c.sa);", reg(rd), reg(rs), reg(rt))); break;
        case Pmaddw: case Pmsubw:
            line(std::format("{{ Reg128 scratch; mmi::pmaddw(c, {}, {}, {}, {}); }}", dest_reg(i), reg(rs), reg(rt), i.op == Pmsubw ? "true" : "false"));
            break;
        case Pmadduw: case Pmultw: case Pmultuw:
            line(std::format("{{ Reg128 scratch; mmi::{}(c, {}, {}, {}); }}", helper_name(i.op), dest_reg(i), reg(rs), reg(rt)));
            break;
        case Pmulth: case Pmaddh: case Pmsubh:
            line(std::format("{{ Reg128 scratch; mmi::pmulth(c, {}, {}, {}, {}); }}", dest_reg(i), reg(rs), reg(rt), i.op == Pmulth ? 0 : i.op == Pmaddh ? 1 : 2));
            break;
        case Phmadh: case Phmsbh:
            line(std::format("{{ Reg128 scratch; mmi::phmadh(c, {}, {}, {}, {}); }}", dest_reg(i), reg(rs), reg(rt), i.op == Phmsbh ? "true" : "false"));
            break;
        case Pdivw: case Pdivuw: case Pdivbw:
            line(std::format("mmi::{}(c, {}, {});", helper_name(i.op), reg(rs), reg(rt)));
            break;
        case Pmfhi: if (rd) line(std::format("{} = c.hi;", reg(rd))); break;
        case Pmflo: if (rd) line(std::format("{} = c.lo;", reg(rd))); break;
        case Pmthi: line(std::format("c.hi = {};", reg(rs))); break;
        case Pmtlo: line(std::format("c.lo = {};", reg(rs))); break;

        case Mfc0:
            if (rd == 25) flush();
            set_w(rt, rd == 25 ? std::format("mfperf(c, {}u)", i.word & 63u) : std::format("mfc0(c, {}u, {}u)", rd, i.word & 7u));
            break;
        case Mtc0:
            if (rd == 25) flush();
            line(rd == 25 ? std::format("mtperf(c, {}u, {});", i.word & 63u, w(rt)) : std::format("mtc0(c, {}u, {});", rd, w(rt)));
            break;
        case Ei: line("set_interrupts(c, true);"); break;
        case Di: line("set_interrupts(c, false);"); break;
        case Tlbr: case Tlbwi: case Tlbwr: case Tlbp:
            line(std::format("stop(c, {}, \"{}\");", hex(i.pc), name(i.op)));
            break;

        case Mfc1: set_w(rt, f(i.fs())); break;
        case Mtc1: line(std::format("{} = {};", f(i.fs()), w(rt))); break;
        case Cfc1: set_w(rt, std::format("cfc1(c, {}u)", i.fs())); break;
        case Ctc1: line(std::format("ctc1(c, {}u, {});", i.fs(), w(rt))); break;
        case AddS: line(std::format("{} = fp::ee::add(c.fcr31, {}, {});", f(i.fd()), f(i.fs()), f(i.ft()))); break;
        case SubS: line(std::format("{} = fp::ee::sub(c.fcr31, {}, {});", f(i.fd()), f(i.fs()), f(i.ft()))); break;
        case MulS: line(std::format("{} = fp::ee::mul(c.fcr31, {}, {});", f(i.fd()), f(i.fs()), f(i.ft()))); break;
        case DivS: line(std::format("{} = fp::ee::div(c.fcr31, {}, {});", f(i.fd()), f(i.fs()), f(i.ft()))); break;
        case SqrtS: line(std::format("{} = fp::ee::sqrt(c.fcr31, {});", f(i.fd()), f(i.ft()))); break;
        case AbsS: line(std::format("{} = {} & fp::kAbs;", f(i.fd()), f(i.fs()))); break;
        case MovS: line(std::format("{} = {};", f(i.fd()), f(i.fs()))); break;
        case NegS: line(std::format("{} = {} ^ fp::kSign;", f(i.fd()), f(i.fs()))); break;
        case RsqrtS: line(std::format("{} = fp::ee::rsqrt(c.fcr31, {}, {});", f(i.fd()), f(i.fs()), f(i.ft()))); break;
        case AddaS: line(std::format("c.facc = fp::ee::add(c.fcr31, {}, {});", f(i.fs()), f(i.ft()))); break;
        case SubaS: line(std::format("c.facc = fp::ee::sub(c.fcr31, {}, {});", f(i.fs()), f(i.ft()))); break;
        case MulaS: line(std::format("c.facc = fp::ee::mul(c.fcr31, {}, {});", f(i.fs()), f(i.ft()))); break;
        case MaddS: line(std::format("{} = fp::ee::madd(c.fcr31, c.facc, {}, {});", f(i.fd()), f(i.fs()), f(i.ft()))); break;
        case MsubS: line(std::format("{} = fp::ee::msub(c.fcr31, c.facc, {}, {});", f(i.fd()), f(i.fs()), f(i.ft()))); break;
        case MaddaS: line(std::format("c.facc = fp::ee::madd(c.fcr31, c.facc, {}, {});", f(i.fs()), f(i.ft()))); break;
        case MsubaS: line(std::format("c.facc = fp::ee::msub(c.fcr31, c.facc, {}, {});", f(i.fs()), f(i.ft()))); break;
        case CvtWS: line(std::format("{} = fp::cvt_w_s({});", f(i.fd()), f(i.fs()))); break;
        case CvtSW: line(std::format("{} = fp::cvt_s_w({});", f(i.fd()), f(i.fs()))); break;
        case MaxS: line(std::format("{} = fp::max({}, {});", f(i.fd()), f(i.fs()), f(i.ft()))); break;
        case MinS: line(std::format("{} = fp::min({}, {});", f(i.fd()), f(i.fs()), f(i.ft()))); break;
        case CF: line("fpu_compare(c, false);"); break;
        case CEq: line(std::format("fpu_compare(c, fp::key({}) == fp::key({}));", f(i.fs()), f(i.ft()))); break;
        case CLt: line(std::format("fpu_compare(c, fp::key({}) < fp::key({}));", f(i.fs()), f(i.ft()))); break;
        case CLe: line(std::format("fpu_compare(c, fp::key({}) <= fp::key({}));", f(i.fs()), f(i.ft()))); break;

        case Qmfc2:
            if (i.word & 1u) line("vu0_wait(c);");
            if (rt) line(std::format("{} = {};", reg(rt), vf(i.fs())));
            break;
        case Qmtc2:
            if (i.word & 1u) line("vu0_wait(c);");
            if (i.fs()) line(std::format("{} = {};", vf(i.fs()), reg(rt)));
            break;
        case Cfc2:
            if (i.fs() < 16) set_w(rt, vi(i.fs()));
            else set_w(rt, std::format("cfc2(c, {}u)", i.fs()));
            break;
        case Ctc2:
            if (i.fs() < 16) line(std::format("vu::set_vi(c.vu0, {}u, {});", i.fs(), w(rt)));
            else line(std::format("ctc2(c, {}u, {});", i.fs(), w(rt)));
            break;
        case Viadd: line(std::format("vu::set_vi(c.vu0, {}u, {} + {});", i.fd(), vi(i.fs()), vi(i.ft()))); break;
        case Visub: line(std::format("vu::set_vi(c.vu0, {}u, {} - {});", i.fd(), vi(i.fs()), vi(i.ft()))); break;
        case Viaddi: line(std::format("vu::set_vi(c.vu0, {}u, {} + {});", i.ft(), vi(i.fs()), i.imm5())); break;
        case Viand: line(std::format("vu::set_vi(c.vu0, {}u, {} & {});", i.fd(), vi(i.fs()), vi(i.ft()))); break;
        case Vior: line(std::format("vu::set_vi(c.vu0, {}u, {} | {});", i.fd(), vi(i.fs()), vi(i.ft()))); break;
        case Vcallms: line(std::format("vcallms(c, {}u);", i.imm15() * 8u)); break;
        case Vcallmsr: line("vcallms(c, c.vu0.cmsar0 * 8u);"); break;
        case Vmove: line(std::format("vu::{}(c.vu0, {}u, {}u, {}u);", vu_name("move", false), i.dest(), i.ft(), i.fs())); break;
        case Vmr32: line(std::format("vu::{}(c.vu0, {}u, {}u, {}u);", vu_name("mr32", false), i.dest(), i.ft(), i.fs())); break;
        case Vnop: case Vwaitq: break;
        case Vlqi: line(std::format("lqc2_vu(c, {}u, {}u, {}); vu::set_vi(c.vu0, {}u, {} + 1u);", i.dest(), i.ft(), vi(i.fs()), i.fs(), vi(i.fs()))); break;
        case Vsqi: line(std::format("sqc2_vu(c, {}u, {}u, {}); vu::set_vi(c.vu0, {}u, {} + 1u);", i.dest(), i.fs(), vi(i.ft()), i.ft(), vi(i.ft()))); break;
        case Vlqd: line(std::format("vu::set_vi(c.vu0, {}u, {} - 1u); lqc2_vu(c, {}u, {}u, {});", i.fs(), vi(i.fs()), i.dest(), i.ft(), vi(i.fs()))); break;
        case Vsqd: line(std::format("vu::set_vi(c.vu0, {}u, {} - 1u); sqc2_vu(c, {}u, {}u, {});", i.ft(), vi(i.ft()), i.dest(), i.fs(), vi(i.ft()))); break;
        case Vdiv: line(std::format("vu::div(c.vu0, {}.w[{}], {}.w[{}]);", vf(i.fs()), fsf, vf(i.ft()), ftf)); break;
        case Vsqrt: line(std::format("vu::sqrt(c.vu0, {}.w[{}]);", vf(i.ft()), ftf)); break;
        case Vrsqrt: line(std::format("vu::rsqrt(c.vu0, {}.w[{}], {}.w[{}]);", vf(i.fs()), fsf, vf(i.ft()), ftf)); break;
        case Vmtir: line(std::format("vu::set_vi(c.vu0, {}u, {}.w[{}]);", i.ft(), vf(i.fs()), fsf)); break;
        case Vmfir: line(std::format("vu::mfir(c.vu0, {}u, {}u, {}u);", i.dest(), i.ft(), i.fs())); break;
        case Vilwr:
            line(std::format("{{ std::uint16_t v; __builtin_memcpy(&v, vu0_data() + vu0_addr({}) + 4u * {}u, 2); vu::set_vi(c.vu0, {}u, v); }}",
                             vi(i.fs()), std::countl_zero(i.dest() << 28), i.ft()));
            break;
        case Viswr:
            line(std::format("for (int k = 0; k < 4; ++k) if (vu::lane({}u, k)) {{ const std::uint32_t v = {}; __builtin_memcpy(vu0_data() + vu0_addr({}) + 4u * k, &v, 4); }}",
                             i.dest(), vi(i.ft()), vi(i.fs())));
            break;
        case Vrnext:
            line(std::format("c.vu0.r = vu::rand_next(c.vu0.r); vu::apply(c.vu0, {}u, {}u, [&](int) {{ return c.vu0.r | fp::kOne; }});", i.dest(), i.ft()));
            break;
        case Vrget: line(std::format("vu::apply(c.vu0, {}u, {}u, [&](int) {{ return c.vu0.r | fp::kOne; }});", i.dest(), i.ft())); break;
        case Vrinit: line(std::format("c.vu0.r = {}.w[{}] & 0x7FFFFFu;", vf(i.fs()), fsf)); break;
        case Vrxor: line(std::format("c.vu0.r = (c.vu0.r ^ {}.w[{}]) & 0x7FFFFFu;", vf(i.fs()), fsf)); break;

        default:
            line(std::format("stop(c, {}, \"{}\"); return;", hex(i.pc), name(i.op)));
            break;
        }
    }

    const Image &image_;
    const Program &p_;
    std::string prefix_;
    const CodegenOptions &options_;
    Layout layout_;
    std::vector<std::map<std::uint32_t, std::uint16_t>> ids_;
    std::vector<bool> has_code_;
    std::uint32_t base_{};
    std::set<std::uint32_t> labels_;
    std::set<std::string> native_headers_;
    bool native_traps_{};
    bool flags_dead_{};  // the instruction simple() is writing sets vector-unit flags that nothing can see (vu0_flags_unseen)
    const bool countdown_off_ = [] { const char *e = std::getenv("PS2_EE_COUNTDOWN"); return e && std::string_view(e) == "0"; }();
    std::size_t unserved_{};  // branch targets without a label that left through the dispatcher (see unserved())
    std::string *capture_{};
    bool collecting_{};
    std::set<std::uint32_t> reached_, called_, resumes_;
    std::uint32_t pending_{};
    std::ostringstream out_, fixture_units_;
};

}

void generate(const std::vector<Translation> &translations, const CodegenOptions &options) {
    const auto main = std::find_if(translations.begin(), translations.end(),
        [](const Translation &translation) { return translation.prefix.empty(); });
    const auto live = [&](std::uint32_t pc) {
        return main != translations.end() && main->program->is_code(pc) &&
            (!options.native_plan.range_at(pc) || replacement_at(options.native_plan, pc));
    };
    auto calls = options.native_plan.calls;
    for (const auto &[pc, includes] : options.native_plan.includes) {
        if (main == translations.end() || !main->program->is_code(pc))
            throw std::runtime_error("native include instruction is not translated: " + hex(pc));
        for (const auto &[word, header] : includes)
            if (main->image->word(pc) != word) throw std::runtime_error("native include opcode mismatch: " + hex(pc));
    }
    for (const auto &[first, range] : options.native_plan.ranges) {
        if (main == translations.end() || !main->program->is_code(first) || range.end > main->program->end)
            throw std::runtime_error("native plan range is outside translated code: " + hex(first));
        for (const auto boundary : {first, range.end})
            if (main->program->is_code(boundary - 4) &&
                    !(boundary == first ? options.native_plan.range_at(boundary - 4) : options.native_plan.range_at(boundary)) &&
                    has_delay_slot(decode(*main->image->word(boundary - 4), boundary - 4).op))
                throw std::runtime_error("native plan range splits a delay slot: " + hex(boundary));
        if (range.owner) calls[first].push_back(*range.owner);
    }
    for (const auto &[pc, bindings] : calls) {
        if (main == translations.end() || !main->program->is_code(pc))
            throw std::runtime_error("native plan instruction is not translated: " + hex(pc));
        unsigned filters = 0, branches = 0, instructions = 0, replacements = 0, native_calls = 0;
        for (const auto &call : bindings) {
            if (main->image->word(pc) != call.word)
                throw std::runtime_error("native plan opcode mismatch: " + hex(pc));
            if (call.event == NativeEvent::After && flow(decode(call.word, pc).op) != Flow::None)
                throw std::runtime_error("native plan after event requires a simple instruction: " + hex(pc));
            if (call.event == NativeEvent::Instruction &&
                    (flow(decode(call.word, pc).op) != Flow::None || ++instructions > 1 ||
                     call.budget || call.condition_register < 32 ||
                     (call.result != NativeResult::Continue && call.result != NativeResult::Word &&
                      call.result != NativeResult::FloatWord)))
                throw std::runtime_error("native instruction must retain ordinary control and budget: " + hex(pc));
            if (call.event == NativeEvent::Call || call.event == NativeEvent::Scope) {
                const auto slot = main->image->word(pc + 4);
                const auto instruction = decode(call.word, pc);
                const bool backedge = call.event == NativeEvent::Scope && flow(instruction.op) == Flow::Branch &&
                    instruction.branch_target_of() <= pc;
                if ((!backedge && instruction.op != Jal) || !slot || !live(pc + 8) || ++native_calls > 1 ||
                    flow(decode(*slot, pc + 4).op) != Flow::None || call.result != NativeResult::Continue ||
                    call.budget || call.condition_register < 32 ||
                    (main->program->is_code(pc - 4) && has_delay_slot(decode(*main->image->word(pc - 4), pc - 4).op)))
                    throw std::runtime_error("native call requires one direct call with an ordinary delay slot: " + hex(pc));
            }
            const auto loaded = std::count_if(call.arguments.begin(), call.arguments.end(),
                [](const NativeArgument &argument) { return argument.kind == NativeValue::Loaded; });
            if (call.event == NativeEvent::Load) {
                const auto instruction = decode(call.word, pc);
                const bool scalar = instruction.op == Lb || instruction.op == Lbu || instruction.op == Lh ||
                    instruction.op == Lhu || instruction.op == Lw || instruction.op == Lwu || instruction.op == Ld;
                if (!scalar || !instruction.rt() || loaded != 1 || call.result != NativeResult::Value || call.budget ||
                        call.condition_register < 32 || ++filters > 1)
                    throw std::runtime_error("native plan load filter requires one scalar load value: " + hex(pc));
            } else if (call.event == NativeEvent::Branch) {
                const auto op = decode(call.word, pc).op;
                const bool conditional = flow(op) == Flow::Branch || flow(op) == Flow::BranchLikely ||
                    op == Bltzal || op == Bgezal || op == Bltzall || op == Bgezall;
                if (!conditional || loaded || call.budget || call.condition_register < 32 || ++branches > 1 ||
                        (call.result != NativeResult::Value && call.result != NativeResult::NotValue))
                    throw std::runtime_error("native branch filter requires one conditional predicate: " + hex(pc));
            } else if (loaded || call.result == NativeResult::Value || call.result == NativeResult::NotValue) {
                throw std::runtime_error("native plan loaded value outside a load filter: " + hex(pc));
            }
            if (call.event == NativeEvent::Replace || call.event == NativeEvent::Owner) {
                if (!options.native_plan.range_at(pc) || ++replacements > 1 || call.condition_register < 32 ||
                    (call.result != NativeResult::Return && call.result != NativeResult::GuestReturn &&
                     call.result != NativeResult::Jump && call.result != NativeResult::Alias && call.result != NativeResult::Select))
                    throw std::runtime_error("native replacement requires an owned range and terminal result: " + hex(pc));
                if (call.event == NativeEvent::Replace && options.native_plan.range_at(pc)->owner)
                    throw std::runtime_error("native replacement overlaps a range owner: " + hex(pc));
            } else if (call.result == NativeResult::GuestReturn || call.result == NativeResult::Jump || call.result == NativeResult::Select) {
                throw std::runtime_error("native transfer result outside a replacement: " + hex(pc));
            }
            if (call.result == NativeResult::Alias) {
                // A serialized entry can resume at an existing native operation.
                // This is not an executing guest back edge or a new scheduling point.
                const auto target = replacement_at(options.native_plan, call.target);
                if (!target || target->callee.empty() || target->event != NativeEvent::Replace)
                    throw std::runtime_error("native alias requires a concrete replacement");
            }
            if ((call.result == NativeResult::Jump || call.result == NativeResult::JumpTrue ||
                    call.result == NativeResult::JumpFalse || call.result == NativeResult::CallTrue) && !live(call.target))
                throw std::runtime_error("native replacement jump is not a live source instruction: " + hex(call.target));
            if (call.result == NativeResult::CallTrue && !live(call.resume))
                throw std::runtime_error("native call resume is not a live source instruction: " + hex(call.resume));
            std::set<std::uint32_t> selected;
            for (auto target : call.targets)
                if (!live(target) || !selected.insert(target).second)
                    throw std::runtime_error("native selection requires distinct live source targets");
            for (const auto &argument : call.arguments)
                if (argument.kind == NativeValue::GuestCall && (!live(argument.value) || !live(argument.resume)))
                    throw std::runtime_error("native callable requires live source target and resume");
            if (options.native_plan.range_at(pc) && call.event != NativeEvent::Replace && call.event != NativeEvent::Owner &&
                    (call.event != NativeEvent::Before || !replacement_at(options.native_plan, pc)))
                throw std::runtime_error("native event is inside a retired range: " + hex(pc));
        }
        if (filters && instructions) throw std::runtime_error("native load filter overlaps an instruction owner: " + hex(pc));
    }
    if (!options.native_plan.ranges.empty()) {
        for (std::uint32_t pc = main->program->base; pc < main->program->end; pc += 4) {
            if (!main->program->is_code(pc) || options.native_plan.range_at(pc)) continue;
            const auto instruction = decode(*main->image->word(pc), pc);
            const auto kind = flow(instruction.op);
            if (kind != Flow::Branch && kind != Flow::BranchLikely && kind != Flow::Jump && kind != Flow::Call) continue;
            if (event_at(options.native_plan, pc, NativeEvent::Call)) continue;
            const auto target = instruction.branch_target_of();
            const auto retired = options.native_plan.range_at(target);
            if (retired && !retired->trap && !replacement_at(options.native_plan, target))
                throw std::runtime_error("source transfer enters removed native continuation: " + hex(pc));
        }
    }
    fs::create_directories(ps2::os::path(options.output));
    if (options.fixture_plan) {
        if (translations.size() != 1 || main == translations.end())
            throw std::runtime_error("bounded execution requires one main program");
        std::ostringstream output;
        output << "#pragma once\n#include \"ps2/generated.hpp\"\n#include <array>\n#include <stdexcept>\n";
        const auto &source = *main->program;
        for (const auto &[name, ranges] : options.fixture_plan->groups) {
            Program group;
            group.base = ranges.front().first;
            group.end = ranges.back().second;
            if (group.base < source.base || group.end > source.end)
                throw std::runtime_error("fixture range outside program: " + name);
            group.code.resize((group.end - group.base) / 4);
            for (const auto &[first, end] : ranges) {
                if (!live(first)) throw std::runtime_error("fixture entry is not live: " + hex(first));
                group.entries.insert(first);
                for (auto pc = first; pc < end; pc += 4) {
                    if (!source.is_code(pc)) continue;
                    group.code[(pc - group.base) / 4] = 1;
                    if (source.entries.contains(pc)) group.entries.insert(pc);
                }
            }
            for (const auto &[first, end] : ranges)
                if (group.is_code(end - 4) && !group.is_code(end) && !options.native_plan.range_at(end - 4) &&
                    has_delay_slot(decode(*main->image->word(end - 4), end - 4).op))
                    throw std::runtime_error("fixture range splits a delay slot: " + hex(end));
            Generator({main->image, &group, {}, {}, 0, {}}, options).write_fixture(output, name, group.base);
        }
        write_generated(ps2::os::path(options.output) / "fixture.hpp", output.str());
        return;
    }
    std::ostringstream header, table, modules;
    header << "#pragma once\n\n#include \"ps2/generated.hpp\"\n\nnamespace gen {\n";
    table << "#include \"units.hpp\"\n\nnamespace gen {\n\n";
    std::size_t written = 0, main_units = 0, module_count = 0;
    std::vector<std::string> unit_names;
    for (const Translation &t : translations) {
        const std::vector<UnitRow> rows = Generator(t, options).run();
        written += rows.size();
        for (const UnitRow &r : rows) {
            unit_names.push_back(r.function);
            header << "void " << r.function << "(ps2::Cpu &c, std::uint32_t entry, std::uint32_t depth);\n";
            header << "extern const std::uint16_t " << r.table << "[];\n";
        }
        table << "const ps2::UnitInfo " << (t.fixed_module ? t.prefix + "units" : "kUnits") << "[] = {\n";
        for (const UnitRow &r : rows)
            table << std::format("    {{{}, {}u, &{}, {}}},\n", hex(t.fixed_module ? r.base - t.fixed_base : r.base), r.size, r.function, r.table);
        table << "};\n\n";
        if (!t.fixed_module) {
            main_units = rows.size();
            continue;
        }
        table << "const std::uint32_t " << t.prefix << "checks[] = {";
        for (const auto &[at, value] : t.checks) table << std::format("{}, {}, ", hex(at), hex(value));
        table << "};\n\n";
        modules << std::format("    {{\"{}\", {}, {}, {}checks, {}u, {}units, {}u}},\n", t.name, hex(t.fixed_base), hex(t.size), t.prefix, t.checks.size(), t.prefix, rows.size());
        ++module_count;
    }
    header << "}\n";
    if (module_count) table << "const ps2::ModuleInfo kModules[] = {\n" << modules.str() << "};\n\n";
    table << "}\n\nvoid register_generated_code() { ps2::register_units(gen::kUnits, " << main_units << "u);";
    if (module_count) table << " ps2::register_modules(gen::kModules, " << module_count << "u);";
    table << " }\n";
    write_generated(ps2::os::path(options.output) / "units.hpp", header.str());
    write_generated(ps2::os::path(options.output) / "table.cpp", table.str());
    // Units of an earlier translation that this one no longer has (a module
    // regrouped under a new name, a smaller image) would still be built.
    std::set<std::string> kept;
    for (const std::string &name : unit_names) kept.insert(name + ".cpp");
    static const std::regex unit_file("(m_.*_)?unit_[0-9A-F]{4}\\.cpp");
    for (const auto &entry : fs::directory_iterator(ps2::os::path(options.output))) {
        const std::string file = entry.path().filename().string();
        if (std::regex_match(file, unit_file) && !kept.contains(file)) fs::remove(entry.path());
    }
    if (!options.quiet) std::printf("%zu units written to %s\n", written, options.output.c_str());
}

}
