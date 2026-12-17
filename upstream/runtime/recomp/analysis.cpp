#include "analysis.hpp"

#include <algorithm>
#include <deque>
#include <map>
#include <format>
#include <stdexcept>

namespace recomp {

namespace {

constexpr std::size_t kTentativeLimit = 16384;

class Explorer {
public:
    Explorer(const Image &image, Program &program) : image_(image), p_(program), seen_(program.code.size()) {}

    bool valid_target(std::uint32_t address) const {
        return (address & 3u) == 0 && address >= p_.base && address < p_.end && image_.executable(address);
    }

    void strong(std::uint32_t address, bool function) {
        if (!valid_target(address)) return;
        if (function) p_.functions.insert(address);
        p_.entries.insert(address);
        if (!p_.is_code(address)) queue_.push_back(address);
    }

    void drain() {
        while (!queue_.empty()) {
            const std::uint32_t start = queue_.front();
            queue_.pop_front();
            walk(start);
        }
    }

    // Revisit only these sites when new code extends their search windows.
    // The candidate bitmap still determines admission order.
    std::vector<Insn> constants, jumps;

    bool tentative(std::uint32_t start) {
        // A candidate is tested once, then admitted or rejected permanently.
        // Its aligned start + 1 uniquely tags this walk without clearing seen_.
        std::size_t count = 0;
        const auto visit = [&](std::uint32_t pc) {
            auto &tag = seen_[(pc - p_.base) >> 2];
            if (tag == start + 1) return false;
            tag = start + 1;
            ++count;
            return true;
        };
        pending_.assign(1, start);
        for (std::size_t i = 0; i < pending_.size(); ++i) {
            std::uint32_t pc = pending_[i];
            while (true) {
                if (!valid_target(pc)) return false;
                if (p_.is_code(pc) || !visit(pc)) break;
                if (count > kTentativeLimit + 1) return false;
                const Insn insn = decode(*image_.word(pc), pc);
                if (insn.op == Op::Invalid) return false;
                const Flow f = flow(insn.op);
                if (f == Flow::Stop) break;
                if (f == Flow::None) { pc += 4; continue; }
                if (!valid_target(pc + 4)) return false;
                const auto slot = decode(*image_.word(pc + 4), pc + 4).op;
                if (slot == Op::Invalid || has_delay_slot(slot)) return false;
                visit(pc + 4);
                if (f == Flow::Branch || f == Flow::BranchLikely || f == Flow::Jump) {
                    // An external tail jump ends the block, like a call.
                    if (!valid_target(insn.branch_target_of())) {
                        if (f == Flow::Jump) break;
                        return false;
                    }
                    pending_.push_back(insn.branch_target_of());
                }
                if (f == Flow::Jump || f == Flow::JumpRegister) break;
                pc += 8;
            }
        }
        return true;
    }

private:
    void walk(std::uint32_t pc) {
        while (valid_target(pc) && !p_.is_code(pc)) {
            const Insn insn = decode(*image_.word(pc), pc);
            if (insn.op == Op::Invalid) return;
            mark(insn);
            const Flow f = flow(insn.op);
            if (f == Flow::Stop) return;
            if (insn.op == Op::Syscall) p_.entries.insert(pc + 4);
            if (f == Flow::None) { pc += 4; continue; }
            if (valid_target(pc + 4)) mark(decode(*image_.word(pc + 4), pc + 4));
            switch (f) {
            case Flow::Branch:
            case Flow::BranchLikely:
                local(insn.branch_target_of(), pc);
                break;
            case Flow::Jump:
                local(insn.branch_target_of(), pc);
                return;
            case Flow::Call:
                strong(insn.branch_target_of(), true);
                p_.entries.insert(pc + 8);
                break;
            case Flow::CallRegister:
                p_.entries.insert(pc + 8);
                break;
            case Flow::JumpRegister:
                return;
            default:
                break;
            }
            pc += 8;
        }
    }

    void local(std::uint32_t target, std::uint32_t from) {
        if (!valid_target(target)) return;
        if (target <= from) p_.entries.insert(target);
        if (!p_.is_code(target)) queue_.push_back(target);
    }

    void mark(const Insn &insn) {
        auto &op = p_.code[(insn.pc - p_.base) >> 2];
        if (op != Op::Invalid) return;
        op = insn.op;
        if (op == Op::Lui) constants.push_back(insn);
        if (op == Op::Jr && insn.rs() != 31) jumps.push_back(insn);
    }

    const Image &image_;
    Program &p_;
    std::deque<std::uint32_t> queue_;
    std::vector<std::uint32_t> seen_, pending_;
};

void address_constants(const Image &image, const Program &p, Explorer &sites, const auto &candidate) {
    // Only an unreached word can extend a search in a later round.
    std::erase_if(sites.constants, [&](const Insn &lui) {
        const auto pc = lui.pc;
        const bool saved = (lui.rt() >= 16 && lui.rt() <= 23) || lui.rt() == 30;
        std::uint32_t stop = pc + (saved ? 1024 : 160);
        for (std::uint32_t next = pc + 4; next < stop; next += 4) {
            const auto op = p.op(next);
            if (op == Op::Invalid) return false;
            const Insn insn{next, *image.word(next), op};
            if ((insn.op == Op::Addiu || insn.op == Op::Ori) && insn.rs() == lui.rt()) {
                const std::uint32_t high = lui.uimm() << 16;
                candidate(insn.op == Op::Addiu ? high + static_cast<std::uint32_t>(insn.simm()) : high | insn.uimm());
            }
            if (insn.rt() == lui.rt() && insn.op == Op::Lui) break;
            const Flow f = flow(insn.op);
            if (f == Flow::Jump || f == Flow::JumpRegister || f == Flow::Stop) stop = std::min(stop, std::max(pc + 40, next + 8));
        }
        return true;
    });
}

std::uint32_t constant_in(const Image &image, const Program &p, std::uint32_t from, std::uint32_t reg) {
    for (std::uint32_t pc = from - 4; from - pc <= 64 && p.is_code(pc); pc -= 4) {
        const Insn low{pc, *image.word(pc), p.op(pc)};
        if ((low.op != Op::Addiu && low.op != Op::Ori) || low.rt() != reg || low.rs() != reg) continue;
        for (std::uint32_t at = pc - 4; pc - at <= 64 && p.is_code(at); at -= 4) {
            const Insn lui{at, *image.word(at), p.op(at)};
            if (lui.op != Op::Lui || lui.rt() != reg) continue;
            const std::uint32_t high = lui.uimm() << 16;
            return low.op == Op::Addiu ? high + static_cast<std::uint32_t>(low.simm()) : high | low.uimm();
        }
        return 0;
    }
    return 0;
}

std::uint32_t scale_of(const Image &image, const Program &p, std::uint32_t from, std::uint32_t reg) {
    for (std::uint32_t pc = from - 4; from - pc <= 64 && p.is_code(pc); pc -= 4) {
        const Insn insn{pc, *image.word(pc), p.op(pc)};
        if (insn.op == Op::Sll && insn.rd() == reg) return std::clamp<std::uint32_t>(insn.sa(), 2, 6);
    }
    return 2;
}

void computed_branches(const Image &image, const Program &p, const Explorer &sites, const auto &candidate) {
    for (const auto &jr : sites.jumps) {
        const auto pc = jr.pc;
        for (std::uint32_t at = pc - 4; pc - at <= 64 && p.is_code(at); at -= 4) {
            const Insn add{at, *image.word(at), p.op(at)};
            if ((add.op != Op::Addu && add.op != Op::Daddu) || add.rd() != jr.rs()) continue;
            const std::uint32_t regs[2] = {add.rs(), add.rt()};
            for (int i = 0; i < 2; ++i) {
                const std::uint32_t table = constant_in(image, p, at, regs[i]);
                if (!table || (table & 3u) || !image.word(table)) continue;
                const std::uint32_t stride = 1u << scale_of(image, p, at, regs[i ^ 1]);
                std::uint32_t last = table;
                while (last < table + 64 * stride && image.word(last)) {
                    const Flow f = flow(decode(*image.word(last), last).op);
                    if (f == Flow::JumpRegister || f == Flow::Stop) break;
                    last += 4;
                }
                for (std::uint32_t slot = table; slot <= last; slot += stride) candidate(slot);
            }
            break;
        }
    }
}

// Build the static ingress index once per image, not once per switch. Scan all initialized
// text, including cases the weak explorer has not yet reached; a new case must not bypass a guard.
struct IndexedIngress {
    std::map<std::uint32_t, std::vector<Insn>> direct;
    std::set<std::uint32_t> pointers;

    explicit IndexedIngress(const Image &image) {
        const auto [begin, end] = image.text();
        for (std::uint32_t pc = begin; pc < end; pc += 4) {
            const auto word = image.word(pc);
            if (!word) continue;
            const auto insn = decode(*word, pc);
            const auto f = flow(insn.op);
            if (f != Flow::Branch && f != Flow::BranchLikely && f != Flow::Jump && f != Flow::Call) continue;
            const auto target = insn.branch_target_of();
            if (target >= begin && target < end) direct[target].push_back(insn);
        }
        // A literal pointer is an alternate entry even if another direct edge has
        // already registered the address and thus hidden it from Program::weak.
        image.each_word([&](std::uint32_t word) {
            if (!(word & 3u) && word >= begin && word < end) pointers.insert(word);
        });
    }

    bool alternate_entry(const Program &p, std::uint32_t pc, std::uint32_t allowed_branch = 0) const {
        if (p.entries.count(pc) || p.functions.count(pc) || pointers.count(pc)) return true;
        const auto it = direct.find(pc);
        return it != direct.end() && (!allowed_branch || it->second.size() != 1 ||
                                     it->second.front().pc != allowed_branch);
    }
};

std::uint32_t unsigned_bound(const Insn &insn, std::uint32_t index, std::uint32_t offset) {
    return insn.op == Op::Sltiu && insn.rs() == index && insn.rt() == offset && insn.simm() > 0
        ? static_cast<std::uint32_t>(insn.simm()) : 0;
}

// A non-likely guard executes its delay instruction even on the table path.
// Admit only operations whose integer-register destination is known, or which
// have no EE GPR destination at all. In particular do not guess from rt alone.
bool preserves_index(const Insn &slot, std::uint32_t index) {
    switch (slot.op) {
    case Op::Sll: case Op::Srl: case Op::Sra: case Op::Sllv: case Op::Srlv: case Op::Srav:
    case Op::Addu: case Op::Subu: case Op::And: case Op::Or: case Op::Xor: case Op::Nor:
    case Op::Slt: case Op::Sltu: case Op::Daddu: case Op::Dsubu: case Op::Movz: case Op::Movn:
    case Op::Dsll: case Op::Dsrl: case Op::Dsra: case Op::Dsll32: case Op::Dsrl32: case Op::Dsra32:
        return slot.rd() != index;
    case Op::Addiu: case Op::Daddiu: case Op::Slti: case Op::Sltiu: case Op::Andi: case Op::Ori: case Op::Xori: case Op::Lui:
    case Op::Lb: case Op::Lbu: case Op::Lh: case Op::Lhu: case Op::Lw: case Op::Lwu:
    case Op::Lwl: case Op::Lwr: case Op::Ld: case Op::Ldl: case Op::Ldr: case Op::Lq:
    case Op::Mfc0: case Op::Mfc1: case Op::Cfc1: case Op::Qmfc2: case Op::Cfc2:
        return slot.rt() != index;
    case Op::Sb: case Op::Sh: case Op::Sw: case Op::Swl: case Op::Swr:
    case Op::Sd: case Op::Sdl: case Op::Sdr: case Op::Sq: case Op::Lwc1: case Op::Swc1:
    case Op::Lqc2: case Op::Sqc2: case Op::Mtc1: case Op::Ctc1:
    case Op::AddS: case Op::SubS: case Op::MulS: case Op::DivS: case Op::SqrtS:
    case Op::AbsS: case Op::MovS: case Op::NegS: case Op::RsqrtS:
    case Op::AddaS: case Op::SubaS: case Op::MulaS: case Op::MaddS: case Op::MsubS:
    case Op::MaddaS: case Op::MsubaS: case Op::CvtWS: case Op::CvtSW:
    case Op::MaxS: case Op::MinS: case Op::CF: case Op::CEq: case Op::CLt: case Op::CLe:
        return true;
    default:
        return false;
    }
}

std::uint32_t indexed_bound(const Image &image, const Program &p, const IndexedIngress &ingress,
                            const Insn &guard, const Insn &delay, std::uint32_t index, std::uint32_t offset,
                            std::uint32_t taken_table_entry) {
    const auto [text_begin, text_end] = image.text();
    if (guard.pc < text_begin + 4 || p.functions.count(guard.pc) || p.weak.count(guard.pc) ||
        ingress.pointers.count(guard.pc)) return 0;
    for (std::uint32_t pc = guard.pc + 4; pc <= delay.pc; pc += 4)
        if (ingress.alternate_entry(p, pc, pc == taken_table_entry ? guard.pc : 0)) return 0;

    const auto before_word = guard.pc >= text_begin + 8 ? image.word(guard.pc - 8) : std::nullopt;
    const auto bound_word = image.word(guard.pc - 4);
    if (!bound_word || (!before_word && guard.pc != text_begin + 4)) return 0;
    const auto before = before_word ? decode(*before_word, guard.pc - 8) : Insn{};
    const auto bound = decode(*bound_word, guard.pc - 4);
    std::uint32_t count = unsigned_bound(bound, index, offset);
    const bool inline_bound = count != 0;
    if (inline_bound) {
        if (!p.is_code(bound.pc)) return 0;
        // A likely branch can annul the bound, and a call can return here with
        // changed registers. Neither is a valid physical predecessor.
        const auto f = flow(before.op);
        if (f == Flow::BranchLikely || f == Flow::Call || f == Flow::CallRegister) return 0;
    } else {
        // A separate J/delay-slot bound is admissible only when the physically
        // preceding case cannot fall through (including entry into its slot).
        if (before.op != Op::J || bound.op == Op::Invalid || flow(bound.op) != Flow::None ||
            ingress.alternate_entry(p, bound.pc)) return 0;
    }

    const auto it = ingress.direct.find(guard.pc);
    if (it == ingress.direct.end()) {
        if (!inline_bound || p.entries.count(guard.pc)) return 0;
        return count;
    }
    // Multiple incoming branches are common in the retail battle dispatcher.
    // Every taken predecessor must establish the same unsigned bound in its
    // own delay slot. A direct entry into any later instruction was excluded above.
    for (const auto &pred : it->second) {
        const auto f = flow(pred.op);
        if ((f != Flow::Branch && f != Flow::BranchLikely && f != Flow::Jump) ||
            (pred.pc >= guard.pc && pred.pc <= delay.pc) || pred.pc + 4 >= text_end) return 0;
        const auto word = image.word(pred.pc + 4);
        if (!word) return 0;
        const auto n = unsigned_bound(decode(*word, pred.pc + 4), index, offset);
        if (!n || (count && n != count)) return 0;
        count = n;
    }
    return count;
}

// The absolute table tail is shared by fallthrough guards (BEQ/BEQL) and a
// taken BNE around a direct default jump. The bound may come from a remote branch.
std::vector<std::uint32_t> indexed_jump_targets(const Image &image, const Program &p,
                                                const IndexedIngress &ingress, std::uint32_t jr_pc) {
    const auto [text_begin, text_end] = image.text();
    if (jr_pc < 28u || jr_pc > UINT32_MAX - 4u || jr_pc - 28u < text_begin || jr_pc + 4u >= text_end) return {};
    Insn insns[9];
    for (unsigned k = 0; k < 9; ++k) {
        const auto pc = jr_pc - 28u + 4u * k;
        const auto word = image.word(pc);
        if (!word) return {};
        insns[k] = decode(*word, pc);
    }
    const auto &scale = insns[2], &high = insns[3], &low = insns[4], &add = insns[5],
               &load = insns[6], &jump = insns[7], &delay = insns[8];
    const std::uint32_t index = scale.rt(), offset = scale.rd(), base = high.rt();
    if (!index || !offset || !base || index == offset || offset == base || offset == 31) return {};
    if (scale.op != Op::Sll || scale.sa() != 2 || high.op != Op::Lui ||
        low.op != Op::Addiu || low.rs() != base || low.rt() != base) return {};
    if (add.op != Op::Addu || add.rd() != offset ||
        !((add.rs() == offset && add.rt() == base) || (add.rs() == base && add.rt() == offset))) return {};
    if (load.op != Op::Lw || load.rs() != offset || load.simm() != 0 ||
        jump.op != Op::Jr || !jump.rs() || jump.rs() == 31 || jump.rs() != load.rt() ||
        delay.op == Op::Invalid || flow(delay.op) != Flow::None) return {};

    const auto is_guard = [&](const Insn &i) {
        return (i.op == Op::Beq || i.op == Op::Beql) && i.rs() == offset && !i.rt();
    };
    const bool scale_in_slot = is_guard(insns[1]);
    Insn guard = insns[scale_in_slot ? 1 : 0];
    Insn slot = insns[scale_in_slot ? 2 : 1];
    std::uint32_t fallback, taken_table_entry = 0;
    if (is_guard(guard)) {
        if (scale_in_slot && guard.op != Op::Beq) return {};
        fallback = guard.branch_target();
    } else {
        // SLTIU ...; BNE 2f; slot; J default; slot; 2: SLL ...
        // The fallthrough must leave the entire checked block. The BNE's own
        // taken edge is the only permitted direct ingress to the table body.
        if (scale.pc < text_begin + 16 || insns[0].op != Op::J ||
            insns[1].op == Op::Invalid || flow(insns[1].op) != Flow::None) return {};
        const auto branch_word = image.word(scale.pc - 16), slot_word = image.word(scale.pc - 12);
        if (!branch_word || !slot_word) return {};
        guard = decode(*branch_word, scale.pc - 16);
        slot = decode(*slot_word, scale.pc - 12);
        if (guard.op != Op::Bne || guard.rs() != offset || guard.rt() ||
            guard.branch_target() != scale.pc) return {};
        fallback = insns[0].branch_target_of();
        taken_table_entry = scale.pc;
    }
    if (slot.op == Op::Invalid || flow(slot.op) != Flow::None) return {};
    if (guard.op != Op::Beql && !preserves_index(slot, index)) return {};
    for (std::uint32_t pc = guard.pc; pc <= delay.pc; pc += 4)
        if (!p.is_code(pc)) return {};
    if (!p.is_code(fallback) || (fallback >= guard.pc - 4 && fallback <= delay.pc)) return {};
    const auto count = indexed_bound(image, p, ingress, guard, delay, index, offset, taken_table_entry);
    if (!count) return {};

    const std::uint32_t table = (high.uimm() << 16) + static_cast<std::uint32_t>(low.simm());
    const auto end = std::uint64_t(table) + 4u * count;
    // ELF load segments may be RWX even when .rodata and .text are distinct.
    if ((table & 3u) || end > (std::uint64_t{1} << 32) || (table < text_end && end > text_begin)) return {};
    std::vector<std::uint32_t> targets;
    for (std::uint32_t k = 0; k < count; ++k) {
        const auto target = image.word(table + 4u * k);
        if (!target || (*target & 3u) || *target < text_begin || *target >= text_end ||
            (*target >= guard.pc && *target <= delay.pc) || !image.executable(*target)) return {};
        const auto code = image.word(*target);
        if (!code || decode(*code, *target).op == Op::Invalid) return {};
        targets.push_back(*target);
    }
    return targets;
}

void frame_starts(const Image &image, std::uint32_t begin, std::uint32_t end, const auto &candidate) {
    for (std::uint32_t pc = begin + 8; pc < end; pc += 4) {
        const std::uint32_t w = image.word(pc).value_or(0);
        if ((w & 0xFFFF8000u) != 0x27BD8000u && (w & 0xFFFF8000u) != 0x67BD8000u) continue;
        std::uint32_t at = pc - 4;
        while (at > begin + 4 && pc - at < 20 && image.word(at).value_or(1) == 0) at -= 4;
        if (image.word(at).value_or(0) == 0x03E00008u || image.word(at - 4).value_or(0) == 0x03E00008u) candidate(pc);
    }
}

Program analyse_code(const Image &image, const std::vector<std::uint32_t> &extra_entries,
                     const std::set<std::uint32_t> &branch_targets) {
    Program p;
    p.base = UINT32_MAX;
    for (const auto &segment : image.segments()) {
        if (!segment.executable) continue;
        p.base = std::min(p.base, segment.address & ~3u);
        p.end = std::max<std::uint32_t>(p.end, segment.address + static_cast<std::uint32_t>(segment.bytes.size()));
    }
    p.end &= ~3u;
    if (p.end <= p.base) throw std::runtime_error("no executable EE words");
    p.code.resize((p.end - p.base) >> 2);

    Explorer explorer(image, p);
    explorer.strong(image.entry(), true);
    for (const auto &[address, name] : image.symbols()) explorer.strong(address, true);
    for (const std::uint32_t address : extra_entries) explorer.strong(address, true);
    for (const std::uint32_t address : branch_targets) explorer.strong(address, false);
    explorer.drain();

    std::uint32_t text_begin = p.end, text_end = p.base;
    for (std::uint32_t pc = p.base; pc < p.end; pc += 4) {
        if (p.is_code(pc)) {text_begin = pc; break;}
    }
    for (std::uint32_t pc = p.end; pc > p.base; pc -= 4) {
        if (p.is_code(pc - 4)) {text_end = pc; break;}
    }
    if (image.text().second > image.text().first) {
        text_begin = std::min(text_begin, image.text().first);
        text_end = std::max(text_end, image.text().second);
    }

    // Literal pointers and frame starts are properties of the image. After
    // round one every valid one is either registered or permanently rejected.
    // Index by word to keep the original ascending, duplicate-free walk.
    std::vector<bool> candidates(p.code.size());
    const auto candidate = [&](std::uint32_t address) {
        if (address >= text_begin && address < text_end && explorer.valid_target(address))
            candidates[(address - p.base) >> 2] = true;
    };
    frame_starts(image, text_begin, text_end, candidate);
    image.each_word(candidate);
    for (int round = 0; round < 8; ++round) {
        address_constants(image, p, explorer, candidate);
        computed_branches(image, p, explorer, candidate);
        std::size_t added = 0;
        for (std::size_t index = 0; index < candidates.size(); ++index) {
            if (!candidates[index]) continue;
            candidates[index] = false;
            const auto target = p.base + static_cast<std::uint32_t>(index * 4);
            if (p.entries.count(target) || p.rejected.count(target)) continue;
            if (p.is_code(target) || explorer.tentative(target)) {
                explorer.strong(target, false);
                p.weak.insert(target);
                ++added;
            } else {
                p.rejected.insert(target);
            }
        }
        explorer.drain();
        if (!added) break;
    }
    for (const std::uint32_t function : p.functions) p.weak.erase(function);
    return p;
}

}

Program analyse(const Image &image, const std::vector<std::uint32_t> &extra_entries,
                const Search &search) {
    Program program = analyse_code(image, extra_entries, {});
    if (search.indexed_jump_tables.empty() && !search.discover_indexed_jump_tables) return program;
    const IndexedIngress ingress(image);
    std::set<std::uint32_t> targets;
    std::map<std::uint32_t, std::vector<std::uint32_t>> tables;
    for (const auto site : search.indexed_jump_tables) {
        auto proved = indexed_jump_targets(image, program, ingress, site);
        if (proved.empty()) throw std::runtime_error(std::format("unproven indexed jump table at 0x{:08X}", site));
        targets.insert(proved.begin(), proved.end());
        tables.emplace(site, std::move(proved));
    }
    const auto [text_begin, text_end] = image.text();
    // Preserve the production baseline established by the explicitly required
    // tables before looking for additional holes. Already registered targets
    // need no new strong seed: doing so can change weak discovery order and
    // the emitted bodies of unrelated, instrumented guest functions.
    std::size_t translated_targets = targets.size();
    if (translated_targets)
        program = analyse_code(image, extra_entries, targets);
    for (;;) {
        if (search.discover_indexed_jump_tables) {
            for (std::uint32_t pc = text_begin; pc < text_end; pc += 4) {
                if (program.op(pc) != Op::Jr || tables.contains(pc)) continue;
                auto proved = indexed_jump_targets(image, program, ingress, pc);
                if (proved.empty()) continue;
                tables.emplace(pc, std::move(proved));
            }
            // Recheck earlier proofs too: a new analysis must not lose a
            // destination that was already registered in the preceding pass.
            for (const auto &[site, slots] : tables)
                for (const auto target : slots)
                    if (!program.is_code(target) || !program.entries.count(target))
                        targets.insert(target);
        }
        if (targets.size() == translated_targets) break;
        // Strong case entries may reach another switch. Repeat to a fixed point;
        // no runtime fallback, and no partial promotion of a malformed table.
        program = analyse_code(image, extra_entries, targets);
        translated_targets = targets.size();
    }
    for (const auto &[site, proved] : tables) {
        if (indexed_jump_targets(image, program, ingress, site) != proved)
            throw std::runtime_error(std::format("indexed jump table proof changed at 0x{:08X}", site));
        for (const auto target : proved)
            if (!program.is_code(target) || !program.entries.count(target) ||
                (targets.count(target) && program.weak.count(target)))
                throw std::runtime_error(std::format("untranslated indexed jump target at 0x{:08X}", target));
    }
    program.indexed_tables = std::move(tables);
    return program;
}

}
