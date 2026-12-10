"""Run both retail shop sale handlers followed by the ordinary Leaf setter."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from aot_slices import block
from native_compilation_fixture import compilation


def test_shop_and_ordinary_wallet_transactions(raw_aot, tmp_path):
    product = compilation('resource', raw=raw_aot)
    cpp = '#include "at1_campaign_source.hpp"\n'
    cpp += (ROOT / 'tests/items_pointer_fixture.cpp').read_text().split('constexpr unsigned R=')[0]
    cpp += r"""
int ready, sold, sounds;
void unit_000F(Cpu& c, unsigned entry, unsigned) {
    check(entry == 289, "shop confirmation state");
    set32(c.r[2], ready);
    c.pc = c.r[31].w[0];
}
void unit_0086(Cpu& c, unsigned entry, unsigned) {
    check(entry == 305 && c.r[4].w[0] == 119, "original inventory adjustment");
    sold -= c.r[5].sw[0];
    c.pc = c.r[31].w[0];
}
void unit_0011(Cpu& c, unsigned entry, unsigned) {
    check(entry == 309 && c.r[4].w[0] == 24, "original wallet sound");
    ++sounds;
    c.pc = c.r[31].w[0];
}
"""
    for owner, name, begin, end in (
        ('unit_006F.cpp', 'wallet', 0x2bfcfc, 0x2bfd50),
        ('unit_0077.cpp', 'shop', 0x2dd2bc, 0x2dd340),
        ('unit_0078.cpp', 'second_shop', 0x2e35c8, 0x2e364c),
    ):
        for variant, source in [('retail', product.original[owner].decode()), ('fixed', product.files[owner].decode())]:
            cpp += f'void {variant}_{name}(Cpu& c, unsigned depth) {{\n{block(source, begin, end)}}}\n'
    cpp += r"""
constexpr unsigned money = 0xa7a7e0, shop_object = 0x1000000, stack = 0x1800000, caller = 0x123450;
using Handler = void (*)(Cpu&, unsigned);

Cpu cpu() {
    Cpu c{};
    c.r[29].w[0] = stack;
    c.r[31].w[0] = caller;
    c.r[28].w[0] = 0xa7ea70;
    c.budget = 1000;
    return c;
}
void sale(Handler handler, unsigned quantity_offset, int state, int expected) {
    Cpu c = cpu();
    ready = state;
    sold = 0;
    sounds = 0;
    c.r[4].w[0] = shop_object;
    st16(shop_object + 1044, 119);
    st16(shop_object + quantity_offset, 2);
    st32(shop_object + quantity_offset - 4, 25);
    handler(c, 0);
    check(c.pc == caller && c.r[29].w[0] == stack, "sale return");
    check(ld32(money) == unsigned(expected) && sold == (ready == 2 ? 2 : 0) && !sounds, "sale settlement");
}
void adjust(Handler handler, int delta, int expected) {
    Cpu c = cpu();
    sounds = 0;
    set32(c.r[4], delta);
    handler(c, 0);
    check(ld32(money) == unsigned(expected) && c.r[2].sw[0] == expected, "wallet balance and return");
    check(c.pc == caller && c.r[29].w[0] == stack && sounds == 1, "wallet completion");
}
int main() {
    constexpr int cap = 9999999;
    for (int second = 0; second <= 1; ++second) {
        Handler stock = second ? retail_second_shop : retail_shop;
        Handler fixed = second ? fixed_second_shop : fixed_shop;
        unsigned offset = 0x10000 + (second ? 13520 : 7904);
        st32(money, cap - 20);
        sale(stock, offset, 2, cap + 30);
        adjust(retail_wallet, -1, cap);  // One Leaf purchase discards 30 Leaf.
        st32(money, cap - 20);
        sale(fixed, offset, 0, cap - 20);
        sale(fixed, offset, 2, cap);
        sale(fixed, offset, 2, cap);
        adjust(fixed_wallet, -1, cap - 1);
        st32(money, cap + 100);  // Pre-fix save; normal spending can cross the ceiling.
        sale(fixed, offset, 2, cap + 100);
        adjust(fixed_wallet, 1, cap + 100);
        adjust(fixed_wallet, -20, cap + 80);
        adjust(fixed_wallet, -100, cap - 20);
        adjust(fixed_wallet, 30, cap);
        st32(money, 25);
        sale(fixed, offset, 2, 75);
        adjust(fixed_wallet, -80, 0);
    }
}
"""
    path, exe = tmp_path / 'wallet.cpp', tmp_path / 'wallet'
    path.write_text(cpp)
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-mavx2',
                    '-Wno-attributes', '-I' + str(ROOT/'native'), '-I' + str(ROOT/'upstream/runtime/runtime/include'),
                    str(path), '-o', str(exe)], check=True, timeout=60)
    subprocess.run([str(exe)], check=True, timeout=10)
