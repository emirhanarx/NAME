# Pollux Changelog

---

## v5.4.8 — Kritik Fix Sprinti

### Bug Fix'ler (Kritik)

**CycleCollector Use-After-Free (UAF)**
- Döngüsel referanslar temizlenirken `delete obj` destructor'u çocuklara `release()` çağırıyor, çocuklar da silinmeye çalışılıyordu — double-free ve UAF.
- Fix: `CycleCollector::whites_set` static member eklendi. Silme öncesinde intra-cycle edge'ler manuel `fetch_sub` ile kesildi. `release()` RC ≤ 0 ise erken dönüyor (double-delete guard).

**CALL Handler `break` → `DISPATCH()` (Segfault)**
- Computed goto dispatch mimarisinde `break`, `L_DISPATCH_END`'e atlıyor — bir sonraki instruction çalışmıyordu.
- Etkilenenler: NativeFn IC-miss path, Struct constructor path, IC-hit NativeFn path.
- Fix: Tüm erken çıkış noktaları `break` → `DISPATCH()` olarak değiştirildi.

**NativeFn IC-Miss Path Eksikti**
- `items.len()`, `d.keys()` gibi bound method çağrıları IC miss durumunda `TypeError` fırlatıyordu.
- Fix: CALL handler'a `NativeFn` için ayrı IC-miss path eklendi.

**Lambda Arrow Closure Bug**
- `fn(x) => expr` formundaki arrow lambda'larda dış scope değişkenleri (`factor`, `x` vb.) freevar olarak işaretlenmiyordu.
- Fix: `emit_e(LambdaExpr)` arrow path'ine freevar analizi eklendi (`freevar_map_` + `enclosing_locals_` doğru kuruldu).

**Modül OPT-1 Export Bug**
- `let PI = 3.14` gibi module-level `let` değişkenleri `import` sonrası görünmüyordu.
- Fix: `reg_snapshot_` save/restore `import_module`'e eklendi. `for_each_global` sonrası `reg_snapshot_` da export'a dahil edildi.

**Serializer `slot_map` Eksikti**
- `.pxc` dosyaları `varnames` içermiyordu, yükleme sonrası `slot_map` boş kalıyordu.
- Fix: Serializer `varnames` yazıyor, deserializer `slot_map` yeniden oluşturuyor.

**`regs_resize` Bounds Kontrolü Eksikti**
- `regs_pool_` (65536 kapasiteli) aşılınca undefined behavior.
- Fix: `regs_resize(n)` için `n > kRegPoolSize` guard eklendi.

**Recursion Limit Güvenli Değere Düşürüldü**
- 10000 frame → C++ stack overflow. Limit 2000'e indirildi.
- IC path'teki recursion check `regs_resize`'dan ÖNCE yapılıyor.

### Yeni Özellikler

**`//` Integer Division Operatörü**
```
10 // 3      → 3   (int)
-10 // 3     → -4  (floor)
7.0 // 2.0   → 3.0
big // 1000  → tam precision (BoxedInt korunur)
```
- `#` satır yorumu, `//` artık integer division.
- Lexer, parser, compiler, VM tümünde eklendi.
- BoxedInt için `is_any_int()` + `to_int64()` kullanılıyor.

**`for i in start..end step N` (RangeIter)**
- Lazy integer iterator — O(1) bellek.
- Exclusive (`..`), inclusive (`..=`), negatif step çalışıyor.
- `range()` built-in artık liste değil lazy `RangeIter` döndürüyor.

**Constant Folding**
- `2 + 3`, `10 * 4`, `100 // 7` compile-time'da hesaplanıyor.
- Sıfıra bölme VM'e bırakılıyor (runtime ZeroDivisionError).

### Performans

**`for` Döngüsü Optimizasyonu**
- `for ..` ve `for range` artık `while`'dan daha hızlı.
- `range()` lazy RangeIter → liste allocation yok.
- `MAKE_RANGE` emitter'dan fazladan `MOVE` instruction'ları kaldırıldı.

| Loop | Süre (1M iterasyon) |
|------|---------------------|
| `while` | 38ms |
| `for range` | 35ms |
| `for ..` | 32ms |

**IC (Inline Cache) Aktif Edildi**
- `false &&` guard kaldırıldı.

**GC CALL'dan Ayrıldı**
- `alloc_count_` sadece gerçek heap allocation'larda artıyor: `BUILD_LIST`, `BUILD_MAP`, `MAKE_CLOSURE`, `MAKE_CELL`.

**`has_pointer_regs` Cleanup Optimizasyonu**
- Saf aritmetik frame'lerde cleanup O(1): pointer scan atlanıyor.

**`call_stack_.reserve(8192)`**
- Derin recursion'da reallocation yok.

---

## v5.3 — Standart Kütüphane Genişletme

- Global built-in'ler: `type`, `len`, `str`, `int`, `float`, `bool`, `abs`, `min`, `max`, `range`, `input`, `zip`, `enumerate`
- String indexing, string/list çarpma
- Genişletilmiş string/list/map method'ları
- Float display fix

---

## v5.2 — Register VM Tamamlandı

- Stack VM kaldırıldı (~960 satır)
- PXRC bytecode serializer/deserializer
- Block-body lambda desteği
- `os`, `time`, `json` stdlib modülleri
- Compiler bug fix'leri: CAPTURE peephole, for-loop register aliasing

---

## v5.0 — Register VM (İlk Versiyon)

- Stack VM'den Register VM'e geçiş
- Monomorphic Inline Cache (IC)
- Computed goto dispatch (Labels as Values)
- NaN-Boxing: int48 inline, BoxedInt heap fallback
- CycleCollector (Bacon-Rajan inspired)
- Gradual type checker (`--check`)

---

## v4.9 — Önceki Versiyon

- Lexer, parser, AST tamamlandı
- Stack-based VM
- Temel built-in'ler ve modül sistemi
