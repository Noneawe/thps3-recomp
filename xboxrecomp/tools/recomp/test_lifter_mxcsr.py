"""stmxcsr / ldmxcsr must reach the runtime's helpers through lift_instruction (tests/mxcsr checks the helpers)."""

from tools.recomp.lifter import Instruction, Lifter, Operand


def _lift(mnemonic):
    insn = Instruction(0x1000, 5, mnemonic, "dword ptr [esp + 0x10]", "")
    insn.operands = [Operand(type="mem", mem_base="esp", mem_disp=0x10, mem_size=4)]
    return Lifter().lift_instruction(insn)


def test_stmxcsr():
    assert _lift("stmxcsr") == ["MEM32(esp + 0x10) = recomp_stmxcsr(); /* stmxcsr dword ptr [esp + 0x10] */"]


def test_ldmxcsr():
    assert _lift("ldmxcsr") == ["recomp_ldmxcsr(MEM32(esp + 0x10)); /* ldmxcsr dword ptr [esp + 0x10] */"]
