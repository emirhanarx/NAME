#!/usr/bin/env python3
"""
measure_all.py — README'nin Performans tablosu için tam benchmark koşucusu.

9 benchmark'ın hepsini (4 sentetik + 5 klasik) hem Pollux hem Python'da
çalıştırır, sonuçların BİREBİR eşleştiğini doğrular, ve hem "ham" (process
başlatma dahil) hem "net" (başlatma çıkarılmış, saf hesaplama) süreleri
raporlar — çünkü Python'un başlatma maliyeti (~11.6ms) Pollux'unkinden
(~1.9ms) çok daha yüksek, bu da kısa benchmark'ları çarpıtabiliyor.

Kullanım:
    python3 measure_all.py --binary /path/to/pollux
"""

import argparse
import subprocess
import time


def best_time(cmd, runs=5, timeout=90):
    best = None
    last_out = ""
    for _ in range(runs):
        t0 = time.perf_counter()
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        except subprocess.TimeoutExpired:
            return None, "TIMEOUT"
        dt = (time.perf_counter() - t0) * 1000
        if r.returncode != 0:
            return None, r.stderr[:200]
        last_out = r.stdout.strip()
        if best is None or dt < best:
            best = dt
    return best, last_out


BENCHES = [
    ("arith(5M iter)", "arith.px", "arith.py"),
    ("fib_iter(90, x5000)", "fib_iter.px", "fib_iter.py"),
    ("TCO sum(1M)", "tco_sum.px", "tco_sum.py"),
    ("fib(30) rekursif", "fib_rec.px", "fib_rec.py"),
    ("ackermann(3,9)", "ackermann.px", "ackermann.py"),
    ("binarytrees(depth=12)", "binarytrees.px", "binarytrees.py"),
    ("levenshtein(x20)", "levenshtein.px", "levenshtein.py"),
    ("nbody(N=1000)", "nbody.px", "nbody.py"),
    ("quicksort(n=10000)", "quicksort.px", "quicksort.py"),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", default="./pollux")
    ap.add_argument("--runs", type=int, default=5)
    args = ap.parse_args()

    # Boş dosyayla saf process-başlatma maliyetini ölç
    with open("/tmp/_empty.px", "w") as f:
        f.write("")
    px_start, _ = best_time([args.binary, "/tmp/_empty.px"], runs=10, timeout=5)
    with open("/tmp/_empty.py", "w") as f:
        f.write("")
    py_start, _ = best_time(["python3", "/tmp/_empty.py"], runs=10, timeout=5)
    print(f"Process başlatma maliyeti — Pollux: {px_start:.1f}ms, Python: {py_start:.1f}ms\n")

    hdr = f"{'Benchmark':<24}{'Pollux ham':<12}{'Python ham':<12}{'Pollux net':<12}{'Python net':<12}{'Esit mi?'}"
    print(hdr)
    print("-" * len(hdr))
    for name, px, py in BENCHES:
        pt, pout = best_time([args.binary, px], runs=args.runs)
        yt, yout = best_time(["python3", py], runs=args.runs)
        pt_s = f"{pt:.1f}" if pt is not None else f"HATA"
        yt_s = f"{yt:.1f}" if yt is not None else f"HATA"
        pn_s = f"{max(0.1, pt - px_start):.1f}" if pt is not None else "-"
        yn_s = f"{max(0.1, yt - py_start):.1f}" if yt is not None else "-"
        match = "EVET" if (pt is not None and yt is not None and pout == yout) else "?"
        print(f"{name:<24}{pt_s:<12}{yt_s:<12}{pn_s:<12}{yn_s:<12}{match}")
        if match != "EVET":
            print(f"    Pollux çıktı: {pout[:100]!r}")
            print(f"    Python çıktı: {yout[:100]!r}")


if __name__ == "__main__":
    main()
