"""Function starts behind nop padding (_pass_nop_boundaries)."""
from types import SimpleNamespace as NS

from tools.disasm.functions import FunctionDetector


def _starts(jumps, table=()):
    """ret at 0x100F0, nops, code at 0x10100; a known function at 0x10000 and one at 0x10200."""
    data = bytearray(b"\x55" * 0x300)
    data[0xF1:0x100] = b"\x90" * 15
    for i, v in enumerate(table):
        data[0x280 + 4 * i:0x284 + 4 * i] = v.to_bytes(4, "little")
    insn = lambda a, size=1, term=False, jump=None: NS(
        address=a, end_address=a + size, is_terminator=term, jump_target=jump, call_target=None)
    insns = [insn(0x100F0, term=True), insn(0x10100)] + [insn(a, 2, jump=0x10100) for a in jumps]
    det = FunctionDetector.__new__(FunctionDetector)
    det.engine = NS(instructions={i.address: i for i in insns})
    det.image = NS(get_section_data=lambda sec: bytes(data))
    det._candidates = {0x10000: None, 0x10200: None}
    found = []
    det._add_candidate = lambda addr, conf, why: found.append(addr)
    det._pass_nop_boundaries(NS(virtual_addr=0x10000))
    return found


def test_unreached_code_is_a_function():
    assert _starts([]) == [0x10100]


def test_a_loop_head_is_not():
    assert _starts([0x10120]) == []
    assert _starts([0x10020]) == []


def test_a_tail_call_from_another_function():
    assert _starts([0x10240]) == [0x10100]


def test_a_switch_arm_is_not():
    assert _starts([], table=(0x100C0, 0x10100)) == []
