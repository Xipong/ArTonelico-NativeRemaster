"""Exercise the navigation CLI against the checked-in retail ELF."""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import native_plan  # noqa: E402


def test_native_plan_navigation_reads_real_owner_chain_and_containing_range(tmp_path):
    elf = ROOT / 'game-data/boot.elf'
    command = [sys.executable, ROOT / 'tools/native_plan.py', '--elf', elf]
    def query(pc, *extra):
        result = subprocess.run([*command,'--pc',pc,*extra], check=True,
                                capture_output=True,text=True,cwd=tmp_path)
        return [line.split('\t') for line in result.stdout.splitlines()]
    from aot_stage import NATIVE_STAGES, require_retail_elf
    image = require_retail_elf(elf.read_bytes())

    def emitted(through):
        stages = NATIVE_STAGES[:NATIVE_STAGES.index(through) + 1]
        encoded, _, _ = native_plan.plan_for(stages, image, stages=stages)
        return [line.split('\t') for line in encoded.decode().splitlines()[1:]]

    text_rows = emitted('text')
    chains = {}
    for row in text_rows:
        chains.setdefault(row[1], []).append(row)
    chain_pc, chain = next((pc, chain) for pc, chain in chains.items() if len(chain) > 1)
    assert query(chain_pc, '--through', 'text') == chain

    resource_rows = emitted('resource')
    entries = {row[1] for row in resource_rows if row[0] == 'replace'}
    region = next(row for row in resource_rows if row[0] == 'range' and
                  row[1] in entries and int(row[2], 16) - int(row[1], 16) > 4)
    interior_pc = f'{int(region[1], 16) + 4:08X}'
    interior = query(interior_pc, '--through', 'resource')
    assert region in interior
    entry_rows = [row for row in resource_rows if row[0] != 'range' and row[1] == region[1]]
    assert [row for row in interior if row[0] != 'range' and row[1] == region[1]] == entry_rows
    assert interior == sorted(interior, key=resource_rows.index)

    full_rows = emitted(NATIVE_STAGES[-1])
    owner = next(row for row in full_rows if row[0] == 'owner' and
                 int(row[-1].removeprefix('end:'), 16) - int(row[1], 16) > 4)
    owner_rows = query(f'{int(owner[1],16) + 4:08X}')
    assert owner in owner_rows
    assert owner_rows == sorted(owner_rows, key=full_rows.index)

    missing_pc = next(f'{pc:08X}' for pc in range(0x100000, 0x100100, 4)
                      if f'{pc:08X}' not in chains)
    missing = subprocess.run([*command,'--pc',missing_pc,'--through','text'],
                             capture_output=True,text=True,cwd=tmp_path)
    assert missing.returncode == 1 and 'later source transforms are not queried' in missing.stderr
    assert not list(tmp_path.iterdir())
