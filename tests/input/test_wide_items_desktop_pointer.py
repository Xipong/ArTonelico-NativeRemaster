"""Exercise the Items desktop coordinator with widescreen render packets."""
import os
from pathlib import Path

from items_kernel_sources import WIDE_LIST_EXTRAS, desktop_items_source, desktop_list_bodies, wide_list_producers

TESTS = Path(__file__).resolve().parents[1]


def test_native_kernel_and_coordinator(raw_aot, wide_stage, desktop_kernel):
    elf = Path(os.environ['AT1_ELF'])
    bodies = desktop_list_bodies(elf, raw_aot, cancel=True)
    bodies += wide_list_producers(wide_stage, elf)
    endpoints = (TESTS / 'items_source_endpoints.hpp').read_text()
    endpoints=endpoints.replace('void unit_0005(Cpu &c,unsigned e,unsigned d) {','void unit_0005(Cpu &c,unsigned e,unsigned d) {\n if(e==24){caps(c,d);return;}if(e==39){fill(c,d);return;}')
    endpoints=endpoints.replace('if(e==270) {c.pc=c.r[31].w[0];return;}','if(e==270) {if(packet_mode)strip(c,d);else c.pc=c.r[31].w[0];return;}')
    tail = (TESTS / 'items_desktop_fixture.cpp').read_text()
    source = desktop_items_source(tail, bodies, endpoints=endpoints, wide=True)
    desktop_kernel(source, elf, optimized=True, extra=WIDE_LIST_EXTRAS,
                   flags=('-DAT1_TEST_WIDE_PACKETS',))
