#!/usr/bin/env python3
"""
test_cli.py — Pollux CLI (pollux_main.cpp) test suite.

C++ birim test harness'i (test_vm_r.cpp vb.) `RCompiler::compile_source()`
üzerinden kaynak string'i çalıştırıyor — CLI'nin kendisini (argüman
parse'ı, exit code'lar, --check/--compile/--run/--dis/--trace/--debug
gibi modlar) hiç test etmiyor. Bu dosya, gerçek binary'yi subprocess
olarak çağırıp CLI davranışını doğruluyor.

Kullanım:
    python3 test_cli.py --binary ./pollux_bin
"""

import argparse
import os
import subprocess
import sys
import tempfile

g_pass = 0
g_fail = 0


def check(cond, msg):
    global g_pass, g_fail
    if cond:
        g_pass += 1
        print(f"  PASS  {msg}")
    else:
        g_fail += 1
        print(f"  FAIL  {msg}")


def run(binary, args, timeout=5):
    try:
        r = subprocess.run([binary] + args, capture_output=True, text=True, timeout=timeout)
        return r.returncode, r.stdout, r.stderr
    except subprocess.TimeoutExpired:
        return None, "", ""


def write_px(tmpdir, name, content):
    path = os.path.join(tmpdir, name)
    with open(path, "w") as f:
        f.write(content)
    return path


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", default="./pollux_bin")
    args = ap.parse_args()
    binary = os.path.abspath(args.binary)

    with tempfile.TemporaryDirectory() as tmp:
        print("── temel çalıştırma ──")
        p = write_px(tmp, "a.px", 'print("merhaba")\n')
        rc, out, err = run(binary, [p])
        check(rc == 0 and out.strip() == "merhaba", "bare .px çalıştırma → exit 0, doğru çıktı")

        print("\n── --compile / --run / bare .pxc ──")
        rc, out, err = run(binary, ["--compile", p])
        check(rc == 0, "--compile exit 0")
        pxc = p[:-3] + ".pxc"
        check(os.path.isfile(pxc), "--compile .pxc dosyası üretiyor")

        rc, out, err = run(binary, [pxc])
        check(rc == 0 and out.strip() == "merhaba", "bare .pxc çalıştırma doğru çıktı veriyor")

        rc, out, err = run(binary, ["--run", pxc])
        check(rc == 0 and out.strip() == "merhaba", "--run .pxc doğru çıktı veriyor")

        print("\n── --dis ──")
        rc, out, err = run(binary, ["--dis", p])
        check(rc == 0 and "PRINT" in out, "--dis PRINT opcode'unu gösteriyor")

        print("\n── --version / --help ──")
        rc, out, err = run(binary, ["--version"])
        check(rc == 0 and "pollux" in out.lower(), "--version çalışıyor")

        rc, out, err = run(binary, ["--help"])
        # NOT: print_usage() stdout'a değil STDERR'e yazıyor (konvansiyona
        # aykırı — --help başarılı/bilgilendirici bir çağrıdır, genelde
        # stdout'a yazılır, ama Pollux'ta hata mesajlarıyla aynı akışa
        # gidiyor). Davranışı olduğu gibi sabitliyoruz.
        check(rc == 0 and "--check" in err, "--help kullanım bilgisini gösteriyor (stderr'e yazıyor)")
        check("--trace" in err and "--debug" in err and "--recursion-limit" in err
              and "--tail-call-limit" in err,
              "--help daha önce README'de belgelenmeyen 4 bayrağı listeliyor "
              "(--trace/--debug/--recursion-limit/--tail-call-limit)")

        print("\n── --check: gerçek kapsamı ──")
        ok_px = write_px(tmp, "ok.px", 'let x = 42\nprint(x)\n')
        rc, out, err = run(binary, ["--check", ok_px])
        check(rc == 0 and "no type errors" in out, "--check: hatasız kod exit 0")

        # --check GERÇEKTEN yakaladığı tek durum sınıfı: let type-hint uyuşmazlığı
        bad_px = write_px(tmp, "bad.px", 'let x: int = "hello"\n')
        rc, out, err = run(binary, ["--check", bad_px])
        check(rc == 4, "--check: let tip-hint uyuşmazlığı exit 4 veriyor (GERÇEKTEN çalışıyor)")

        # --check ARTIK yakalıyor: fonksiyon çağrısı argüman tipleri
        # (DÜZELTİLDİ — önceden bu bilinen bir sınırlamaydı, typechecker.h'nin
        # FnCall dalına argüman-parametre karşılaştırması eklendi)
        callarg_px = write_px(tmp, "callarg.px",
                               'fn add(a: int, b: int) { ret a + b }\nadd("x", "y")\n')
        rc, out, err = run(binary, ["--check", callarg_px])
        check(rc == 4, "--check: fonksiyon ÇAĞRI argüman tipi uyuşmazlığı artık "
              "YAKALANIYOR (DÜZELTİLDİ)")

        callarg_ok_px = write_px(tmp, "callarg_ok.px",
                                  'fn add(a: int, b: int) { ret a + b }\nadd(1, 2)\n')
        rc, out, err = run(binary, ["--check", callarg_ok_px])
        check(rc == 0, "--check: doğru tipli çağrı hâlâ exit 0 veriyor (regresyon kontrolü)")

        # Struct METOT çağrılarının argümanları da kontrol ediliyor (simetri —
        # FnCall için yapılan kontrolün struct method karşılığı)
        method_bad_px = write_px(tmp, "method_bad.px",
            'struct Vec2 { x y }\n'
            'fn Vec2.add(self, other: int) { ret self.x + other }\n'
            'let v = Vec2(1, 2)\n'
            'v.add("yanlis tip")\n')
        rc, out, err = run(binary, ["--check", method_bad_px])
        check(rc == 4, "--check: struct METOT çağrısı argüman tipi uyuşmazlığı da yakalanıyor")

        method_ok_px = write_px(tmp, "method_ok.px",
            'struct Vec2 { x y }\n'
            'fn Vec2.add(self, other: int) { ret self.x + other }\n'
            'let v = Vec2(1, 2)\n'
            'v.add(5)\n')
        rc, out, err = run(binary, ["--check", method_ok_px])
        check(rc == 0, "--check: doğru tipli struct metot çağrısı hâlâ exit 0 veriyor")

        # Runtime tarafı (--check OLMADAN) hâlâ dekoratif — bu, kasıtlı ve
        # değişmedi. Sadece STATİK analiz (--check) eklendi.
        rc, out, err = run(binary, [callarg_px])
        check(rc == 0, "--check OLMADAN çalışma zamanı hâlâ dekoratif (kasıtlı, değişmedi)")

        print("\n── exit code'lar ──")
        rc, out, err = run(binary, ["/kesinlikle/olmayan/dosya.px"])
        check(rc == 2, "olmayan dosya → exit 2 (dokümante edilenle eşleşiyor)")

        syntax_px = write_px(tmp, "syntax.px", "let x = = 5\n")
        rc, out, err = run(binary, [syntax_px])
        check(rc == 3, "syntax hatası → exit 3 (DÜZELTİLDİ — önceden dosya hatasıyla "
              "aynı kod olan 2'yi veriyordu, artık üst-yorumla eşleşiyor)")

        print("\n── --debug bayrağı: işlevsel mi? ──")
        rc1, out1, err1 = run(binary, [p])
        rc2, out2, err2 = run(binary, ["--debug", p])
        # DÜZELTİLDİ: --debug artık gerçek bir işlev görüyor — çalıştırılan
        # instruction sayısını stderr'e yazıyor. stdout AYNI kalmalı (debug
        # çıktısı stderr'e gidiyor), ama stderr artık FARKLI olmalı.
        check(out1 == out2, "--debug stdout'u değiştirmiyor (debug çıktısı stderr'e gidiyor)")
        check(err2 != err1 and "instructions executed" in err2,
              "--debug artık gerçek bir işlev görüyor (DÜZELTİLDİ — "
              "instruction sayısını stderr'e yazıyor)")

        print("\n── kısa bayrak alias'ları (-V, -h, -R) ──")
        rc, out, err = run(binary, ["-V"])
        check(rc == 0 and "pollux" in out.lower(), "-V, --version ile aynı çalışıyor")

        rc, out, err = run(binary, ["-h"])
        check(rc == 0 and "--check" in err, "-h, --help ile aynı çalışıyor")

        deep_px = write_px(tmp, "deep.px",
                            'fn f(n) {\n    if n == 0 { ret 0 }\n    ret 1 + f(n - 1)\n}\nprint(f(50))\n')
        rc, out, err = run(binary, ["-R", "10", deep_px])
        check(rc == 1 and "RecursionError" in err, "-R, --recursion-limit ile aynı çalışıyor")

        print("\n── --rvm: ölü kod, kaldırıldı ──")
        # DÜZELTİLDİ: --rvm hiçbir işe yaramayan bir no-op'tu (kendi yorumu
        # "register VM zaten her zaman kullanılıyor" diyordu, stack-VM'in
        # kaldırılmasından kalma bir kalıntıydı, --help'te hiç görünmüyordu).
        # Kaldırıldı — artık tanınmayan bir bayrak gibi sessizce yok sayılıyor.
        rc, out, err = run(binary, ["--rvm", p])
        check(rc == 0 and out.strip() == "merhaba",
              "--rvm kaldırıldıktan sonra bile program normal çalışıyor "
              "(tanınmayan bayrak sessizce yok sayılıyor)")

        print(f"\n{'='*60}")
        print(f"  SONUÇ: {g_pass} / {g_pass+g_fail} test geçti  "
              f"{'✓ TÜM TESTLER BAŞARILI' if g_fail == 0 else '✗ BAZILARI BAŞARISIZ'}")
        print(f"{'='*60}")
        return 0 if g_fail == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
