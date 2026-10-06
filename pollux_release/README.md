# Pollux

Pollux, Python düzeyinde ergonomi ile C++ düzeyinde performansı hedefleyen, sıfırdan yazılmış bir programlama dilidir. Saf bytecode interpreter olarak çalışır — JIT yok, harici bağımlılık yok, tek bir C++ binary.

```
fn fib(n) {
    if n <= 1 { ret n }
    ret fib(n-1) + fib(n-2)
}
print(fib(30))  # 832040
```

---

## Kurulum

```bash
git clone https://github.com/kullanici/pollux
cd pollux
g++ -std=c++17 -O2 value.cpp opcode.cpp vm.cpp pollux_main.cpp -o pollux
```

Bağımlılık yok. C++17 destekleyen herhangi bir derleyici yeterli.

---

## Kullanım

```bash
pollux program.px            # kaynak çalıştır
pollux program.pxc           # bytecode çalıştır
pollux --compile program.px  # .pxc bytecode üret
pollux --run program.pxc     # bytecode çalıştır (bare .pxc ile aynı)
pollux --dis program.px      # bytecode göster
pollux --check program.px    # tip denetimi
pollux --trace program.px    # her instruction'ı iz sürerek göster
pollux --debug program.px    # çalıştırılan instruction sayısını göster
pollux --recursion-limit N program.px    # max call depth (varsayılan: 10000) [-R N]
pollux --tail-call-limit N program.px    # max TCO iterasyonu (varsayılan: 1B)
pollux --version             # [-V]
pollux --help                # [-h]
```

> **`--check` kapsamı:** `let x: T = değer` tip-hint uyuşmazlığını,
> atama uyuşmazlıklarını, `ret` tip uyuşmazlığını, struct alan sayısını,
> VE fonksiyon çağrılarındaki argüman tiplerini (`fn f(a: int)` iken
> `f("x")`) kontrol eder. **Runtime'da** (normal çalıştırma, `--check`
> olmadan) tip anotasyonları hâlâ kontrol edilmez — bu kasıtlıdır,
> gradual typing felsefesine uygun (statik kontrol isteğe bağlı bir
> araç, çalışma zamanı zorlaması değil).

---

## Dil Referansı

### Değişkenler

```
let x = 42
let name = "pollux"
let pi = 3.14
let flag = true
let nothing = null

x = x + 1       # yeniden atama

const PI = 3.14159   # sabit — yeniden atama compile-time hata verir
PI = 5               # CompileError: 'PI' const olarak tanımlandı, yeniden atanamaz
```

> **Not:** `const` scope'a duyarlıdır — iç içe bir fonksiyon dış scope'un
> `const`'unu miras alır (o da yeniden atayamaz), ama aynı isimde yeni bir
> `let` (shadowing) kendi scope'unda normal mutable olarak çalışır.

### Operatörler

```
+  -  *  /  %  ^     # ^ = bitwise XOR (üs alma DEĞİL)
//                    # integer division: 10 // 3 == 3
==  !=  <  <=  >  >=
and  or  not          # mantıksal operatörler (&&/||/! YOK)
```

> **Not:** Yorum satırları `#` ile başlar. `//` bir yorum işareti DEĞİLDİR — integer division operatörüdür.

### Tipler

| Tip | Örnek |
|-----|-------|
| `int` | `42`, `-7`, `0` |
| `float` | `3.14`, `-0.5` |
| `bool` | `true`, `false` |
| `string` | `"merhaba"` |
| `list` | `[1, 2, 3]` |
| `map` | `{"a": 1, "b": 2}` |
| `null` | `null` |

> **Map notu:** Anahtarlar sadece `string` olabilir — başka bir tip
> (`{1: "a"}` gibi) `TypeError` fırlatır. Olmayan bir anahtara `m[key]`
> ile okuma erişimi `KeyError` fırlatır (listenin sınır-dışı erişimiyle
> tutarlı); `m[key] = val` ise anahtar yoksa yaratır; `m.has(key)` hata
> fırlatmadan varlık kontrolü yapar.

### Kontrol Akışı

```
if x > 10 {
    print("büyük")
} else if x == 10 {
    print("eşit")
} else {
    print("küçük")
}

let i = 0
while i < 5 {
    i = i + 1
}

let nums = [1, 2, 3]
for n in nums {
    print(n)
}
```

### Fonksiyonlar

```
fn add(a, b) {
    ret a + b
}

# Kuyruk özyinelemesi (otomatik optimize)
fn sum(n, acc) {
    if n == 0 { ret acc }
    ret sum(n - 1, acc + n)
}
print(sum(1000000, 0))  # stack overflow yok
```

### Lambda

```
let double = fn(x) => x * 2

let greet = fn(name) {
    ret "Merhaba, " + name
}

fn apply(f, x) { ret f(x) }
print(apply(fn(x) => x * x, 7))  # 49
```

### Closure

```
fn make_counter(start) {
    let n = start
    fn inc() {
        n = n + 1
        ret n
    }
    ret inc
}

let c = make_counter(0)
print(c())  # 1
print(c())  # 2
```

### Struct

```
struct Nokta {
    x
    y
}

let p1 = Nokta(0.0, 0.0)
print(p1.x)   # 0.0
p1.x = 10.0   # alan ataması çalışır

fn Nokta.uzaklik(self, other) {
    let dx = self.x - other.x
    let dy = self.y - other.y
    ret math.sqrt(dx*dx + dy*dy)
}
let p2 = Nokta(3.0, 4.0)
print(p1.uzaklik(p2))
```

> **Önemli:** `self`, Python'daki gibi metodun **açık ilk parametresi**
> olarak yazılmalı (`fn Tip.metod(self, ...)`). `self`'i parametre listesine
> eklemeden kullanmak (`fn Tip.metod(...) { self.x }`) `NameError` verir —
> implicit `self` binding'i yok.

### Hata Yönetimi

```
try {
    let x = 10 / 0
} catch e {
    print("Hata: " + e.message)
}
```

---

## Standart Kütüphane

### `math`
`sqrt`, `pow`, `abs`, `floor`, `ceil`, `round`, `sin`, `cos`, `tan`, `log`, `log2`, `exp`, `min`, `max`, `pi`, `e`

### `io`
`println`, `readline`, `read_file`, `write_file`

### `random`
`randint(a, b)`, `random()`, `choice(list)`

### `os`
`getcwd`, `chdir`, `listdir`, `exists`, `isfile`, `isdir`, `mkdir`, `remove`, `rename`, `getenv`, `join`, `basename`, `dirname`

### `time`
`time()`, `time_ns()`, `monotonic()`, `sleep(secs)`, `strftime(fmt)`

### `json`
`dumps(obj)`, `loads(str)`, `dump(obj, file)`, `load(file)`

---

## Performans

Register VM + TCO + Inline Cache. Aşağıdaki tüm rakamlar **gerçek,
tekrarlanabilir ölçümlerdir** (5 koşunun en iyisi, aynı makine,
Python 3.12.3). Kaynaklar ve ölçüm script'i `benchmarks/readme_bench/`
ve `benchmarks/*.px` altında.

> **Önemli metodoloji notu:** "Ham" (raw) süreler process başlatma
> maliyetini DAHİL eder (gerçek `pollux program.px` çağrısının toplam
> süresi — CLI kullanımı için ilgili olan budur). Ama **Python'un
> process başlatma maliyeti (~11.6ms) Pollux'unkinden (~1.9ms) yaklaşık
> 6 kat fazla** — bu, KISA süren benchmark'larda Python'u yapay olarak
> "rekabetçi" gösterip, gerçek yorumlayıcı/hesaplama hızını gizliyor.
> Bu yüzden ayrıca "net" (startup çıkarılmış, saf hesaplama) süreler de
> veriliyor — dilin/VM'in gerçek çalışma hızını görmek için asıl bakılması
> gereken bunlar.

| Benchmark | Pollux (ham) | Python (ham) | Pollux (net) | Python (net) |
|-----------|-------------|-------------|-------------|-------------|
| arith(5M iter) | 304ms | 511ms | 302ms | 500ms |
| fib_iter(90, ×5000) | 26ms | 23ms | 24ms | 11ms |
| TCO sum(1M) | 62ms | 189ms | 60ms | 177ms |
| fib(30) rekürsif | 220ms | 86ms | 218ms | 75ms |
| ackermann(3,9) | 973ms | 1252ms | 971ms | 1240ms |
| binarytrees(depth=12) | 301ms | 175ms | 299ms | 164ms |
| levenshtein(×20) | 16ms | 15ms | 14ms | 4ms |
| nbody(N=1000) | 15ms | 19ms | 13ms | 7ms |
| quicksort(n=10000) | 24ms | 26ms | 22ms | 14ms |

**Dürüst yorum:**
- Pollux'un net kazandığı yerler: `arith` (sıkı döngü, sade aritmetik) ve
  `TCO sum` (Python'da TCO yok, gerçek 1M-derinlik rekürsiyon yapıyor —
  bu karşılaştırma tam olarak TCO'nun ne işe yaradığını gösteriyor).
- Python'un net kazandığı yerler: `fib(30)`, `fib_iter`, `levenshtein`,
  `nbody`, `quicksort` — **saf hesaplama hızında CPython, Pollux'tan
  belirgin şekilde önde** (levenshtein'de ~4x, nbody'de ~2x, quicksort'ta
  ~1.5x). Bunlar ağırlıklı olarak fonksiyon çağrısı, liste/index erişimi,
  ve struct-alan erişimi yoğun iş yükleri — Pollux'un register-VM'inin
  bu operasyonlarda CPython'un olgunlaşmış bytecode yorumlayıcısı kadar
  optimize olmadığını gösteriyor.
- `ackermann` ikisinde de yavaş (derin, saf rekürsiyon — TCO
  uygulanamaz), Pollux biraz önde.
- `binarytrees` (struct/pointer-ağırlıklı) Python'da net olarak daha
  hızlı — Pollux'un struct instance oluşturma/erişim maliyeti CPython'un
  nesne modelinden yüksek görünüyor.

**Özet:** Pollux, çıplak aritmetik döngülerde ve TCO gerektiren derin
rekürsiyonlarda güçlü; ama fonksiyon-çağrısı-ağırlıklı, struct/liste
manipülasyonu yoğun iş yüklerinde CPython'un gerisinde. Bu, register-VM'in
mimari olarak sağlam ama opcode-seviyesi optimizasyonun (özellikle CALL/
struct-field-access/list-index yolları) henüz CPython'un yıllar süren
ince ayarına ulaşmadığını gösteriyor — beklenen ve makul bir sonuç.

**Metodoloji notları:**
- `fib_iter`, orijinal tabloda n=500000 idi — Pollux'un tam sayıları
  int64 sınırında **sessizce taşırdığı** (`9223372036854775807 + 1` →
  `-9223372036854775808`, Python'un aksine arbitrary-precision'a
  geçmiyor) fark edildi; n=500000. Fibonacci sayısı int64'ü kat kat
  aşıyordu, yani orijinal ölçüm anlamsız/taşmış bir sonuçla
  çalışıyordu. n=90'a düşürülüp 5000 kez tekrarlanarak hem doğru hem
  karşılaştırılabilir hale getirildi. Bkz. `TODO.md`.
- `quicksort`, dildeki yerleşik `random.randint`'i DEĞİL, her iki dilde
  de birebir aynı basit bir LCG (linear congruential generator)
  kullanıyor — böylece iki dilin farklı RNG algoritmalarından dolayı
  farklı girdi üretmesi engellenip birebir aynı veri üzerinde
  karşılaştırma yapılabildi (sonuçlar doğrulandı: ikisi de aynı çıktıyı
  veriyor).
- `nbody.px` bu ölçüm sırasında **hiç çalışmadığı** fark edilen bir bug
  içeriyordu — dosya `//` ile yorum satırı açıyordu, ama `//` Pollux'ta
  yorum değil integer-division operatörü (bkz. `README.md`'nin
  Operatörler bölümü) — `CompileError` veriyordu. `#`'ye çevrilerek
  düzeltildi.
- Tüm 9 benchmark'ın Pollux/Python çıktıları BİREBİR karşılaştırılıp
  doğrulandı (sadece hız değil, doğruluk da kontrol edildi).

---

## Mimari

```
.px → Lexer → Parser → TypeChecker → RCompiler → Register VM
```

- **Değer:** NaN-boxing — 8 byte flat `Value` (int48/bool/null/pointer)
- **Bellek:** Reference counting (`ValueHandle`)
- **Dispatch:** Switch + IC (inline cache)
- **TCO:** `SELF_TAIL_CALL` opcode

---

## Lisans

MIT
