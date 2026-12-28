"""A spatial accelerator must not change authored updates to shared room opacity."""
from pathlib import Path

from native_fixture_build import ROOT, run_native
from retail_render_probe import build_probe, load_stage, retail_inputs


def test_room_appearance_uses_retail_order(tmp_path):
    raw, elf = retail_inputs()
    load_stage('instrument_authored_effect_units').authenticate_elf(elf.read_bytes())
    source = (raw / 'unit_002C.cpp').read_text()
    leaf = load_stage('aot_stage').source_block(source, 0x1B0590, 0x1B0768)
    cop = (ROOT / 'upstream/runtime/core/runtime/src/cop.cpp').read_text()
    # Use the hardware register source the translated VU instructions read.
    funcs = cop[cop.index('std::uint32_t cfc2('):cop.index('bool vu0_busy(')]
    (tmp_path / 'room_appearance_retail.inc').write_text(
        'namespace ps2 { unsigned g_vi24{};\n' + funcs + '\n}\n'
        'void retail_approach(ps2::Cpu &c) {\n' + leaf + '\n}\n')
    binary, _ = build_probe(tmp_path / 'room-appearance', elf,
                            Path(__file__).with_name('room_appearance_order_cpu.cpp'))
    run_native(binary, expect=('PASS authored room opacity order',))
