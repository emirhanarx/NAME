#!/usr/bin/env python3
# karsilastir.py — Pollux vs Python benchmark karşılaştırıcı
#
# Kullanım:
#   python3 karsilastir.py                    # ./pollux varsayar
#   python3 karsilastir.py /yol/pollux 5      # binary yolu + tekrar sayısı

import os, re, subprocess, sys, tempfile, time

POLLUX  = sys.argv[1] if len(sys.argv) > 1 else "./pollux"
RUNS    = int(sys.argv[2]) if len(sys.argv) > 2 else 5
TIMEOUT = 180

BENCHMARKS = {}

BENCHMARKS["arith_5M"] = {
    "py": '''
import time
t0 = time.monotonic()
toplam = 0
i = 0
while i < 5000000:
    toplam = toplam + i
    i = i + 1
t1 = time.monotonic()
print(f"__ms={(t1-t0)*1000:.3f}")
print(f"__result={toplam}")
''',
    "px": '''
import time
let t0 = time.monotonic()
let toplam = 0
let i = 0
while i < 5000000 {
    toplam = toplam + i
    i = i + 1
}
let t1 = time.monotonic()
print("__ms=" + str((t1 - t0) * 1000.0))
print("__result=" + str(toplam))
'''
}

BENCHMARKS["fib_rec_30"] = {
    "py": '''
import time
def fib(n):
    if n <= 1:
        return n
    return fib(n-1) + fib(n-2)
t0 = time.monotonic()
r = fib(30)
t1 = time.monotonic()
print(f"__ms={(t1-t0)*1000:.3f}")
print(f"__result={r}")
''',
    "px": '''
import time
fn fib(n) {
    if n <= 1 { ret n }
    ret fib(n-1) + fib(n-2)
}
let t0 = time.monotonic()
let r = fib(30)
let t1 = time.monotonic()
print("__ms=" + str((t1 - t0) * 1000.0))
print("__result=" + str(r))
'''
}

BENCHMARKS["fib_iter_90x5000"] = {
    "py": '''
import time
def fib_iter(n):
    a = 0
    b = 1
    i = 0
    while i < n:
        tmp = a + b
        a = b
        b = tmp
        i = i + 1
    return a
t0 = time.monotonic()
r = 0
k = 0
while k < 5000:
    r = fib_iter(90)
    k = k + 1
t1 = time.monotonic()
print(f"__ms={(t1-t0)*1000:.3f}")
print(f"__result={r}")
''',
    "px": '''
import time
fn fib_iter(n) {
    let a = 0
    let b = 1
    let i = 0
    let tmp = 0
    while i < n {
        tmp = a + b
        a = b
        b = tmp
        i = i + 1
    }
    ret a
}
let t0 = time.monotonic()
let r = 0
let k = 0
while k < 5000 {
    r = fib_iter(90)
    k = k + 1
}
let t1 = time.monotonic()
print("__ms=" + str((t1 - t0) * 1000.0))
print("__result=" + str(r))
'''
}

BENCHMARKS["tco_sum_1M"] = {
    "py": '''
import sys, time
sys.setrecursionlimit(2000000)
def s(n, acc):
    if n == 0:
        return acc
    return s(n-1, acc+n)
t0 = time.monotonic()
try:
    r = s(1000000, 0)
    t1 = time.monotonic()
    print(f"__ms={(t1-t0)*1000:.3f}")
    print(f"__result={r}")
except RecursionError as e:
    print(f"__ms=0")
    print(f"__result=RecursionError")
''',
    "px": '''
import time
fn s(n, acc) {
    if n == 0 { ret acc }
    ret s(n - 1, acc + n)
}
let t0 = time.monotonic()
let r = s(1000000, 0)
let t1 = time.monotonic()
print("__ms=" + str((t1 - t0) * 1000.0))
print("__result=" + str(r))
'''
}


def run_once(cmd, cwd, timeout=TIMEOUT):
    t0 = time.perf_counter()
    try:
        p = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return None, None, "TIMEOUT"
    wall = (time.perf_counter() - t0) * 1000.0
    if p.returncode != 0:
        return wall, None, f"EXIT {p.returncode}: {(p.stderr or '').strip()[:120]}"
    m = re.search(r"__ms=([0-9.]+)", p.stdout)
    internal = float(m.group(1)) if m else None
    return wall, internal, None


def bench_one(name, code, ext, cmd_base, tmpdir, runs):
    path = os.path.join(tmpdir, f"{name}.{ext}")
    with open(path, "w") as f:
        f.write(code.strip() + "\n")
    cmd = cmd_base + [path]
    walls, internals = [], []
    err = None
    for _ in range(runs):
        w, i, e = run_once(cmd, tmpdir)
        if e:
            err = e
            break
        walls.append(w)
        if i is not None:
            internals.append(i)
    if err:
        return None, None, err
    return min(walls), (min(internals) if internals else None), None


def fmt(x):
    return f"{x:.1f}" if x is not None else "-"


def main():
    if POLLUX != "pollux" and not os.path.exists(POLLUX):
        print(f"UYARI: '{POLLUX}' bulunamadı. Önce derle:", file=sys.stderr)
        print("  g++ -std=c++17 -O2 value.cpp opcode.cpp vm.cpp pollux_main.cpp -o pollux",
              file=sys.stderr)
    tmpdir = tempfile.mkdtemp(prefix="pollux_bench_")
    print(f"Pollux : {POLLUX}")
    print(f"Python : {sys.executable}  ({sys.version.split()[0]})")
    print(f"Tekrar : {RUNS} (en iyi süre alınır)")
    print(f"Dizin  : {tmpdir}")
    print()

    header = f"{'benchmark':<22} {'P.ham':>9} {'Py.ham':>9} {'P.net':>9} {'Py.net':>9}"
    print(header)
    print("-" * len(header))

    for name, spec in BENCHMARKS.items():
        pw, pi, pe = bench_one(name, spec["px"], "px", [POLLUX], tmpdir, RUNS)
        yw, yi, ye = bench_one(name, spec["py"], "py", [sys.executable], tmpdir, RUNS)

        p_wall = "HATA" if pe else fmt(pw)
        y_wall = "HATA" if ye else fmt(yw)
        p_int  = (pe[:8] if pe else fmt(pi))
        y_int  = (ye[:8] if ye else fmt(yi))

        print(f"{name:<22} {p_wall:>9} {y_wall:>9} {p_int:>9} {y_int:>9}")

    print()
    print("ham  = toplam gerçek süre, process başlatma dahil (ms)")
    print("net  = programın kendi içinde ölçtüğü süre, başlatma hariç (ms)")
    print()
    print(f"Üretilen dosyalar: {tmpdir}")


if __name__ == "__main__":
    main()
