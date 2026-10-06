#!/usr/bin/env python3
"""
run_tests.py — Pollux C++ test suite runner.

Eski "batch komutları" yerine geçer. Her test_*.cpp dosyasını izole bir
dizinde, benzersiz binary isimleriyle derler ve çalıştırır — böylece daha
önce yaşanan "aynı isimli binary'nin üstüne yazılması / eski binary'nin
çalışması" gibi kalıntı sorunları oluşmaz.

ÖNEMLİ — flaky test tespiti: bazı testler (örn. test_struct.cpp) refcount
yönetimindeki bir bug yüzünden NON-DETERMİNİSTİK olarak çöküyor (~%50
oranında). Bu yüzden her test PASS görünse bile varsayılan olarak
--repeat kere tekrar çalıştırılır; sonuçlar arasında tutarsızlık varsa
"FLAKY" olarak işaretlenir — tek seferlik yeşil sonuca güvenilmez.

Kullanım:
    python3 run_tests.py                    # tüm test_*.cpp, her biri 5 kez
    python3 run_tests.py --repeat 20         # flaky testleri daha güvenilir yakalamak için
    python3 run_tests.py --only test_struct  # tek dosya
    python3 run_tests.py --jobs 4            # paralel derleme
    python3 run_tests.py --known-broken skip # eski stack-VM API testlerini atla (varsayılan)
"""

import argparse
import glob
import os
import subprocess
import sys
import tempfile
import shutil
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
OBJ_FILES = ["value.cpp", "opcode.cpp", "vm.cpp"]

# Eski stack-VM API'sini (CodeObject::emit, kaldırılmış) kullanan, register
# VM'e hiç taşınmamış dosyalar. Bunlar hiçbir zaman derlenmeyecek — build
# hatası olarak değil, "bilinen/beklenen" olarak raporlanır.
# NOT: test_rvm.cpp buradan çıkarıldı — artık portlandı ve geçiyor.
KNOWN_STALE = {
    "test_rcompiler_single": "bağımsız bir suite değil — komut satırı argümanı "
                              "(`./bin_test_rcompiler_single <test_adı>`) bekleyen "
                              "tek-test-çalıştırma yardımcı aracı, bu runner'la uyumsuz",
}


def find_test_files(only=None):
    files = sorted(glob.glob(os.path.join(HERE, "test_*.cpp")))
    names = [os.path.splitext(os.path.basename(f))[0] for f in files]
    if only:
        names = [n for n in names if only in n]
    return names


def build_core_objects(workdir):
    """value.cpp/opcode.cpp/vm.cpp'yi BİR KEZ .o'ya derle — her test dosyası
    için sıfırdan yeniden derlemek (18 dosya × tam VM derlemesi) hem çok
    yavaş hem de paralel --jobs ile kaynak tükenmesine yol açıyordu."""
    objs = []
    for src in OBJ_FILES:
        obj = os.path.join(workdir, os.path.splitext(src)[0] + ".o")
        cmd = ["g++", "-std=c++17", "-O2", "-c", os.path.join(HERE, src), "-o", obj]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            print(f"ÇEKİRDEK DERLEME HATASI ({src}):\n{r.stderr}")
            sys.exit(1)
        objs.append(obj)
    return objs


def compile_test(name, workdir, core_objs):
    src = os.path.join(HERE, f"{name}.cpp")
    binpath = os.path.join(workdir, f"bin_{name}")
    cmd = ["g++", "-std=c++17", "-O2"] + core_objs + [src, "-o", binpath]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        return None, r.stderr
    return binpath, None


def run_once(binpath, timeout=15):
    try:
        r = subprocess.run([binpath], capture_output=True, text=True, timeout=timeout)
        return {"rc": r.returncode, "out": r.stdout, "err": r.stderr, "timeout": False}
    except subprocess.TimeoutExpired:
        return {"rc": None, "out": "", "err": "", "timeout": True}


def summarize_output(out):
    """Son satırlardan 'N / M test geçti' gibi bir özet çek."""
    for line in reversed(out.strip().split("\n")):
        line = line.strip()
        if ("tests passed" in line or "test geçti" in line or "RESULT" in line
                or "SONUÇ" in line):
            return line
    return None


def run_test(name, workdir, core_objs, repeat, timeout):
    if name in KNOWN_STALE:
        return {"name": name, "status": "SKIP(stale)", "detail": KNOWN_STALE[name]}

    binpath, err = compile_test(name, workdir, core_objs)
    if binpath is None:
        return {"name": name, "status": "COMPILE_FAIL",
                "detail": err.strip().split("\n")[0] if err else "?"}

    results = [run_once(binpath, timeout) for _ in range(repeat)]
    crashes = [r for r in results if not r["timeout"] and r["rc"] not in (0, 1)]
    timeouts = [r for r in results if r["timeout"]]
    summaries = {summarize_output(r["out"]) for r in results if not r["timeout"]}

    if timeouts:
        return {"name": name, "status": "HANG",
                "detail": f"{len(timeouts)}/{repeat} çalıştırma timeout oldu"}
    if crashes and len(crashes) < repeat:
        return {"name": name, "status": "FLAKY_CRASH",
                "detail": f"{len(crashes)}/{repeat} çalıştırma çöktü (non-deterministik!) "
                          f"— örn. rc={crashes[0]['rc']}"}
    if crashes:
        return {"name": name, "status": "CRASH",
                "detail": f"{repeat}/{repeat} çalıştırma çöktü, rc={crashes[0]['rc']}"}
    if len(summaries) > 1:
        return {"name": name, "status": "FLAKY_RESULT",
                "detail": f"çalıştırmalar arasında farklı sonuçlar: {summaries}"}

    last = results[-1]
    summary = summarize_output(last["out"]) or ""
    if last["rc"] == 0:
        return {"name": name, "status": "PASS", "detail": summary}
    else:
        return {"name": name, "status": "FAIL", "detail": summary or f"rc={last['rc']}"}


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                  formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--repeat", type=int, default=5,
                     help="her testi kaç kez çalıştır (flaky tespiti için, varsayılan 5)")
    ap.add_argument("--only", default=None, help="sadece adında bu geçen dosyalar")
    ap.add_argument("--jobs", type=int, default=4, help="paralel derleme sayısı")
    ap.add_argument("--timeout", type=float, default=15.0)
    args = ap.parse_args()

    names = find_test_files(args.only)
    if not names:
        print("Eşleşen test dosyası yok.")
        return

    workdir = tempfile.mkdtemp(prefix="pollux_test_run_")
    try:
        print(f"{'═'*70}\n  Pollux Test Runner — {len(names)} dosya, her biri {args.repeat}x\n{'═'*70}\n")
        print("Çekirdek VM (value/opcode/vm.cpp) bir kez derleniyor...")
        core_objs = build_core_objects(workdir)
        print("Tamam. Testler derleniyor ve çalıştırılıyor...\n")

        results = {}
        with ThreadPoolExecutor(max_workers=args.jobs) as ex:
            futs = {ex.submit(run_test, n, workdir, core_objs, args.repeat, args.timeout): n for n in names}
            for fut in futs:
                r = fut.result()
                results[r["name"]] = r

        icons = {
            "PASS": "✓", "FAIL": "✗", "CRASH": "💀", "FLAKY_CRASH": "⚡💀",
            "FLAKY_RESULT": "⚡", "HANG": "♾️", "COMPILE_FAIL": "🔧",
            "SKIP(stale)": "⏭️",
        }
        for name in names:
            r = results[name]
            icon = icons.get(r["status"], "?")
            print(f"  {icon} [{r['status']:14s}] {name:22s} {r['detail'] or ''}")

        print(f"\n{'─'*70}")
        counts = {}
        for r in results.values():
            counts[r["status"]] = counts.get(r["status"], 0) + 1
        print("  Özet:", "  ".join(f"{k}={v}" for k, v in sorted(counts.items())))

        flaky = [n for n, r in results.items() if "FLAKY" in r["status"]]
        if flaky:
            print(f"\n  ⚠️  DİKKAT — non-deterministik (flaky) testler bulundu: {flaky}")
            print("     Bunlar bazen PASS, bazen CRASH veriyor — gerçek bir bellek")
            print("     bug'ına işaret ediyor, tek seferlik yeşil sonuca güvenmeyin.")
        print(f"{'═'*70}")
    finally:
        shutil.rmtree(workdir, ignore_errors=True)


if __name__ == "__main__":
    main()
