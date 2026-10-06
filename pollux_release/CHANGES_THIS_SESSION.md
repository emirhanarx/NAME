# Bu Paket Hakkında

Bu, bir fuzzing + kod inceleme + özellik-tamamlama oturumu sonucunda
düzeltilmiş/geliştirilmiş Pollux kaynak ağacıdır.

## Bu oturumda düzeltilen 6 memory-safety bug'ı

1. **`/` operatörü** — sağ operand tip kontrolü eksikti, non-numeric
   değerlerle (`1/null` gibi) SIGABRT veriyordu. (`vm.cpp`, `arith_div`)
2. **`//` operatörü** — aynı sınıf, IDIV'in yavaş yolunda tip kontrolü
   yoktu. (`vm.cpp`)
3. **`SELF_TAIL_CALL` use-after-free** — argüman BoxedInt'e (int48 sınırını
   aşan tam sayı) kutulandığında, "eski register'ları temizle" süpürmesi
   taze argümanı da release ediyordu. (`vm.cpp`)
4. **Cycle-collector suspects listesi dangling pointer** — bir nesne normal
   yoldan silinirken global suspect listesinden çıkarılmıyordu. (`value.h`)
5. **Transitive (2+ seviyeli) closure capture** — `collect_freevar_names`
   iç içe fonksiyonlara hiç inmiyordu, "pass-through upvalue" zinciri
   kurulamıyordu. (`rcompiler.h`)
6. **İki closure instance'ı + sarmalayıcı fonksiyon → mutasyon** —
   `TAIL_CALL`'ın frame-reuse dalı, callee'nin okunduğu register'ı
   süpürmeden hariç tutmuyordu. (`vm.cpp`)

Ayrıca üç test dosyasında (`test_struct.cpp`, `test_module.cpp`,
`test_list_iter.cpp`) `vm.exec()`'in dönüş değerini yanlışlıkla release
eden bir test-altyapısı bug'ı (gerçek VM bug'ı değil) düzeltildi.

Detaylı kök neden analizleri (ASan çıktıları, retain/release izleme
logları) için ayrıca paylaşılan `BUG_REPORT.md`'ye bakın.

## Yeni özellik: CONST enforcement

`const X = ...` artık gerçekten çalışıyor — sonrasında `X = ...` ya da
`X += ...` gibi bir yeniden atama compile-time `CompileError` fırlatıyor.
Scope'a duyarlı: iç içe fonksiyonlar dış scope'un const'unu miras alıyor,
aynı isimde yeni bir mutable `let` (shadowing) kendi scope'unda normal
çalışıyor. (`rcompiler.h` — `const_names_` üyesi, `LetStmt`/`AssignStmt`
handler'ları)

## Yeni/güncellenmiş dosyalar

- `test_rvm.cpp` — eski API kalıntısı düzeltildi, artık derleniyor (18/18)
- `test_stdlib_r.cpp` — YENİ, register-VM'e taşınmış stdlib testleri
  (math/random/io/json/string/list, 37 test)
- `test_vm_r.cpp` — closure testleri sahte no-op'tan gerçek testlere
  çevrildi, yeni bug'lar bulundu ve fix sonrası doğrulandı; ayrıca 6 yeni
  const-enforcement testi eklendi (toplam 75 test)
- `run_tests.py` — YENİ, tekrar-çalıştırmalı (flaky-tespit eden) test
  runner — `python3 run_tests.py --repeat 10`
- `TODO.md` — gerçek binary'ye karşı tek tek doğrulanarak güncellendi;
  eski/yanlış maddeler kaldırıldı, hâlâ geçerli olanlar netleştirildi

## Hâlâ eski/derlenmeyen (silinmeye aday)

- `test_call.cpp`, `test_vm.cpp`, `test_stdlib.cpp` — eski stack-VM
  API'sini kullanıyor, register VM'e hiç taşınmamış. Kapsamları büyük
  ölçüde `test_vm_r.cpp` + `test_stdlib_r.cpp` tarafından devralındı,
  ama tek tek doğrulanıp silinmedi.

## Bilinen, düzeltilmemiş sınırlamalar (güncel TODO.md'de de var)

- Map'te olmayan anahtar sessizce `null` dönüyor (liste exception
  fırlatırken) — bug mu tasarım mı belirsiz
- Fonksiyon parametrelerindeki tip anotasyonları tamamen dekoratif
- Non-string map key'ler sessizce string'e dönüştürülüyor
- TypeError mesajının kelime sırası bozuk (küçük, kolay bir düzeltme)

## Derleme

```
g++ -std=c++17 -O2 value.cpp opcode.cpp vm.cpp pollux_main.cpp -o pollux
python3 run_tests.py --repeat 10
```
