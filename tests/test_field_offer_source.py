"""Retail field-offer list construction must be independent of prior stack contents."""
import hashlib
import os
from pathlib import Path

from items_kernel_sources import run_items_kernel
from items_list_sources import part, wrap


def test_rebuild_field_offer(raw_aot):
    elf = Path(os.environ["AT1_ELF"])
    assert hashlib.sha256(elf.read_bytes()).hexdigest() == "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15"
    unit = (raw_aot / "unit_0079.cpp").read_text()
    fixture = Path(__file__).with_name("field_offer_source.cpp").read_text()
    for name, start, end, digest in (
        ("original_build", 0x2e4758, 0x2e4908, "6f799bd6a86a27277678dbe26b326567af136907a0cdaa5a8f2195afdd8c94aa"),
        ("original_append", 0x2e4fa4, 0x2e4fc4, "569be256dfec93f40c4dba7cc0982fb396ffbc09fac17734aba1ade03dc8705d"),
    ):
        body = part(unit, start, end)
        assert hashlib.sha256(body.encode()).hexdigest() == digest
        fixture += wrap(name, body)
    run_items_kernel(fixture, elf, optimization="-O1", owners=())


def test_offer_plan(raw_aot, monkeypatch):
    monkeypatch.syspath_prepend(str(Path(__file__).resolve().parents[1] / "tools"))
    from native_plan import NativePlan
    from native_ui_plan import ui

    elf = Path(os.environ["AT1_ELF"]).read_bytes()
    for stages in ((), ("screen",)):
        plan = NativePlan()
        receipt = ui(plan, elf, stages=stages)
        target = [event for event in plan.events if event[1] == "002E4758"]
        assert target == [("before", "002E4758", "27BDFFD0", "at1_field_offer.hpp",
                           "ps2::at1_field_offer::begin_choices", "continue", "word:4")]
        assert "native/at1_field_offer.hpp" in receipt["module_sources"]
