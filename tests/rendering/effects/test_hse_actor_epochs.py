
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import os,subprocess
ROOT=Path(__file__).resolve().parents[3]
def test_effect_actor_epochs_and_transitions(tmp_path):
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_hse_owner_epoch.hpp"
#include <cassert>
#include <array>

namespace epochs {
using namespace at1::hse_owner_epoch;
void run(){Ledger<2> ledger;assert(!ledger.current(16).epoch);
auto a=ledger.begin_reset(16);assert(a.epoch&&!ledger.owns(a));assert(ledger.complete_reset(a)&&ledger.owns(a));assert(!ledger.complete_reset(a));
auto b=ledger.begin_reset(16);assert(b.epoch>a.epoch&&!ledger.owns(a)&&!ledger.owns(b));assert(!ledger.complete_reset(a));assert(ledger.complete_reset(b));
auto c=ledger.begin_reset(32);assert(ledger.complete_reset(c));assert(!ledger.begin_reset(48).epoch&&ledger.owns(b)&&ledger.owns(c));
ledger.retire(16);assert(!ledger.owns(b));assert(!ledger.complete_reset(a)&&!ledger.complete_reset(b));
ledger.clear();assert(!ledger.owns(c));auto d=ledger.begin_reset(32);assert(d.epoch>c.epoch&&ledger.complete_reset(d));assert(!ledger.owns(c));
assert(!ledger.begin_reset(0).epoch&&!ledger.complete_reset({})&&!ledger.owns({}));
}
} // namespace epochs

int main(){epochs::run();}
''');exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
