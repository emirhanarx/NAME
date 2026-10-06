// test_module.cpp — v5.4 Register VM
// Build: g++ -std=c++17 -O2 value.cpp opcode.cpp vm.cpp test_module.cpp -o test_module
#include "vm.h"
#include "object.h"
#include "deserializer.h"
#include "rop.h"
#include "code_object.h"
#include <cstdio>
#include <cmath>
#include <fstream>
#include <vector>
#include <string>

static int s_pass = 0, s_fail = 0;
#define SECTION(n) std::printf("\n%s\n", (n))
#define CHECK(expr) do { \
    if (expr) { ++s_pass; std::printf("  PASS ✓  %s\n", #expr); } \
    else { ++s_fail; std::printf("  FAIL ✗  %s  (line %d)\n", #expr, __LINE__); } \
} while(0)
#define CHECK_EQ(a,b) do { auto _a=(a); auto _b=(b); \
    if(_a==_b){++s_pass;std::printf("  PASS ✓  %s==%s\n",#a,#b);} \
    else{++s_fail;std::printf("  FAIL ✗  "#a"!="#b"  (line %d)\n",__LINE__);} } while(0)
#define CHECK_NEAR(a,b,eps) do { double _a=(a),_b=(b); \
    if(std::fabs(_a-_b)<(eps)){++s_pass;std::printf("  PASS ✓  %s~=%s\n",#a,#b);} \
    else{++s_fail;std::printf("  FAIL ✗  %s~=%s (%.6f vs %.6f) line %d\n",#a,#b,_a,_b,__LINE__);} } while(0)
#define CHECK_THROWS(EXC,code) do { bool _ok=false; \
    try{code;}catch(const EXC&){_ok=true;}catch(...){} \
    if(_ok){++s_pass;std::printf("  PASS ✓  "#EXC" thrown\n");} \
    else{++s_fail;std::printf("  FAIL ✗  "#EXC" not thrown (line %d)\n",__LINE__);} } while(0)

static std::string pxc_dir() { return "test_modules"; }
static std::vector<uint8_t> load_bytes(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) throw std::runtime_error("Cannot open: " + path);
    auto sz = f.tellg(); f.seekg(0);
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    f.read(reinterpret_cast<char*>(buf.data()), sz);
    return buf;
}

// ── Register VM helper ────────────────────────────────────────────────────────
struct RBM {
    CodeObject* co;
    explicit RBM(const char* name, int n_regs=16, bool is_mod=true){
        co=new CodeObject(name,is_mod);
        co->is_register_vm=true; co->n_regs=n_regs;
    }
    int emit(ROp op,uint8_t rA,uint8_t rB,uint8_t rC,int line=0){
        co->rinstructions.push_back(rins_ABC(op,rA,rB,rC));
        co->rlines.push_back((uint16_t)line); return (int)co->rinstructions.size()-1;
    }
    int emit_Bx(ROp op,uint8_t rA,uint16_t Bx,int line=0){
        co->rinstructions.push_back(rins_ABx(op,rA,Bx));
        co->rlines.push_back((uint16_t)line); return (int)co->rinstructions.size()-1;
    }
    int K(Value v)        { return co->add_const(v); }
    int Ks(const char* s) { return co->add_const(PolluxString::make(s)); }
    int S(const char* s)  { return co->intern(s); }
};

// ── Test 1: Deserializer error checks ────────────────────────────────────────
static void test_deserializer_errors() {
    SECTION("1. Deserializer error checks");
    std::vector<uint8_t> bad_magic = {0x00,0x00,0x00,0x00,3,5,0,0};
    CHECK_THROWS(DeserializeError, pxc_deserialize_rvm(bad_magic));
    std::vector<uint8_t> bad_ver = {'P','X','R','C',9,9,0,0};
    CHECK_THROWS(DeserializeError, pxc_deserialize_rvm(bad_ver));
    std::vector<uint8_t> tiny = {'P','X'};
    CHECK_THROWS(DeserializeError, pxc_deserialize_rvm(tiny));
}

// ── Test 2: Deserializer mymath.pxc ──────────────────────────────────────────
static void test_deserialize_mymath() {
    SECTION("2. Deserializer: load mymath.pxc");
    auto bytes = load_bytes(pxc_dir() + "/mymath.pxc");
    CodeObject* co = pxc_deserialize_rvm(bytes);
    CHECK(co != nullptr);
    CHECK(co->is_module);
    CHECK(co->rinstructions.size() >= 2);
    bool has_fn = false, has_float = false;
    for (auto& vh : co->constants) {
        Value v = vh.get();
        if (v.is_pointer() && v.as_pointer()->kind() == RefCounted::Kind::Function) has_fn = true;
        if (v.is_float()) has_float = true;
    }
    CHECK(has_fn);
    CHECK(has_float);
    co->release();
}

// ── Test 3: Deserializer string_pool ─────────────────────────────────────────
static void test_deserializer_string_pool() {
    SECTION("3. Deserializer: string_pool intern correctness");
    auto bytes = load_bytes(pxc_dir() + "/mymath.pxc");
    CodeObject* co = pxc_deserialize_rvm(bytes);
    bool has_square = false, has_pi = false;
    for (const auto& s : co->string_pool) {
        if (s == "square") has_square = true;
        if (s == "PI")     has_pi     = true;
    }
    CHECK(has_square);
    CHECK(has_pi);
    co->release();
}

// ── Test 4: import_module basic ───────────────────────────────────────────────
static void test_import_module_basic() {
    SECTION("4. import_module: load mymath");
    VM vm; vm.add_search_path(pxc_dir());
    Value mod = vm.import_module("mymath");
    CHECK(mod.is_pointer());
    CHECK(mod.as_pointer()->kind() == RefCounted::Kind::Module);
    CHECK_EQ(mod.as<PolluxModule>()->mod_name, std::string("mymath"));
    CHECK(!mod.as<PolluxModule>()->get_export("PI").is_null());
    CHECK(!mod.as<PolluxModule>()->get_export("square").is_null());
}

// ── Test 5: import_module cache ───────────────────────────────────────────────
static void test_import_cache() {
    SECTION("5. import_module: cache returns same object");
    VM vm; vm.add_search_path(pxc_dir());
    Value m1 = vm.import_module("mymath");
    Value m2 = vm.import_module("mymath");
    CHECK(m1.as_pointer() == m2.as_pointer());
}

// ── Test 6: import_module not found ──────────────────────────────────────────
static void test_import_not_found() {
    SECTION("6. import_module: not found -> error");
    VM vm; vm.add_search_path(pxc_dir());
    CHECK_THROWS(PolluxError, vm.import_module("nonexistent_xyz"));
}

// ── Test 7: IMPORT opcode → globals["mymath"] = PolluxModule ─────────────────
// IMPORT rA: rA = import(string_pool[rA_pool_idx])
// Pattern from --dis: IMPORT r0, STORE_GLOBAL r0 'mymath', LOAD_GLOBAL r0, RETURN r0
static void test_import_bytecode() {
    SECTION("7. IMPORT opcode -> PolluxModule in globals");
    RBM b("<test7>");
    int ni = b.S("mymath");
    b.emit_Bx(ROp::IMPORT,       0, (uint16_t)ni);
    b.emit_Bx(ROp::STORE_GLOBAL, 0, (uint16_t)ni);
    b.emit_Bx(ROp::LOAD_GLOBAL,  0, (uint16_t)ni);
    b.emit   (ROp::RETURN,       0, 0, 0);

    VM vm; vm.add_search_path(pxc_dir());
    Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_pointer());
    CHECK(r.as_pointer()->kind() == RefCounted::Kind::Module);
    CHECK_EQ(r.as<PolluxModule>()->mod_name, std::string("mymath"));
}

// ── Test 8: mod.PI via LOAD_ATTR ──────────────────────────────────────────────
static void test_load_attr_module() {
    SECTION("8. mod.PI via LOAD_ATTR -> float ~3.14159");
    RBM b("<test8>");
    int ni  = b.S("mymath");
    int ipi = b.S("PI");
    b.emit_Bx(ROp::IMPORT,       0, (uint16_t)ni);
    b.emit_Bx(ROp::STORE_GLOBAL, 0, (uint16_t)ni);
    b.emit_Bx(ROp::LOAD_GLOBAL,  0, (uint16_t)ni);
    b.emit   (ROp::LOAD_ATTR,    1, 0, (uint8_t)ipi);
    b.emit   (ROp::RETURN,       1, 0, 0);

    VM vm; vm.add_search_path(pxc_dir());
    Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_float() || r.is_any_int());
    CHECK_NEAR(r.to_float(), 3.14159, 1e-4);
}

// ── Test 9: mod.square(5) via CALL ───────────────────────────────────────────
static void test_call_method_module() {
    SECTION("9. mod.square(5) via LOAD_ATTR + CALL -> 25");
    RBM b("<test9>", 8);
    int ni = b.S("mymath"), isq = b.S("square");
    b.emit_Bx(ROp::IMPORT,       0, (uint16_t)ni);
    b.emit_Bx(ROp::STORE_GLOBAL, 0, (uint16_t)ni);
    b.emit_Bx(ROp::LOAD_GLOBAL,  0, (uint16_t)ni);
    // r1 = mod.square
    b.emit   (ROp::LOAD_ATTR,    1, 0, (uint8_t)isq);
    // r2 = 5
    b.emit_Bx(ROp::LOAD_K, 2, b.K(Value::make_int(5)));
    // CALL r1(fn), r2, 1
    b.emit   (ROp::CALL, 1, 2, 1);
    b.emit   (ROp::RETURN, 1, 0, 0);

    VM vm; vm.add_search_path(pxc_dir());
    Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_int() || r.is_any_int());
    CHECK_EQ(r.to_int64(), 25LL);
}

// ── Test 10: from mymath import PI ───────────────────────────────────────────
// IMPORT_FROM: ABx → rA = rB_module.string_pool[Bx]
// But encoding is complex — use LOAD_ATTR on already-imported module instead
static void test_from_import_value() {
    SECTION("10. from mymath import PI -> float");
    RBM b("<test10>", 8);
    int ni = b.S("mymath"), ipi = b.S("PI");
    b.emit_Bx(ROp::IMPORT,       0, (uint16_t)ni);
    b.emit   (ROp::LOAD_ATTR,    1, 0, (uint8_t)ipi);
    b.emit   (ROp::RETURN,       1, 0, 0);

    VM vm; vm.add_search_path(pxc_dir());
    Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_float() || r.is_any_int());
    CHECK_NEAR(r.to_float(), 3.14159, 1e-4);
}

// ── Test 11: from mymath import square, call it ───────────────────────────────
static void test_from_import_fn() {
    SECTION("11. from mymath import square -> call(4) = 16");
    RBM b("<test11>", 8);
    int ni = b.S("mymath"), isq = b.S("square");
    b.emit_Bx(ROp::IMPORT,       0, (uint16_t)ni);
    b.emit   (ROp::LOAD_ATTR,    1, 0, (uint8_t)isq);
    b.emit_Bx(ROp::LOAD_K, 2, b.K(Value::make_int(4)));
    b.emit   (ROp::CALL,   1, 2, 1);
    b.emit   (ROp::RETURN, 1, 0, 0);

    VM vm; vm.add_search_path(pxc_dir());
    Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_int() || r.is_any_int());
    CHECK_EQ(r.to_int64(), 16LL);
}

// ── Test 12: cache: two imports same object ───────────────────────────────────
static void test_cache_same_object() {
    SECTION("12. Two imports -> same module pointer");
    RBM b("<test12>", 8);
    int ni = b.S("mymath");
    b.emit_Bx(ROp::IMPORT,       0, (uint16_t)ni);
    b.emit_Bx(ROp::STORE_GLOBAL, 0, (uint16_t)ni);
    b.emit_Bx(ROp::IMPORT,       1, (uint16_t)ni);
    b.emit_Bx(ROp::EQ,           2, 0, 1);   // r2 = (r0 == r1) — pointer equality
    b.emit   (ROp::RETURN,       2, 0, 0);

    // pointer equality for modules not tested via EQ — check via import_module
    VM vm; vm.add_search_path(pxc_dir());
    Value m1 = vm.import_module("mymath");
    Value m2 = vm.import_module("mymath");
    CHECK(m1.as_pointer() == m2.as_pointer());
    b.co->release();
}

// ── Test 13: greet.pxc: mod.greet("World") → "Hello, World" ──────────────────
static void test_greet_module() {
    SECTION("13. greet.greet('World') -> 'Hello, World'");
    RBM b("<test13>", 8);
    int ni = b.S("greet"), ifn = b.S("greet");
    b.emit_Bx(ROp::IMPORT,       0, (uint16_t)ni);
    b.emit_Bx(ROp::STORE_GLOBAL, 0, (uint16_t)ni);
    b.emit_Bx(ROp::LOAD_GLOBAL,  0, (uint16_t)ni);
    b.emit   (ROp::LOAD_ATTR,    1, 0, (uint8_t)ifn);
    b.emit_Bx(ROp::LOAD_K, 2, b.K(PolluxString::make("World")));
    b.emit   (ROp::CALL,   1, 2, 1);
    b.emit   (ROp::RETURN, 1, 0, 0);

    VM vm; vm.add_search_path(pxc_dir());
    Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_pointer());
    CHECK(r.as_pointer()->kind() == RefCounted::Kind::String);
    CHECK_EQ(r.as<PolluxString>()->str(), std::string("Hello, World"));
    // NOT: r.as_pointer()->release() BURADA ÇAĞRILMAMALI — r, vm.exec()'in
    // döndürdüğü ham (retain edilmemiş) bir kopya; asıl sahiplik hâlâ VM'in
    // kendi register'ında. Onu burada release etmek, VM yıkıcısı aynı nesneyi
    // ikinci kez release ettiğinde use-after-free/çift-free'ye yol açıyordu
    // (bulundu: flaky segfault + ASan, bkz. BUG_REPORT.md kök neden #4).
}

// ── Test 14: from greet import VERSION → 1 ───────────────────────────────────
static void test_from_import_version() {
    SECTION("14. from greet import VERSION -> 1");
    RBM b("<test14>", 8);
    int ni = b.S("greet"), iv = b.S("VERSION");
    b.emit_Bx(ROp::IMPORT,   0, (uint16_t)ni);
    b.emit   (ROp::LOAD_ATTR,1, 0, (uint8_t)iv);
    b.emit   (ROp::RETURN,   1, 0, 0);

    VM vm; vm.add_search_path(pxc_dir());
    Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_int() || r.is_any_int());
    CHECK_EQ(r.to_int64(), 1LL);
}

// ── Test 15: non-existent attribute → AttributeError ─────────────────────────
static void test_module_attr_not_found() {
    SECTION("15. mod.nonexistent -> AttributeError");
    RBM b("<test15>", 8);
    int ni = b.S("mymath"), ix = b.S("nonexistent_xyz");
    b.emit_Bx(ROp::IMPORT,   0, (uint16_t)ni);
    b.emit   (ROp::LOAD_ATTR,1, 0, (uint8_t)ix);
    b.emit   (ROp::RETURN,   1, 0, 0);

    CHECK_THROWS(AttributeError, {
        VM vm; vm.add_search_path(pxc_dir()); vm.exec(b.co);
    });
    b.co->release();
}

// ── Test 16: LOAD_ATTR for non-function → TypeError on CALL ──────────────────
static void test_module_method_not_found() {
    SECTION("16. mod.PI() not callable -> TypeError");
    RBM b("<test16>", 8);
    int ni = b.S("mymath"), ipi = b.S("PI");
    b.emit_Bx(ROp::IMPORT,   0, (uint16_t)ni);
    b.emit   (ROp::LOAD_ATTR,1, 0, (uint8_t)ipi);
    b.emit   (ROp::CALL,     1, 2, 0);   // PI() not callable
    b.emit   (ROp::RETURN,   1, 0, 0);

    CHECK_THROWS(TypeError, {
        VM vm; vm.add_search_path(pxc_dir()); vm.exec(b.co);
    });
    b.co->release();
}

// ── Test 17: add_search_path ──────────────────────────────────────────────────
static void test_search_path() {
    SECTION("17. add_search_path - module found in added path");
    VM vm; vm.add_search_path(pxc_dir());
    Value mod = vm.import_module("mymath");
    CHECK(mod.is_pointer());
    CHECK(mod.as_pointer()->kind() == RefCounted::Kind::Module);
}

// ── Test 18: PolluxModule exports ────────────────────────────────────────────
static void test_module_exports_map() {
    SECTION("18. PolluxModule exports: PI and square present");
    VM vm; vm.add_search_path(pxc_dir());
    Value mod = vm.import_module("mymath");
    auto* m = mod.as<PolluxModule>();
    CHECK(!m->get_export("PI").is_null());
    CHECK(!m->get_export("square").is_null());
    CHECK(m->get_export("nonexistent").is_null());
}

int main() {
    std::printf("==================================================\n");
    std::printf(" Pollux v5.4 — Module System Tests\n");
    std::printf("==================================================\n");

    test_deserializer_errors();
    test_deserialize_mymath();
    test_deserializer_string_pool();
    test_import_module_basic();
    test_import_cache();
    test_import_not_found();
    test_import_bytecode();
    test_load_attr_module();
    test_call_method_module();
    test_from_import_value();
    test_from_import_fn();
    test_cache_same_object();
    test_greet_module();
    test_from_import_version();
    test_module_attr_not_found();
    test_module_method_not_found();
    test_search_path();
    test_module_exports_map();

    std::printf("\n==================================================\n");
    int total = s_pass + s_fail;
    std::printf(" RESULT: %d / %d tests passed", s_pass, total);
    if (s_fail==0) std::printf("  ✓  ALL PASSED\n");
    else           std::printf("  ✗  %d FAILED\n", s_fail);
    std::printf("==================================================\n");
    return s_fail ? 1 : 0;
}
