"""Build TLSBENCH.GO1 (apps/tls_bench.c): BearSSL timings on the phone, with
the same BearSSL build flags as BROWSER.GO1 (tools/build_browser.py)."""
import argparse
from pathlib import Path

from .build_browser import BEARSSL, FLAGS, ROOT
from .build_native_app import compile_native

SOURCE = ROOT/'apps/tls_bench.c'


def build():
    libraries = sorted(str(p) for p in (BEARSSL/'src').rglob('*.c')) + [str(ROOT/'apps/browser/p384.c')]
    includes = [ROOT/'apps/browser/libc', BEARSSL/'inc', BEARSSL/'src']
    return compile_native(SOURCE, includes=includes, libraries=libraries, library_flags=FLAGS)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, default=ROOT/'analysis/TLSBENCH.GO1')
    args = parser.parse_args()
    program = build()
    args.out.write_bytes(program)
    print(f'{args.out}: {len(program)} bytes')


if __name__ == '__main__':
    main()
