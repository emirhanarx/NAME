# Pollux v5.4 — Öncelikli TODO Listesi

_Bu liste, kapsamlı bir fuzzing + kod inceleme + test-yenileme oturumu
sonrasında güncellendi. Eski maddelerin çoğu ya çoktan düzelmiş ya da
yanlış çıktı — hepsi tek tek gerçek binary'ye karşı test edilerek
doğrulandı._

---

## ✅ Bu oturumda düzeltilenler

### Dil / VM
- **Freevar Capture / Shared Mutable Cells** — Transitive (2+ seviyeli)
  closure capture artık çalışıyor.
- **Robust Global Detection**, **STEP Logic (RangeExpr)**, **Improved
  Tracebacks** — zaten düzelmişti, doğrulandı.
- **`/` ve `//` operatörleri** — sağ/sol operand tip kontrolü eksikti,
  non-numeric değerlerle SIGABRT veriyordu. Düzeltildi.
- **CONST Enforcement** — `const X = ...` sonrası yeniden atama artık
  compile-time `CompileError` veriyor. Scope'a duyarlı.
- **Non-String Map Keys** — `{1: "a"}` artık net bir `TypeError`
  fırlatıyor.
- **Map/Liste asimetrisi** — Map'te olmayan anahtara `[]` ile okuma artık
  `KeyError` fırlatıyor (liste ile tutarlı). Atama ve `.has()` değişmedi.
- **TypeError mesaj kelime sırası** düzeltildi.
- 4 gerçek memory-safety bug'ı (SELF_TAIL_CALL UAF, cycle-collector
  suspects listesi, TAIL_CALL REUSE dalı UAF, test-altyapısı çift-free'si)
  — detaylar `BUG_REPORT.md`'de.

### Doküman-kod senkronizasyonu
- `README.md`'ye `const`, map key davranışı, ve TAM CLI arayüzü eklendi.
- `ABOUT.md`'ye transitive closure örneği eklendi.

### CLI (bu turda)
- **`--check` artık fonksiyon çağrısı argüman tiplerini de kontrol
  ediyor** — `fn add(a:int,b:int)` iken `add("x","y")` artık `--check`
  ile yakalanıyor (`typechecker.h`, `FnCall` handler'ına eklendi).
  Runtime (--check olmadan normal çalıştırma) hâlâ dekoratif — bu
  KASITLI, değişmedi.
- **`--debug` artık gerçek bir işlev görüyor** — çalıştırılan instruction
  sayısını stderr'e yazıyor (önceden tamamen ölü koddu).
- **Exit code düzeltildi** — syntax/derleme hatası artık exit **3**
  veriyor (önceden dosya-hatasıyla aynı olan 2'yi veriyordu, üst-yorumla
  artık eşleşiyor).
- **`--rvm` (ölü kod, hiçbir işe yaramıyordu) kaldırıldı.**
- **`--help` artık kısa bayrak alias'larını (`-V`, `-h`, `-R`) ve
  `--run`/`--help`'in kendisini de listeliyor** (önceden eksikti).
- **Yeni `test_cli.py`** — gerçek binary'yi subprocess olarak çağırıp
  CLI davranışını doğruluyor (22 test). C++ birim testleri bunu hiç
  kapsamıyordu.

### Struct metot argüman tip kontrolü (bu turda)
- `--check`'in `FnCall` için eklenen argüman tip kontrolü, struct
  metotları için de simetrik olarak eklendi (`v.add("yanlış")` artık
  `fn Vec2.add(self, other: int)` ile uyuşmazlığı yakalıyor).
  `StructDef_`'e `methods` haritası eklendi, iki-geçişli (`reg`/`stmt`)
  yapıya `reg_impl(StructMethodDecl)` katıldı.

### Performans ölçümü — kapsamlı, doğrulanmış (bu turda)
- README'nin Performans tablosu v5.2'den kalma, hiç yeniden ölçülmemiş
  rakamlar içeriyordu — artık v5.4'e karşı, TÜM 9 benchmark'la (4
  sentetik + `benchmarks/`'taki 5 klasik: ackermann, binarytrees,
  levenshtein, nbody, quicksort) gerçek, tekrarlanabilir ölçümlerle
  güncellendi (`benchmarks/readme_bench/measure_all.py`).
- **Doğruluk BİREBİR doğrulandı** — her 9 benchmark'ın Pollux ve Python
  çıktıları karşılaştırıldı, hepsi eşleşiyor (sadece hız değil, sonuç
  doğruluğu da kontrol edildi).
- Bu süreçte **sessiz int64 overflow** bulundu (aşağıda, "Hâlâ Geçerli"
  bölümünde) — orijinal `fib_iter(500000)` benchmark'ı taşmış/anlamsız
  bir sonuçla çalışıyordu, düzeltildi (n=90, ×5000).
- **KRİTİK metodoloji bulgusu:** Python'un process başlatma maliyeti
  (~11.6ms) Pollux'unkinden (~1.9ms) ~6 kat fazla — bu, KISA
  benchmark'larda (levenshtein, nbody, quicksort) "ham" (raw) süreleri
  karşılaştırmayı YANILTICI hale getiriyor. Startup çıkarılınca
  ("net" süre), CPython'un saf hesaplama hızının bu 3 benchmark'ta
  Pollux'tan belirgin şekilde (1.5x-4x) daha hızlı olduğu ortaya çıktı
  — bu, "ham" sayılarla gizli kalan gerçek bir performans farkı.
  README artık HEM ham HEM net süreleri, HEM de dürüst bir yorumla
  gösteriyor.
- **`benchmarks/nbody.px` bug'ı bulundu ve düzeltildi** — dosya bu
  ölçüm yapılana kadar HİÇ ÇALIŞMIYORDU: `//` ile yorum açmaya
  çalışıyordu ama Pollux'ta `//` yorum değil integer-division
  operatörü, `CompileError` veriyordu. `#`'ye çevrilerek düzeltildi
  (kalıcı, `benchmarks/nbody.px`'te).

### Eski test dosyaları
- `test_call.cpp`, `test_vm.cpp`, `test_stdlib.cpp` silindi — kapsamları
  doğrulanarak `test_vm_r.cpp`/`test_stdlib_r.cpp`'ye taşındı
  (`test_call_errors()` yeni eklendi: arity/not-callable, 5 test).

---

## 🟡 Hâlâ Geçerli — Kalite / Tasarım Boşlukları

- [ ] **String Interning** — implement edilmedi, performans maddesi,
  öncelikli değil.

- [ ] **Tam sayı taşması (int64 overflow) sessiz** — Benchmark
  ölçümü sırasında bulundu: `9223372036854775807 + 1` sessizce
  `-9223372036854775808`'e taşıyor (klasik signed wraparound),
  Python gibi arbitrary-precision'a geçmiyor. Bu YENİ bir bug değil
  (BoxedInt zaten int64 sınırlı olarak tasarlanmış), ama şu an
  hiçbir uyarı/hata vermeden sessizce yanlış sonuç üretmesi sürpriz
  olabilir. Ya dokümante edilmeli (README'de zaten bu turda not
  düşüldü), ya da isteğe bağlı bir overflow-check modu eklenebilir
  (performans maliyeti olur, muhtemelen öncelikli değil).

- [ ] **`benchmarks/run_all.sh` kırık** — script, üst dizinde
  (`../fib_rec.px`, `../loop.px`, `../arith.px`, `../call.px`,
  `../list.px`, `../fib_iter.px`) 6 dosyaya referans veriyor ama
  hiçbiri mevcut değil. `benchmarks/readme_bench/measure_all.py` bu
  turda TAM bir alternatif olarak yazıldı (9 benchmark, Python
  karşılaştırmalı, doğruluk kontrollü) — ama `run_all.sh`'in kendisi
  hâlâ kırık duruyor, isteğe bağlı olarak silinebilir ya da
  `measure_all.py`'a yönlendirilebilir.

---

## 🟢 İleride (Backlog)

- [ ] **SPAWN/AWAIT Backend** — opcode'lar var, implementasyon boş.
- [ ] **FFI Bridge (dlopen/dlsym)** — stdlib tamamlanmadan öncelikli değil.
- [ ] **Adaptive TCO Limit** — sabit 10M/1B, dinamikleştirme acil değil.

> Not: SPAWN/AWAIT ve FFI, bu oturumda defalarca sorun çıkaran
> register-reuse/frame-lifecycle bölgesine yeni, karmaşık bir yük
> bindirir. Öncelik verilmeden önce o bölgenin biraz daha olgunlaşması
> (ya da eklenmeden önce ekstra dikkatli test edilmesi) mantıklı.

---

## Özet Sıra (güncel)

```
1. String interning
2. SPAWN/AWAIT
3. FFI / C API
4. Adaptive TCO
```
