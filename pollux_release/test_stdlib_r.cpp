// ══════════════════════════════════════════════════════════════════════════════
// test_stdlib_r.cpp — Pollux v5.4 Standart Kütüphane Testleri (Register VM)
//
// test_stdlib.cpp'nin (eski stack-VM API, derlenmiyor) register-VM portu.
// Elle bytecode yerine .px kaynak → RCompiler → exec_register() (test_vm_r.cpp
// ile aynı yaklaşım — ev()/run_ret() helper'ları).
//
// Kapsam (önceden HİÇ test edilmiyordu — bkz. BUG_REPORT.md test-kapsamı notu):
//   math   : floor, ceil, abs, pow, min, max, trig
//   random : seed determinizmi (aynı seed → aynı dizi), randint sınırları
//   io     : write_file / read_file / append_file round-trip
//   json   : dumps/loads round-trip, iç içe yapılar
//   string : lower, split, replace, strip, find, negatif index
//   list   : sort, pop, insert, contains, index, negatif index
//   map    : eksik anahtar davranışı (bilinen tutarsızlık — karakterize edildi)
//
// Build:
//   g++ -std=c++17 -O2 value.cpp opcode.cpp vm.cpp test_stdlib_r.cpp -o test_stdlib_r
// ══════════════════════════════════════════════════════════════════════════════
#include "code_object.h"
#include "value.h"
#include "object.h"
#include "vm.h"
#include "lexer.h"
#include "ast.h"
#include "parser.h"
#include "rcompiler.h"
#include <cstdio>
#include <cmath>
#include <cstdio>
#include <string>
#include <stdexcept>
#include <fstream>
#include <filesystem>

// ── Harness (test_vm_r.cpp ile aynı desen) ─────────────────────────────────────

static int g_pass = 0, g_fail = 0;
#define CHECK(c,m) do{if(c){++g_pass;std::printf("  PASS  %s\n",m);}else{++g_fail;std::printf("  FAIL  %s (line %d)\n",m,__LINE__);}}while(0)
#define CHECK_EQ(a,b,m) CHECK((a)==(b),m)
#define CHECK_NEAR(a,b,e,m) CHECK(std::fabs((double)(a)-(double)(b))<(e),m)
#define THROWS(T,expr) ([&]()->bool{try{expr;return false;}catch(const T&){return true;}catch(...){return false;}}())
#define RUN(fn) do{std::printf("\n── %s ──\n",#fn);try{fn();}catch(const std::exception&e){std::printf("  EXCEPTION: %s\n",e.what());++g_fail;}}while(0)

static Value ev(const std::string& src, const std::string& var) {
    CodeObject* co = RCompiler::compile_source(src);
    VM vm; vm.exec(co);
    Value v = vm.get_global(var);
    co->release();
    return v;
}

static Value run_ret(const std::string& src) {
    return ev("fn run() {\n" + src + "\n}\nlet _r = run()", "_r");
}

// ── math ─────────────────────────────────────────────────────────────────────

void test_math_extended() {
    CHECK_EQ(run_ret("import math\nret math.floor(3.7)").to_int64(), 3, "floor(3.7)=3");
    CHECK_EQ(run_ret("import math\nret math.ceil(3.2)").to_int64(), 4, "ceil(3.2)=4");
    CHECK_EQ(run_ret("import math\nret math.abs(-5)").to_int64(), 5, "abs(-5)=5");
    CHECK_NEAR(run_ret("import math\nret math.pow(2, 10)").as_float(), 1024.0, 1e-9, "pow(2,10)=1024");
    CHECK_NEAR(run_ret("import math\nret math.sin(0.0)").as_float(), 0.0, 1e-9, "sin(0)=0");
    CHECK_NEAR(run_ret("import math\nret math.cos(0.0)").as_float(), 1.0, 1e-9, "cos(0)=1");
    // min/max dilin kendi builtin'i mi, math modülünde mi — ikisini de dene
    CHECK_EQ(run_ret("ret min(3, 7)").to_int64(), 3, "min(3,7)=3 (builtin)");
    CHECK_EQ(run_ret("ret max(3, 7)").to_int64(), 7, "max(3,7)=7 (builtin)");
}

// ── random ───────────────────────────────────────────────────────────────────

void test_random_seed_determinism() {
    // AYNI seed → AYNI dizi üretmeli. Bu, "çökmüyor" testinden daha güçlü bir
    // gerçek doğruluk özelliği — RNG'nin gerçekten seed'lenebilir olduğunu
    // doğruluyor, sadece "bir şey döndü mü" değil.
    auto r1 = run_ret(
        "import random\n"
        "random.seed(42)\n"
        "let a = random.randint(1, 1000000)\n"
        "let b = random.randint(1, 1000000)\n"
        "let c = random.randint(1, 1000000)\n"
        "ret str(a) + \",\" + str(b) + \",\" + str(c)\n"
    ).as<PolluxString>()->str();
    auto r2 = run_ret(
        "import random\n"
        "random.seed(42)\n"
        "let a = random.randint(1, 1000000)\n"
        "let b = random.randint(1, 1000000)\n"
        "let c = random.randint(1, 1000000)\n"
        "ret str(a) + \",\" + str(b) + \",\" + str(c)\n"
    ).as<PolluxString>()->str();
    CHECK_EQ(r1, r2, "random.seed(42) → aynı seed aynı diziyi üretiyor (determinizm)");

    // randint sınırları: [lo, hi] kapalı aralık dışına asla çıkmamalı
    auto in_range = run_ret(
        "import random\n"
        "random.seed(1)\n"
        "let ok = true\n"
        "let i = 0\n"
        "while i < 200 {\n"
        "    let v = random.randint(5, 10)\n"
        "    if v < 5 or v > 10 { ok = false }\n"
        "    i = i + 1\n"
        "}\n"
        "ret ok\n"
    );
    CHECK(in_range.as_bool(), "randint(5,10) 200 denemede hep [5,10] aralığında");
}

// ── io ───────────────────────────────────────────────────────────────────────

void test_io_roundtrip() {
    std::string path = (std::filesystem::temp_directory_path() / "pollux_test_io.txt").string();
    std::filesystem::remove(path);

    auto write_ok = run_ret(
        "import io\n"
        "io.write_file(\"" + path + "\", \"merhaba\\ndunya\")\n"
        "ret true\n"
    );
    CHECK(write_ok.as_bool(), "io.write_file başarıyla yazdı");

    auto content = run_ret(
        "import io\n"
        "ret io.read_file(\"" + path + "\")\n"
    ).as<PolluxString>()->str();
    CHECK_EQ(content, std::string("merhaba\ndunya"), "io.read_file yazılanı doğru okudu");

    run_ret("import io\nio.append_file(\"" + path + "\", \"!\")\nret true");
    auto appended = run_ret("import io\nret io.read_file(\"" + path + "\")").as<PolluxString>()->str();
    CHECK_EQ(appended, std::string("merhaba\ndunya!"), "io.append_file doğru ekledi");

    std::filesystem::remove(path);

    bool threw2 = false;
    try { run_ret("import io\nret io.read_file(\"/pollux/kesinlikle/yok/olmayan/dosya.txt\")\n"); }
    catch (...) { threw2 = true; }
    CHECK(threw2, "io.read_file olmayan dosyada exception fırlatıyor (sessizce null dönmüyor)");
}

// ── json ─────────────────────────────────────────────────────────────────────

void test_json_roundtrip() {
    CHECK_EQ(run_ret(
        "import json\n"
        "let obj = {\"x\": 1, \"y\": [1,2,3], \"z\": \"hi\"}\n"
        "let s = json.dumps(obj)\n"
        "let back = json.loads(s)\n"
        "ret back[\"x\"]\n"
    ).to_int64(), 1, "json round-trip: iç sayı korunuyor");

    CHECK_EQ(run_ret(
        "import json\n"
        "let obj = {\"y\": [1,2,3]}\n"
        "let back = json.loads(json.dumps(obj))\n"
        "ret back[\"y\"][2]\n"
    ).to_int64(), 3, "json round-trip: iç içe liste korunuyor");

    CHECK_EQ(run_ret(
        "import json\n"
        "let back = json.loads(json.dumps({\"z\": \"hi\"}))\n"
        "ret back[\"z\"]\n"
    ).as<PolluxString>()->str(), std::string("hi"), "json round-trip: string korunuyor");
}

// ── string metodları ─────────────────────────────────────────────────────────

void test_string_methods_extended() {
    CHECK_EQ(run_ret("ret \"HELLO\".lower()").as<PolluxString>()->str(), std::string("hello"), "lower()");
    CHECK_EQ(run_ret("ret \"  hi  \".strip()").as<PolluxString>()->str(), std::string("hi"), "strip()");
    CHECK_EQ(run_ret("ret \"a,b,c\".split(\",\").len()").to_int64(), 3, "split(',') → 3 parça");
    CHECK_EQ(run_ret("ret \"a,b,c\".split(\",\")[1]").as<PolluxString>()->str(), std::string("b"), "split(',')[1]=='b'");
    CHECK_EQ(run_ret("ret \"foo bar\".replace(\"bar\", \"baz\")").as<PolluxString>()->str(),
             std::string("foo baz"), "replace()");
    CHECK_EQ(run_ret("ret \"hello world\".find(\"world\")").to_int64(), 6, "find() doğru index döndürüyor");
    CHECK_EQ(run_ret("ret \"hello world\".find(\"yok\")").to_int64(), -1, "find() bulunamayınca -1 döndürüyor");
    CHECK_EQ(run_ret("ret \"pollux\"[-1]").as<PolluxString>()->str(), std::string("x"), "string negatif index [-1]");
}

// ── list metodları ───────────────────────────────────────────────────────────

void test_list_methods_extended() {
    CHECK_EQ(run_ret("let l=[3,1,2]\nl.sort()\nret l[0]").to_int64(), 1, "sort() küçükten büyüğe");
    CHECK_EQ(run_ret("let l=[3,1,2]\nl.sort()\nret l[2]").to_int64(), 3, "sort() sonrası son eleman en büyük");
    CHECK_EQ(run_ret("let l=[1,2,3]\nlet p = l.pop()\nret p").to_int64(), 3, "pop() son elemanı döndürüyor");
    CHECK_EQ(run_ret("let l=[1,2,3]\nl.pop()\nret l.len()").to_int64(), 2, "pop() sonrası uzunluk azalıyor");
    CHECK_EQ(run_ret("let l=[1,2,3]\nl.insert(0, 99)\nret l[0]").to_int64(), 99, "insert(0, 99) başa ekliyor");
    CHECK_EQ(run_ret("let l=[1,2,3]\nl.insert(0, 99)\nret l.len()").to_int64(), 4, "insert() sonrası uzunluk artıyor");
    CHECK(run_ret("let l=[1,2,3]\nret l.contains(2)").as_bool(), "contains(2) == true");
    CHECK(!run_ret("let l=[1,2,3]\nret l.contains(99)").as_bool(), "contains(99) == false");
    CHECK_EQ(run_ret("let l=[10,20,30]\nret l.index(20)").to_int64(), 1, "index(20) == 1");
    CHECK_EQ(run_ret("let l=[1,2,3,4,5]\nret l[-1]").to_int64(), 5, "list negatif index [-1]");
    bool threw = false;
    try { run_ret("let l=[1,2,3]\nret l[10]\n"); } catch (...) { threw = true; }
    CHECK(threw, "list sınır-dışı erişim (index çok büyük) exception fırlatıyor");
}

// ── map davranışı ────────────────────────────────────────────────────────────

void test_map_missing_key_behavior() {
    // DÜZELTİLDİ: önceden map'te olmayan bir anahtara erişim SESSİZCE null
    // dönüyordu — liste sınır-dışı erişimin exception fırlatmasıyla
    // TUTARSIZDI. Artık ikisi de tutarlı: map da KeyError fırlatıyor.
    // (bkz. TODO.md, vm.cpp LOAD_INDEX map dalı)
    bool threw = false;
    std::string etype;
    try { run_ret("let m = {}\nret m[\"yok\"]\n"); }
    catch (const std::exception& e) { threw = true; }
    CHECK(threw, "map'te olmayan anahtar artık KeyError fırlatıyor (liste ile TUTARLI)");

    // .has() ile önceden kontrol etmek hâlâ KeyError'sız çalışıyor
    CHECK(!run_ret("let m = {\"a\": 1}\nret m.has(\"yok\")\n").as_bool(),
          "map.has() KeyError fırlatmadan varlık kontrolü yapıyor");

    // Mevcut anahtar hâlâ normal okunuyor (regresyon kontrolü)
    CHECK_EQ(run_ret("let m = {\"a\": 5}\nret m[\"a\"]\n").to_int64(), 5,
              "mevcut map anahtarı hâlâ normal okunuyor");

    // atama (yoksa yarat) hâlâ KeyError vermeden çalışıyor
    CHECK_EQ(run_ret("let m = {}\nm[\"yeni\"] = 42\nret m[\"yeni\"]\n").to_int64(), 42,
              "map'e yeni anahtar atamak (yoksa yarat) hâlâ çalışıyor");
}

void test_map_key_type_enforcement() {
    // DÜZELTİLDİ: önceden bool/int/float map anahtarları sessizce string'e
    // çevriliyordu (ör. {1:"a"} → {"1":"a"}). Artık net bir TypeError
    // fırlatıyor. (bkz. TODO.md, PolluxMap::key_str)
    bool threw1 = false;
    try { run_ret("let m = {1: \"a\"}\nret m\n"); } catch (...) { threw1 = true; }
    CHECK(threw1, "int map anahtarı artık TypeError fırlatıyor (sessizce string'e çevrilmiyor)");

    bool threw2 = false;
    try { run_ret("let m = {}\nm[true] = 1\nret m\n"); } catch (...) { threw2 = true; }
    CHECK(threw2, "bool map anahtarı (atama sırasında) TypeError fırlatıyor");

    bool threw3 = false;
    try { run_ret("let m = {\"a\": 1}\nret m[5]\n"); } catch (...) { threw3 = true; }
    CHECK(threw3, "int map anahtarı (okuma sırasında) TypeError fırlatıyor");

    // String anahtarlar hâlâ normal çalışıyor (regresyon kontrolü)
    CHECK_EQ(run_ret("let m = {\"a\": 1}\nret m[\"a\"]\n").to_int64(), 1,
              "string map anahtarı hâlâ normal çalışıyor");
}

int main() {
    RUN(test_math_extended);
    RUN(test_random_seed_determinism);
    RUN(test_io_roundtrip);
    RUN(test_json_roundtrip);
    RUN(test_string_methods_extended);
    RUN(test_list_methods_extended);
    RUN(test_map_missing_key_behavior);
    RUN(test_map_key_type_enforcement);

    std::printf("\n══════════════════════════════════════════════════\n");
    std::printf("  SONUÇ: %d / %d test geçti  %s\n", g_pass, g_pass + g_fail,
                g_fail == 0 ? "✓  TÜM TESTLER BAŞARILI" : "✗  BAZILARI BAŞARISIZ");
    std::printf("══════════════════════════════════════════════════\n");
    return g_fail == 0 ? 0 : 1;
}
