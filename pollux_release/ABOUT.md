# Pollux — Felsefe, Tasarım ve Hedefler

*Bu belge Pollux programlama dilinin neden var olduğunu, nasıl çalıştığını ve nereye gittiğini anlatır.*

---

## Neden Pollux?

### Başlangıç Noktası

Pollux bir sorudan doğdu: "Sıfırdan bir programlama dili yazmak nasıl bir şey? Ya kendim de bir programlama dili yazsaydım?"

Bu bir akademik proje değil. Derleyici kitaplarındaki teorik tatbikat da değil. Gerçekten çalışan, gerçek programlar yazılabilen, gelişmeye devam eden bir dil. Lexer'dan VM'e kadar her katmanı elle yazılmış, her tasarım kararı bizzat alınmış.

### Çözülen Problem

Python'u seviyoruz — ergonomisi, okunabilirliği, ekspresifliği. Ama Python yavaş. C++'ı seviyoruz — hızı, kontrolü, düşük seviyeli erişimi. Ama C++ ağır. Bu iki dünyanın ortasında bir şey olmadı mı?

Pollux'un cevabı: **Python sözdizimsel rahatlığı, C++ implementasyon kalitesi.** JIT yok, harici bağımlılık yok, sadece temiz C++17 ve düşünceli bir tasarım.

Ayrıca Pollux yalnızca Python'a alternatif sunmuyor. Olası C API eklemesiyle Lua'ya veya gömülebilir diğer programlama dillerine karşı **güçlü bir rakip olabilir.**

---

## Temel Tasarım Kararları

### 1. Her Şey Sıfırdan

Pollux'ta tek bir harici bağımlılık bile yok. Lexer, parser, AST, type checker, compiler, VM, stdlib — hepsi elle yazılmış C++. Bu bir kısıtlama değil, bilinçli bir tercih.

Neden? Çünkü her katmanı yazmak, her katmanı **anlamak** demek. Başkasının lexer'ını kullanmak kolaylık getirir ama anlayış getirmez.

### 2. NaN-Boxing ile Değer Temsili

Pollux'ta her değer tam olarak **8 byte**. `int`, `float`, `bool`, `null`, `string`, `list`, `map`, struct — hepsi 8 byte.

Bu nasıl mümkün? IEEE 754 standardında `double` formatının bir numarası kullanılıyor: `NaN` (Not a Number) değerinin üst 13 biti belirli bir pattern tuttuğunda, kalan 51 bit başka şeyler için kullanılabilir. Bu 51 bit ya bir pointer (GC objesi) ya da 48-bit integer ya da boolean/null flag olabilir.

```
64-bit değer:
┌─────────────────────────────────────────────────────────────────┐
│ Eğer normal float: IEEE 754 double                              │
│ Eğer NaN pattern: [tag:16][payload:48]                          │
│   tag=INT   → 48-bit signed integer                             │
│   tag=BOOL  → 0=false, 1=true                                   │
│   tag=NULL  → null                                              │
│   tag=PTR   → heap pointer (string/list/map/fn/struct/...)     │
└─────────────────────────────────────────────────────────────────┘
```

Sonuç: Her değer bir `uint64_t` içinde. Heap allocation yok, boxing yok. `int` değerleri üzerinde aritmetik yaparken malloc çağrısı yok.

### 3. Reference Counting ile Bellek Yönetimi

Pollux GC için stop-the-world pause yok. Her heap objesi bir referans sayacı taşıyor. Bir `ValueHandle` bir objeye işaret ettiğinde sayacı artırıyor, kapsam dışına çıktığında azaltıyor. Sayaç sıfıra düştüğünde obje anında serbest kalıyor.

Neden GC değil RC? Çünkü RC deterministik. Bir objenin ne zaman serbest kalacağı tahmin edilebilir. Scripting dillerinde bu genellikle önemsiz görünür ama performans kritik senaryolarda fark yaratır.

Bilinen sınırlama: döngüsel referanslar RC ile serbest bırakılamaz. `a["ref"] = b; b["ref"] = a` yapısında `a` ve `b` hiç serbest kalmaz. Bu sorun roadmap'te — mark-sweep veya tricolor GC ile çözülecek.

### 4. Register VM

Python, Ruby, Java (JVM öncesi) stack VM kullanır. Pollux register VM kullanır.

Stack VM nedir? Her instruction stack'a push/pop yapar:
```
LOAD x    ; stack: [x]
LOAD 1    ; stack: [x, 1]
ADD       ; stack: [x+1]
STORE y   ; stack: []
```

Register VM nedir? Her instruction explicit hedef/kaynak register belirtir:
```
ADD r2, r0, r1   ; r2 = r0 + r1
```

Register VM'nin avantajı: daha az instruction, daha az dispatch, daha iyi compiler optimizasyon fırsatları. Lua 5.0 bu geçişi yaptığında %50 hız artışı elde etti. Pollux da aynı yolu izledi.

### 5. Gradual Typing

Pollux dinamik tipli ama opsiyonel tip anotasyonları destekliyor:

```
fn add(a: int, b: int) -> int {
    ret a + b
}
```

`--check` bayrağıyla tip denetimi çalıştırılabiliyor. Ama bu zorunlu değil — tip anotasyonu olmayan kod da çalışır. İdeal: Python'ın esnekliği + isteğe bağlı TypeScript benzeri güvenlik.

---

## Mimari: Kaynak Koddan Sonuca

```
program.px
    │
    ▼
┌─────────┐
│  Lexer  │  String → Token stream
│ lexer.h │  ~500 satır
└────┬────┘
     │ Token stream
     ▼
┌──────────┐
│  Parser  │  Token stream → AST
│ parser.h │  Recursive descent parser
│          │  ~1500 satır
└────┬─────┘
     │ AST (Abstract Syntax Tree)
     ▼
┌─────────────────┐
│  TypeChecker    │  Opsiyonel tip denetimi
│ typechecker.h   │  --check bayrağıyla aktif
└────┬────────────┘
     │ AST
     ▼
┌─────────────────┐
│  RCompiler      │  AST → Register bytecode
│ rcompiler.h     │  ~1800 satır
│                 │  • Register allocation
│                 │  • Closure/upvalue analizi
│                 │  • Peephole optimizasyonu
└────┬────────────┘
     │ CodeObject (register bytecode)
     ▼
┌─────────────────────────────────────┐
│  Virtual Machine (VM)               │
│  vm.cpp  ~2500 satır                │
│                                     │
│  • Register dispatch loop           │
│  • Monomorphic inline cache         │
│  • Tail call optimization           │
│  • Exception handling               │
│  • Module system                    │
│  • Built-in stdlib                  │
└─────────────────────────────────────┘
     │
     ▼
  Sonuç
```

**Toplam codebase:** ~12.000 satır C++17 çekirdek (test dosyalarıyla ~18.700), sıfır harici bağımlılık.

---

## Performans Optimizasyonları

### Peephole Optimizer

Compiler bytecode ürettikten sonra gereksiz `MOVE` instruction'larını temizler:

```
LOAD_K  r2, 0    ; r2 = 0
MOVE    r0, r2   ; r0 = r2   ← gereksiz
```
↓ peephole sonrası:
```
LOAD_K  r0, 0    ; r0 = 0 (direkt)
```

Çok geçişli (`while changed`) çalışır, NOP compaction ile boşlukları siler.

### Tail Call Optimization (TCO)

Fonksiyonun son işlemi kendini çağırmaksa yeni frame açmaz, mevcut frame'i yeniden kullanır. Bu, sonsuz derinlikte özyinelemeyi stack overflow olmadan çalıştırır:

```
fn sum(n, acc) {
    if n == 0 { ret acc }
    ret sum(n-1, acc+n)  ← SELF_TAIL_CALL opcode
}
sum(1000000, 0)  # Stack overflow yok
```

`SELF_TAIL_CALL` vs `TAIL_CALL` ayrımı: kendi kendini çağırmak (daha hızlı, sadece ip=0 + argüman yazma) ile farklı fonksiyon çağırmak (frame değişimi gerekir).

### Monomorphic Inline Cache (IC)

Her `CALL` instruction çağrıldığında "bu noktada hangi fonksiyon çağrılıyor?" sorusuna cevap vermek için tip dispatch yapmak gerekiyor: `fn` mi, `closure` mi, `native` mi?

IC bu dispatch'i önbelleğe alır. Bir CALL noktasında genellikle hep aynı fonksiyon çağrılıyorsa, bir sonraki çağrıda pointer karşılaştırması yeterli:

```
if (callee_ptr == cached_ptr)
    goto cached_code;  // kind() çağrısı yok
else
    full_dispatch();   // miss — tam kontrol
```

### RSET_PRIM

Her register yazımında (`RSET`) teorik olarak reference count değişebilir. Ama `int`, `float`, `bool`, `null` pointer değil — retain/release'e gerek yok.

`RSET_PRIM` macro'su bunu exploit eder: eğer yeni değerin pointer olmadığı **compile time'da** biliniyorsa, eski değeri kontrol et (pointer'sa release et), yeni değeri yaz, retain atla.

ADD, SUB, MUL, karşılaştırma opcode'ları, LOAD_BOOL, LOAD_NULL — hepsi `RSET_PRIM` kullanır.

---

## Dil Özellikleri

### Closure ve Upvalue

```
fn make_adder(x) {
    ret fn(y) { ret x + y }
}
let add5 = make_adder(5)
add5(3)  # 8
```

`x` dıştaki frame'de, içteki lambda'nın kullandığı bir upvalue. Compiler bunu statik analiz ile tespit eder. `x` paylaşımlı mutable state'e ihtiyaç duyuyorsa `UpvalueCell` heap objesine sarılır:

```
fn make_counter() {
    let n = 0
    fn inc() { n = n+1 ret n }  # n bir UpvalueCell
    ret inc
}
```

Capture, tek seviyeyle sınırlı değil — bir closure, kendi ebeveynini
atlayıp daha üstteki bir scope'un değişkenine de erişebilir (pass-through
upvalue zinciri, compiler tarafından her ara scope'a otomatik taşınır):

```
fn outer(a) {
    fn middle(b) {
        fn inner(c) { ret a + b + c }  # `a` iki seviye yukarıda
        ret inner
    }
    ret middle
}
outer(1)(2)(3)  # 6
```

### Pattern Matching

```
match x {
    1 => print("bir")
    2 => print("iki")
    _ => print("diğer")
}
```

### Struct

```
struct Nokta { x y }
let p = Nokta(3.0, 4.0)
print(p.x)   # 3.0

fn Nokta.uzaklik(self, other) {
    ret math.sqrt((self.x-other.x)*(self.x-other.x) + (self.y-other.y)*(self.y-other.y))
}
```

> **Önemli:** `self` metodun açık ilk parametresi olmalı — `fn Tip.metod(self, ...)`.
> `self`'i parametre listesine yazmadan kullanmak `NameError` verir.
> Ayrıca `^` operatörü üs alma DEĞİL, bitwise XOR'dur; kare almak için `x*x` kullanın.

### F-string

```
let isim = "Dünya"
print(f"Merhaba, {isim}!")
```

---

## Standart Kütüphane

Tüm stdlib C++ içinde implement edilmiş, Python modülüne gerek yok:

| Modül | İçerik |
|-------|--------|
| `math` | sqrt, pow, abs, floor, ceil, sin, cos, tan, log, pi, e, min, max |
| `io` | println, readline, read_file, write_file, append_file |
| `random` | randint, random, choice |
| `os` | getcwd, chdir, listdir, exists, isfile, isdir, mkdir, remove, rename, getenv, join, basename, dirname |
| `time` | time, time_ns, monotonic, sleep, strftime |
| `json` | dumps, loads, dump, load |

Global built-in'ler (import gerektirmez): `type`, `len`, `str`, `int`, `float`, `bool`, `abs`, `min`, `max`, `range`, `input`, `zip`, `enumerate`

---

## Bytecode Formatı

`--compile` ile `.pxc` dosyası üretilir, `--dis` ile okunabilir çıktı alınır:

```
$ pollux --dis fib.px

<fn '<module>'  params=0  locals=0  n_regs=2  instrs=5>
     0  LOAD_K     r0, K0  ; <fn fib>
     1  STORE_GLOBAL  r0, 'fib'
     ...
  <fn 'fib'  params=1  locals=1  n_regs=5  instrs=15>
       0  LOAD_K     r1, K0  ; 1
       1  LTE        r2, r0, r1
       2  JUMP_IF_FALSE  r2  → ip4
       3  RETURN     r0
       ...
```

Format: `PXRC` magic, v5 header, recursive CodeObject serializasyonu. Register instruction'ları 32-bit packed. Eski PXBC (stack VM) formatı v5.4'de kaldırıldı.

---

## Performans Karşılaştırması

*Pollux v5.4 vs Python 3.12 (CPython), aynı algoritma:*

| Benchmark | Pollux | Python | Not |
|-----------|--------|--------|-----|
| arith loop (5M) | ~170ms | ~250ms | Pollux daha hızlı |
| fib iteratif (500K) | ~82ms | ~2363ms | Pollux 28x hızlı |
| fib rekürsif (30) | ~235ms | ~94ms | Python daha hızlı |
| fn call (2M) | ~193ms | ~121ms | Python daha hızlı |
| TCO sum (1M) | ~56ms | ~44ms | Yakın |

Python'un fn call'da daha hızlı olması beklenebilir: CPython'un dispatch mekanizması 30+ yıllık C optimizasyonuyla mükemmelleştirilmiş. Pollux'un saf hesaplama ve iteratif kodda rekabetçi olması, register VM ve NaN-boxing tasarımının doğruluğunu gösteriyor.

---

## Hedefler ve Yol Haritası

### Kısa Vade (v5.x)
- `*args` variadic fonksiyonlar
- `fn(a, b=10)` keyword argümanlar
- `l[1:3]` dilim (slice) syntax
- Döngüsel referans için cycle detector
- `sys` modülü (argv, exit, platform)
- `re` modülü (regex)
- C API (`pollux_open`, `pollux_call`, `pollux_close`)

### Orta Vade (v6.x)
- Self-hosting: Pollux'u Pollux ile yazmak
- Gerçek `parallel for` (work-stealing thread pool)
- `spawn`/`await` async desteği
- Paket yöneticisi (`pollux install`)

### Uzun Vade
- JIT compilation (QBE veya LLVM backend)
- Debugger ve REPL
- LSP (Language Server Protocol) — VS Code/Neovim entegrasyonu

---

## Teknik Karar Defteri

### "Neden Python değil C++ ile yazdın?"
İki sebep. Birincisi: Pollux'un Python'a bağımlı olmaması gerekiyordu. `pollux program.px` demek Python'un yüklü olmasını gerektirmesin. İkincisi: C++ VM yazmak, VM'in her detayını anlamayı gerektiriyor. Python ile bir şeyi gizleyebilirdin; C++ ile her byte önemli.

### "Neden stack VM değil register VM?"
Stack VM anlaşılması kolay, yazmak kolay. Ama gereksiz fazla instruction üretiyor. `a = b + c` için stack VM 3 instruction (LOAD b, LOAD c, ADD), register VM 1 instruction (ADD rA, rB, rC). Pollux v5.4'da stack VM'den register VM'e geçiş yaklaşık 2-3x hız artışı getirdi.

### "Neden gradual typing? Ya tam statik ya da tam dinamik değil mi?"
Çünkü scripting dillerinin gücü esneklikte. Prototipi hızlı yazmak için tip anotasyonu istemezsin. Ama kodu büyüyünce `--check` ile güvenlik isteyebilirsin. Python'ın mypy ekosistemi tam da bu esnekliği sağlıyor. Pollux da aynı yolu izliyor.

### "Neden `ret` keyword'ü, `return` değil?"
Kısalık. `ret` yazmak `return` yazmaktan daha az şey. Küçük bir tercih ama her satırda hissediliyor.

---

## Özetle

Pollux bir **öğrenme projesi** olarak başladı ama **gerçek bir dil** olarak büyüdü.

Lexer'dan VM'e kadar her satır elle yazılmış. Her tasarım kararı tartışılmış. Her bug incelenmiş. NaN-boxing, register VM, TCO, inline cache, closure/upvalue — bunların hepsi teoride değil, pratikte implement edildi ve benchmark'larla ölçüldü.

Şu an ~12.000 satır C++ çekirdek, test dosyalarının bir kısmı derlenmiyor/güncel değil (bkz. TODO.md), saf hesaplama ve iteratif kodda Python ile rekabetçi performans. Hiçbir harici bağımlılık. Tek bir `g++` komutuyla derleniyor.

Bu, bir dilin nasıl çalıştığını gerçekten anlamanın tek yolu: sıfırdan yazmak.
