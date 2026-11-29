"""Cycle cost of one guest instruction, for guest time (profile "cpu" "cost").

The B220 core (SC6600L) is an ARMv4T without caches on a 16-bit memory bus,
so speed depends far more on memory traffic than on the instruction count:
the phone runs a Thumb register loop at ~14 M instructions/s but ARM BearSSL
code at ~5 M. A cost is a sum of features, each weighted by a profile
parameter (cycles):

  fetch_<mode>_<region>  one instruction fetch (ARM is two 16-bit accesses);
                         a taken branch refills the pipeline with two more
                         (conditional: backward counts as taken, forward half)
  data_<region>          one 16-bit data access (a word or an LDM/STM register
                         is two); PC-relative literals are read from the code
                         region, everything else is taken as RAM
  internal               ARM7TDMI internal cycles: +1 per load, +1 for a
                         register-specified shift, MUL +4, long multiply +5

Regions: flash (NOR, the firmware), ram (external RAM, programs and the JVM),
sram (on-chip). The parameters were fitted to BENCH.GO1 and TLSBENCH.GO1
results measured on the phone (tools/calibrate_cpu.py)."""
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, CS_MODE_BIG_ENDIAN
from capstone.arm import (ARM_OP_REG, ARM_OP_MEM, ARM_REG_PC, ARM_CC_AL, ARM_CC_INVALID,
                          ARM_SFT_ASR_REG, ARM_SFT_LSL_REG, ARM_SFT_LSR_REG, ARM_SFT_ROR_REG)

REGIONS = ('flash', 'ram', 'sram')
REGISTER_SHIFTS = (ARM_SFT_ASR_REG, ARM_SFT_LSL_REG, ARM_SFT_LSR_REG, ARM_SFT_ROR_REG)
_MD = {}


def region(address):
    if address < 0x01000000:
        return 'flash'
    if 0x40000000 <= address < 0x40010000:
        return 'sram'
    return 'ram'


def _disassembler(thumb):
    md = _MD.get(thumb)
    if md is None:
        md = _MD[thumb] = Cs(CS_ARCH_ARM, (CS_MODE_THUMB if thumb else CS_MODE_ARM) | CS_MODE_BIG_ENDIAN)
        md.detail = True
    return md


def features(code, address, thumb):
    """Features of the instruction at address (code: its first 4 bytes).

    Returns (features dict, size in bytes as the emulator counts it)."""
    mode = 'thumb' if thumb else 'arm'
    place = region(address)
    fetch = f'fetch_{mode}_{place}'
    result = {fetch: 1.0}
    if thumb and len(code) >= 2:
        half = code[0] << 8 | code[1]
        # ARMv4T Thumb BL is two 16-bit instructions: prefix, then the branch.
        if half & 0xf800 == 0xf000:
            return result, 2
        if half & 0xf800 in (0xf800, 0xe800):
            result[fetch] += 2
            return result, 2
    try:
        insn = next(_disassembler(thumb).disasm(bytes(code), address, 1))
    except StopIteration:
        return result, 2 if thumb else 4
    name = insn.mnemonic.split('.')[0]
    operands = insn.operands
    registers = [op.reg for op in operands if op.type == ARM_OP_REG]
    loads = data = 0
    data_place = 'ram'
    writes_pc = False
    if name in ('push', 'pop') or name[:3] in ('ldm', 'stm'):
        count = len(registers) - (0 if name in ('push', 'pop') else 1)
        load = name == 'pop' or name.startswith('ldm')
        data = 2*max(count, 1)
        loads = 1 if load else 0
        writes_pc = load and ARM_REG_PC in registers
    elif name.startswith(('ldr', 'str')):
        suffix = name[3:]
        data = 1 if ('b' in suffix or 'h' in suffix) else 2
        load = name.startswith('ldr')
        loads = 1 if load else 0
        memory = [op for op in operands if op.type == ARM_OP_MEM]
        if memory and memory[0].mem.base == ARM_REG_PC:
            data_place = place  # literal pool next to the code
        writes_pc = load and bool(registers) and registers[0] == ARM_REG_PC
    elif name in ('b', 'bl', 'bx', 'blx') or (name.startswith('b') and len(name) == 3 and name not in ('bic',)):
        writes_pc = True
    elif registers and registers[0] == ARM_REG_PC and name not in ('cmp', 'cmn', 'tst', 'teq'):
        writes_pc = True
    internal = loads
    if name.startswith(('mul', 'mla')):
        internal += 4
    elif name.startswith(('umull', 'smull', 'umlal', 'smlal')):
        internal += 5
    if not thumb:
        internal += sum(1 for op in operands if op.type == ARM_OP_REG and op.shift.type in REGISTER_SHIFTS)
    elif name.startswith(('lsl', 'lsr', 'asr', 'ror')) and len(operands) == 2 and len(registers) == 2:
        internal += 1
    if data:
        result[f'data_{data_place}'] = float(data)
    if internal:
        result['internal'] = float(internal)
    if writes_pc:
        taken = 1.0
        if insn.cc not in (ARM_CC_AL, ARM_CC_INVALID):
            target = operands[0].imm if operands and operands[0].type not in (ARM_OP_REG, ARM_OP_MEM) else None
            taken = 1.0 if target is not None and target <= address else 0.5
        result[fetch] += 2*taken
    return result, insn.size


def parameters(cost):
    """Profile "cost" -> weight per feature; a missing region falls back to ram."""
    weights = {'internal': float(cost.get('internal', 1))}
    for place in REGIONS:
        for mode in ('thumb', 'arm'):
            key = f'fetch_{mode}_{place}'
            weights[key] = float(cost.get(key, cost[f'fetch_{mode}_ram']))
        key = f'data_{place}'
        weights[key] = float(cost.get(key, cost['data_ram']))
    return weights


def cycles(found, weights):
    return sum(weights[k]*v for k, v in found.items() if k in weights)
