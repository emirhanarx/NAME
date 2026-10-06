# Pollux Geliştirme Yol Haritası
> v5.4.7 — Güncel durum

---

## ✅ Bu Sprint'te Tamamlananlar (v5.4.x → v5.4.7)

| Fix | Açıklama |
|-----|----------|
| Lambda closure (arrow `=>`) | `find_escaped_locals` + `emit_e` freevar analizi düzeltildi |
| OPT-1 modül export | `reg_snapshot_` serialize + import/export'a dahil edildi |
| Serializer slot_map | `varnames` artık `.pxc`'ye yazılıyor, deserialize'da `slot_map` restore ediliyor |
| IC aktif edildi | `false &&` guard kaldırıldı |
| GC CALL'dan ayrıldı | Sadece gerçek heap alloc noktalarında tetikleniyor |
| `for x in a..b step N` | `RangeIter` native iterator, lazy, negatif step çalışıyor |
| `has_pointer_regs` | Saf aritmetik frame'lerde cleanup O(1) — pointer scan atlanıyor |
| `call_stack_.reserve(8192)` | Derin rekürsif çağrılarda reallocation yok |
| Constant folding | `2 + 3` → `LOAD_K 5` at compile time |

---

## 🔴 Seviye 1 — Aktif Bug / Hemen Düzelt

### `//` Integer Division
`10 / 3` şu an float (`3.333...`) döndürüyor. `>48-bit` işlemlerinde float precision kaybı riski var.
```
10 // 3   → 3   (int)
10 / 3    → 3.3333...  (float, mevcut)
```
**Fix:** Lexer + parser + VM'e `//` operatörü. `arith_idiv`: `int64_t` / `int64_t` → `int64_t`, float için `floor(a/b)`.

### Traceback Kalitesi
`RC(3)` crash'ler sessizce ölüyor. `PolluxException::add_frame()` eksik dolduruluyor.
Hedef:
```
TypeError: '+' için 'int' ve 'str' geçersiz
  --> program.px:12  fn hesapla
    fn main  (program.px:25)
```

### `collect_freevar_names` — Hardcoded Global Check
`make_mm` gibi spesifik isim kontrolü var. Sembol tablosu bazlı `is_global()` yazılmalı. Aksi hâlde bazı global fonksiyon isimleri freevar olarak yanlış işaretlenebilir.

---

## 🟠 Seviye 2 — Bu Sprint

### Variadic `*args`
```
fn sum(*args) {
    let total = 0
    for x in args { total = total + x }
    ret total
}
print(sum(1, 2, 3, 4, 5))  // 15
```
**Fix:** `CALL` opcode'u fazla argümanları `PolluxList`'e pack eder, `*args` parametresi o listeyi alır.

### Default Argümanlar `fn(a, b=10)`
```
fn greet(name, greeting="Merhaba") {
    print(greeting + ", " + name)
}
greet("Ali")           // "Merhaba, Ali"
greet("Ali", "Selam")  // "Selam, Ali"
```
**Fix:** `CALL` handler eksik argümanlar için CodeObject'teki default değerleri register'lara yazar.

### Slice Syntax `[1:5:2]`
```
let l = [0,1,2,3,4,5,6,7,8,9]
print(l[1:5])    // [1,2,3,4]
print(l[::2])    // [0,2,4,6,8]
print(l[::-1])   // [9,8,7,6,5,4,3,2,1,0]
```
**Fix:** Parser'da `[a:b:c]` syntax, `RangeExpr` AST'ye bind, VM'de string/list için native slice.

### String Interning
`PolluxString::hash()` mevcut, altyapı hazır. Global intern pool ekle → sık tekrar eden string'lerde pointer compare yeterli.

---

## 🟡 Seviye 3 — Compiler Optimizasyonlar

### DCE (Dead Code Elimination)
Derleme zamanında ölü blokları emit etme:
```
if false { ... }  // hiç bytecode üretme
const DEBUG = false
if DEBUG { ... }  // elimine et
```

### Superinstruction Fusion
Tekrarlayan opcode kombinasyonlarını tek instruction'a indir:
```
LT rA, rB, rC
JUMP_IF_FALSE rA, offset
→  JUMP_IF_LT rB, rC, offset   (1 dispatch = 2 opcode işi)
```
Loop'larda `i < N` kontrolü en sık pattern. `LOAD_GLOBAL` + `CALL` fusion da yüksek kazanç.

### LICM (Loop-Invariant Code Motion)
Loop gövdesi içinde değişmeyen hesapları loop öncesine taşı:
```
for i in 0..N {
    let x = a * b  // a,b değişmiyorsa → loop dışına hoist et
}
```

### Local Register Pointer Caching
Her opcode'da `regs_pool_[fbase + r]` yerine:
```cpp
ValueHandle* cur_regs = &regs_pool_[frame.reg_base];
// → RGET(r) = cur_regs[r].get()
```
`cur_regs` hardware register'a (RSI/RDI) oturur, per-opcode offset hesabı ortadan kalkar.

### Hidden Classes / Shapes (Struct/Map)
`std::unordered_map` yerine V8-style shape + offset array:
```cpp
struct Shape { std::vector<std::string> fields; };
// StructInstance: shape* + Value slots[n]  (cache-friendly, no hash lookup)
```
Struct field erişimi `O(1)` hash → `O(1)` array index. Mevcut IC ile entegre.

---

## 🔵 Seviye 4 — VM Performans (Mikro-optimizasyon)

### PGO (Profile-Guided Optimization)
```bash
# 1. Profil derle
g++ -fprofile-generate -O2 ... -o pollux_pg
# 2. Ağır benchmark'larla çalıştır
./pollux_pg benchmarks/nbody.px
./pollux_pg benchmarks/fib_iter.px
# 3. PGO ile yeniden derle
g++ -fprofile-use -O2 ... -o pollux
```
Branch prediction, inlining ve block ordering için ücretsiz ~10-15% kazanç.

### Computed Goto — Mevcut Durum ✅
`DISPATCH()` macro zaten `goto *cg_dispatch_table[opcode]` kullanıyor. GCC/Clang "Labels as Values" ile direct threading aktif. CPython 3.11+ ve LuaJIT'e benzer yaklaşım. **+15-25% perf** (switch/case branch predictor flush'ından kaçınılıyor). Yeni opcode eklendiğinde dispatch table'a `R(OPCODE)` ile kaydedilmeli.

### Tail Call Dispatch (Deneysel)
C++23 `[[clang::musttail]]` ile DISPATCH loop'unu recursion'a çevir:
```cpp
[[clang::musttail]] return dispatch_next(frame, ins);
```
Computed goto'ya alternatif, bazı derleyicilerde daha iyi kod üretimi.

---

## ⚪ Seviye 5 — Uzun Vade / Araçlar

### Coroutines (Stackless Async/Await)
`spawn`/`await` opcode'ları (46/47) VM'de boş. Goroutine tarzı implementasyon:
- Frame state → heap'e kopyala (suspend)
- Heap'ten restore (resume)
- Work-stealing scheduler

### C API (FFI)
Lua tarzı embedding:
```c
#include "pollux.h"
PolluxVM* vm = pollux_open();
pollux_push_int(vm, 42);
pollux_call(vm, "my_fn", 1);
int result = pollux_to_int(vm, -1);
pollux_close(vm);
```

### REPL
Line-by-line AST compile, live VM state üzerinde. `vm.exec_partial()` API gerektirir.

### Debugger
`DEBUG` opcode / hook: step-into/over, register/local inspect, breakpoint.
```
pollux --debug program.px
(pollux-dbg) break 12
(pollux-dbg) next
(pollux-dbg) regs
```

### LSP (Language Server Protocol)
VSCode extension. Gradual typing + `--check` altyapısını kullan → autocomplete, goto definition, hover type info.

### JIT Compiler
Register VM virtual reg'lerini hardware reg'lerine (RAX/RBX/RCX...) map et. Hot loop detection → AsmJIT / QBE / GNU Lightning backend. Önce JIT olmadan PGO + superinstruction ile optimize et, sonra JIT.

---

## Öneri: Sonraki Sprint Sırası

```
1. // integer division          (1 saat, yüksek etki)
2. Traceback iyileştirme        (2 saat)
3. Variadic *args               (3 saat)
4. Default argümanlar           (2 saat)
5. Slice syntax                 (3 saat)
6. String interning             (2 saat)
7. DCE + Superinstruction       (4 saat)
8. Local reg pointer caching    (1 saat, kolay win)
9. PGO build                    (1 saat, ücretsiz kazanç)
```
