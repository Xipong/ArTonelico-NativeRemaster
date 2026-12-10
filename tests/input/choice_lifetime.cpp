#include "at1_pointer_runtime.hpp"
#include "ps2/cpu.hpp"
#include <stdexcept>
#include <vector>
using namespace ps2::at1_pointer;
void check(bool value, const char *why) { if (!value) throw std::runtime_error(why); }
int main() {
 constexpr unsigned D = 0x10000;
 std::vector<std::uint8_t> ram(D + 0x5abc);
 ChoiceLifetime choice;
 ps2::Cpu cpu{};
 auto enter = [&](unsigned descriptor, int group) {
  cpu.r[4].w[0] = descriptor;
  cpu.r[5].w[0] = group;
  choice.before_instruction(cpu, 0x18bdd0, ram);
  return choice.binding();
 };
 ram[D+1110] = 1;
 check(!enter(D, 0).generation, "adopted unknown active descriptor");
 ram[D+1110] = 0;
 for (int group : {-2, -1, 20}) check(!enter(D, group).generation, "invalid group");
 check(!enter(0, 0).generation && !enter(0x1ffffff, 0).generation, "invalid descriptor");
 auto first = enter(D, 19);
 check(first.descriptor == D && first.group == 19 && first.generation, "guest setup");
 ram[D+1110] = 1;
 check(enter(D, 19) == first, "repeated active setup changed generation");
 cpu.r[5].w[0] = D+4;
 choice.before_instruction(cpu, 0x195d74, ram);
 check(choice.binding() == first, "unrelated parser invalidated live descriptor");
 cpu.r[17].w[0] = D;
 choice.before_instruction(cpu, 0x18c0a8, ram);
 check(choice.binding() == first, "active native result lost lifetime");
 check(!enter(D, 0).generation, "adopted active group change");
 ram[D+1110] = 0;
 auto second = enter(D, 0);
 check(second.generation > first.generation, "same-address lifetime reused generation");
 cpu.r[5].w[0] = D;
 choice.before_instruction(cpu, 0x195d74, ram);
 check(!choice.binding().generation, "parser rewrite kept lifetime");
 auto third = enter(D, 0);
 choice.before_instruction(cpu, 0x18c0a8, ram);
 check(!choice.binding().generation, "native close kept lifetime");
 auto fourth = enter(D, 0);
 choice.reset();
 check(!choice.binding().generation && enter(D, 0).generation > fourth.generation &&
       fourth.generation > third.generation, "rewind reused lifetime");
}
