"""Fit the emulator's cycle costs (profile "cpu" "cost") to phone benchmarks.

python -m tools.calibrate_cpu [--write]

Runs BENCH.GO1 (apps/card_bench.c) and TLSBENCH.GO1 (bench/tls_bench.c of
https://github.com/mathyber/klavisch-browser, built there) on an
ARMv4T model (Unicorn TI925T) with the original PS in NOR, counts the cost
features of every executed instruction (emulator/cpu_cost.py) between the
programs' api->ms() calls, and fits the feature weights and the clock so that
the predicted times match the times measured on the phone (PHONE below).
The emulator then uses cycles_per_ms = the lowest fitted clock over all tests,
so no test runs faster than on the phone. --write stores the result in the
profile."""
import argparse
import glob
import json
import math
import statistics
import struct
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_MODE_BIG_ENDIAN, UC_HOOK_BLOCK, UC_HOOK_CODE
from unicorn.arm_const import (UC_CPU_ARM_TI925T, UC_ARM_REG_CPSR, UC_ARM_REG_SP, UC_ARM_REG_LR,
                               UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2)

from emulator.firmware import ROOT
from emulator import cpu_cost

PROFILE = ROOT/'emulator/profiles/b220-l7a.json'

# Measured on the phone. Seconds per batch: the work between two api->ms()
# calls of one test (see apps/card_bench.c and klavisch-browser's bench/tls_bench.c).
PHONE = {
    # BENCH.GO1 2026-11-14: int 1411k rounds/s, copy 4584 KB/s.
    'int': 1/1411.0,                   # 1000 rounds
    'copy': 8/4584.0,                  # 8 KB
    # BENCH.GO1 version 2 (firmware code from NOR); None = not measured yet.
    'fstr': None,                      # 1000 characters: 1/(k chars/s)
    'fstrf': None,                     # 2400 characters: 2.4/(k chars/s)
    'fcopy': None,                     # 4 KB: 4/(KB/s)
    'fsmall': None,                    # 100 calls: 0.1/(k calls/s)
    # TLSBENCH.GO1 2026-11-29, ms per operation.
    'p256_verify': 2.700, 'p384_verify': 12.000, 'rsa2048_verify': 0.600,
    'x25519': 0.310, 'aes_ctr_16k': 0.460, 'ghash_16k': 0.230, 'chacha_poly_16k': 0.120,
}
BENCH_TESTS = ['int', 'copy', 'heap', 'fstr', 'fstrf', 'fcopy', 'fsmall']
TLS_STEPS = ['p256_verify', 'p384_verify', 'rsa2048_verify', 'rsa4096_verify', 'x25519', 'p256_mul',
             'p384_mul', 'sha256_16k', 'aes_ctr_16k', 'ghash_16k', 'chacha_poly_16k', 'p384_verify_browser']

BASE, STUB, STACK, RET = 0x04100000, 0x04f00000, 0x04e00000, 0x04f10000
MS = 15  # index of api->ms in Go1Api


def run(program, messages, ms_divisor=200):
    """Feature totals at each api->ms() call while go1_main handles messages."""
    if program[:4] != b'GO1N':
        raise ValueError('Not a GO1N program')
    _, _, size, bss, entry, count = struct.unpack('>HHIIII', program[4:24])
    image = bytearray(program[32:32+size]+bytes(bss))
    for i in range(count):
        offset = struct.unpack_from('>I', program, 32+size+4*i)[0]
        struct.pack_into('>I', image, offset, struct.unpack_from('>I', image, offset)[0]+BASE)
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM | UC_MODE_BIG_ENDIAN)
    uc.ctl_set_cpu_model(UC_CPU_ARM_TI925T)
    uc.mem_map(0, 0x800000)
    uc.mem_write(0, next((ROOT/'analysis/extracted').glob('SC*.bin')).read_bytes())
    uc.mem_map(0x04000000, 0x1000000)
    uc.mem_write(BASE, bytes(image))
    api = STUB+0x800
    uc.mem_write(api, struct.pack('>64I', 1, 4*64, *[STUB+4*i+1 for i in range(2, 64)]))
    uc.mem_write(STUB, b'\x47\x70'*0x400)  # bx lr
    uc.mem_write(RET, b'\x47\x70')
    total, snapshots, cache = {}, [], {}
    executed = [0]
    heap = [0x04400000]

    def block(uc, address, length, _):
        if STUB <= address < STUB+0x1000:
            return
        thumb = bool(uc.reg_read(UC_ARM_REG_CPSR) & 0x20)
        key = (address, length, thumb)
        found = cache.get(key)
        if found is None:
            code = bytes(uc.mem_read(address, length+4))
            found, at = {}, 0
            while at < length:
                one, step = cpu_cost.features(code[at:at+4], address+at, thumb)
                for k, v in one.items():
                    found[k] = found.get(k, 0)+v
                found['instructions'] = found.get('instructions', 0)+1
                at += step
            cache[key] = found
        for k, v in found.items():
            total[k] = total.get(k, 0)+v
        executed[0] += found['instructions']

    def stub(uc, address, size, _):
        index, result = (address-STUB)//4, 0
        if index == MS:
            snapshots.append(dict(total))
            result = int(executed[0]//ms_divisor)
        elif index == 2:  # alloc
            result = heap[0]
            heap[0] += (uc.reg_read(UC_ARM_REG_R0)+7) & ~7
        elif index == 11:  # heap_free
            result = 0x100000
        elif index == 12:  # screen
            result = 0x04800000
        elif index == 14:  # timer
            result = 7
        uc.reg_write(UC_ARM_REG_R0, result)
    uc.hook_add(UC_HOOK_BLOCK, block)
    uc.hook_add(UC_HOOK_CODE, stub, begin=STUB, end=STUB+0x400)
    for message in messages:
        uc.reg_write(UC_ARM_REG_SP, STACK)
        uc.reg_write(UC_ARM_REG_LR, RET | 1)
        uc.reg_write(UC_ARM_REG_R0, api)
        uc.reg_write(UC_ARM_REG_R1, message)
        uc.reg_write(UC_ARM_REG_R2, 7)
        uc.reg_write(UC_ARM_REG_CPSR, 0x2d3)  # SVC, big-endian data
        uc.emu_start(BASE+entry, RET, count=10**10)
    return snapshots


def difference(a, b):
    return {k: v-a.get(k, 0) for k, v in b.items() if v-a.get(k, 0)}


def bench_batches(program):
    """Features of one batch of each BENCH test: the runs of identical
    differences between consecutive ms() calls, in test order."""
    snapshots = run(program, [0xf021])
    steps = [difference(a, b) for a, b in zip(snapshots, snapshots[1:])]
    runs = []
    for step in steps:
        if runs and runs[-1][0] == step:
            runs[-1][1] += 1
        else:
            runs.append([step, 1])
    runs = [r[0] for r in runs if r[1] >= 5]
    if len(runs) != len(BENCH_TESTS):
        raise ValueError(f'Expected {len(BENCH_TESTS)} BENCH tests, found {len(runs)}')
    return dict(zip(BENCH_TESTS, runs))


def tls_steps(program):
    snapshots = run(program, [0xf021]+[0xf020]*len(TLS_STEPS))
    return {name: difference(snapshots[2*i], snapshots[2*i+1]) for i, name in enumerate(TLS_STEPS)}


FREE = ['fetch_thumb_ram', 'fetch_arm_ram', 'data_ram', 'fetch_thumb_flash', 'fetch_arm_flash', 'data_flash']


def spread(weights, observations):
    """Standard deviation of log(clock) over the tests and the clock per test."""
    clocks = [cpu_cost.cycles(f, weights)/seconds for f, seconds in observations.values()]
    logs = [math.log(c) for c in clocks]
    return statistics.pstdev(logs), clocks


def fit(observations, free):
    """Coordinate search of the free weights (cycles, 1..16, internal = 1)."""
    cost = dict(fetch_thumb_ram=2.0, fetch_arm_ram=3.0, data_ram=2.0, internal=1.0)
    for name in free:
        cost.setdefault(name, cost[name.replace('flash', 'ram')])
    weights = cpu_cost.parameters(cost)
    best, _ = spread(weights, observations)
    step = 1.0
    while step >= 1/16:
        better = False
        for name in free:
            for delta in (step, -step):
                trial = dict(weights)
                trial[name] = min(16.0, max(1.0, trial[name]+delta))
                score, _ = spread(trial, observations)
                if score < best-1e-9:
                    weights, best, better = trial, score, True
        if not better:
            step /= 2
    return weights, best


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bench', type=Path, help='BENCH.GO1; default: build apps/card_bench.c')
    parser.add_argument('--tls', type=Path, default=ROOT.parent/'klavisch-browser/build/TLSBENCH.GO1',
                        help='TLSBENCH.GO1 (default: klavisch-browser next to this repository, python -m tools.build_tls_bench there)')
    parser.add_argument('--write', action='store_true', help='Store the fitted costs in the profile')
    args = parser.parse_args()
    if args.bench:
        bench = args.bench.read_bytes()
    else:
        from .build_native_app import compile_native
        bench = compile_native(ROOT/'apps/card_bench.c')
    if not args.tls.exists():
        parser.error(f'{args.tls} is missing: build it in klavisch-browser (python -m tools.build_tls_bench)')
    tls = args.tls.read_bytes()
    features = {**bench_batches(bench), **tls_steps(tls)}
    observations = {name: (features[name], seconds) for name, seconds in PHONE.items() if seconds}
    flash_measured = any(PHONE[k] for k in ('fstr', 'fstrf', 'fcopy', 'fsmall'))
    free = [n for n in FREE if 'flash' not in n or flash_measured]
    weights, score = fit(observations, free)
    weights = {k: round(v*4)/4 for k, v in weights.items()}
    score, clocks = spread(weights, observations)
    cycles_per_ms = int(min(clocks)/1000)
    print(f'free weights: {free}; log spread {score:.3f}')
    print(json.dumps({k: v for k, v in weights.items() if k in free or k == 'internal'}, indent=1))
    print(f'cycles_per_ms {cycles_per_ms} (fit clock {statistics.geometric_mean(clocks)/1e6:.1f} MHz)')
    print(f'{"test":18} {"instr":>10} {"phone s":>9} {"emulator s":>10} {"emu/phone":>9}')
    for name, (found, seconds) in observations.items():
        emulated = cpu_cost.cycles(found, weights)/(cycles_per_ms*1000)
        print(f'{name:18} {int(found["instructions"]):>10} {seconds:>9.4f} {emulated:>10.4f} {emulated/seconds:>9.3f}')
    for name in sorted(set(features)-set(observations)):
        found = features[name]
        print(f'{name:18} {int(found["instructions"]):>10} {"-":>9} {cpu_cost.cycles(found, weights)/(cycles_per_ms*1000):>10.4f}')
    if args.write:
        profile = json.loads(PROFILE.read_text(encoding='utf-8'))
        cpu = profile['cpu']
        cpu['cycles_per_ms'] = cycles_per_ms
        cpu['cost'] = {k: weights[k] for k in ['internal', *FREE] if k in free or k == 'internal'}
        PROFILE.write_text(json.dumps(profile, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
        print('written', PROFILE)


if __name__ == '__main__':
    main()
