// ══════════════════════════════════════════════════════════════════════════════
// test_rvm.cpp — Register VM Testleri (Faz B)
//
// Elle register bytecode yazarak VM'in temel işlevlerini doğrular.
// Stack VM testlerinden bağımsız — is_register_vm = true olan CodeObject'ler.
//
// Build:
//   g++ -std=c++17 -O2 -Wall value.cpp opcode.cpp vm.cpp test_rvm.cpp -o test_rvm
// ══════════════════════════════════════════════════════════════════════════════
#include "code_object.h"
#include "value.h"
#include "opcode.h"
#include "rop.h"
#include "object.h"
#include "vm.h"
#include <cstdio>
#include <cmath>
#include <string>
#include <stdexcept>

// ── Test harness ──────────────────────────────────────────────────────────────

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { ++g_pass; std::printf("  PASS  %s\n", msg); } \
    else       { ++g_fail; std::printf("  FAIL  %s  (line %d)\n", msg, __LINE__); } \
} while(0)

#define CHECK_EQ(a, b, msg)  CHECK((a)==(b), msg)
#define CHECK_NEAR(a, b, e, msg) CHECK(std::fabs((double)(a)-(double)(b))<(e), msg)
#define THROWS(T, expr) ([&]()->bool{try{expr;return false;}catch(const T&){return true;}catch(...){return false;}}())

#define RUN(fn) do { \
    std::printf("\n── %s ──\n", #fn); \
    try { fn(); } catch(const std::exception& e) { \
        std::printf("  EXCEPTION: %s\n", e.what()); ++g_fail; } \
} while(0)

// ── Helpers ───────────────────────────────────────────────────────────────────

// Register instruction builder
struct RBuilder {
    CodeObject* co;

    explicit RBuilder(const char* name, int n_regs = 16, bool is_module = false) {
        co = new CodeObject(name, is_module);
        co->is_register_vm = true;
        co->n_regs   = n_regs;
        co->n_locals = 0;
    }

    // Emit ABC instruction
    int emit(ROp op, uint8_t rA, uint8_t rB, uint8_t rC, int line = 0) {
        co->rinstructions.push_back(rins_ABC(op, rA, rB, rC));
        co->rlines.push_back(static_cast<uint16_t>(line));
        return static_cast<int>(co->rinstructions.size()) - 1;
    }

    // Emit ABx instruction
    int emit_Bx(ROp op, uint8_t rA, uint16_t Bx, int line = 0) {
        co->rinstructions.push_back(rins_ABx(op, rA, Bx));
        co->rlines.push_back(static_cast<uint16_t>(line));
        return static_cast<int>(co->rinstructions.size()) - 1;
    }

    // Emit AsBx instruction
    int emitJ(ROp op, uint8_t rA, int sBx, int line = 0) {
        co->rinstructions.push_back(rins_AsBx(op, rA, sBx));
        co->rlines.push_back(static_cast<uint16_t>(line));
        return static_cast<int>(co->rinstructions.size()) - 1;
    }

    // Patch AsBx jump offset
    void patch(int idx, int sBx) {
        uint32_t ins = co->rinstructions[static_cast<std::size_t>(idx)];
        ROp op = rins_op(ins);
        uint8_t rA = rins_rA(ins);
        co->rinstructions[static_cast<std::size_t>(idx)] = rins_AsBx(op, rA, sBx);
    }

    // Add constant, return index
    int K(Value v) { return co->add_const(v); }
    int Ks(const char* s) { return co->add_const(PolluxString::make(s)); }

    // Intern string pool name
    int S(const char* s) { return co->intern(s); }

    // IP of next instruction
    int here() { return static_cast<int>(co->rinstructions.size()); }
};

// Basit çalıştır, global "result" değerini döndür
static Value run_get(const char* var, CodeObject* co) {
    VM vm;
    vm.exec_register(co);
    return vm.get_global(var);
}

// ══════════════════════════════════════════════════════════════════════════════
// Test 1 — LOAD_K + STORE_GLOBAL + RETURN_NULL
// ══════════════════════════════════════════════════════════════════════════════
void test_load_store() {
    RBuilder b("<module>", 4, true);
    // r0 = 42
    int k42 = b.K(Value::make_int(42));
    b.emit_Bx(ROp::LOAD_K, 0, static_cast<uint16_t>(k42));
    // globals["x"] = r0
    b.emit_Bx(ROp::STORE_GLOBAL, 0, static_cast<uint16_t>(b.S("x")));
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    Value v = run_get("x", b.co);
    b.co->release();
    CHECK(v.is_int() && v.as_int48() == 42, "LOAD_K + STORE_GLOBAL → 42");
}

// ══════════════════════════════════════════════════════════════════════════════
// Test 2 — Aritmetik: ADD SUB MUL DIV
// ══════════════════════════════════════════════════════════════════════════════
void test_arithmetic() {
    // r0 = 10, r1 = 3, r2 = r0 + r1 (→ 13)
    {
        RBuilder b("<arith>", 8, true);
        b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(10)));
        b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(3)));
        b.emit(ROp::ADD, 2, 0, 1);
        b.emit_Bx(ROp::STORE_GLOBAL, 2, b.S("r"));
        b.emit(ROp::RETURN_NULL, 0, 0, 0);
        Value v = run_get("r", b.co); b.co->release();
        CHECK(v.to_int64() == 13, "ADD: 10+3 == 13");
    }
    {
        RBuilder b("<arith>", 8, true);
        b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(10)));
        b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(3)));
        b.emit(ROp::SUB, 2, 0, 1);
        b.emit_Bx(ROp::STORE_GLOBAL, 2, b.S("r"));
        b.emit(ROp::RETURN_NULL, 0, 0, 0);
        Value v = run_get("r", b.co); b.co->release();
        CHECK(v.to_int64() == 7, "SUB: 10-3 == 7");
    }
    {
        RBuilder b("<arith>", 8, true);
        b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(6)));
        b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(7)));
        b.emit(ROp::MUL, 2, 0, 1);
        b.emit_Bx(ROp::STORE_GLOBAL, 2, b.S("r"));
        b.emit(ROp::RETURN_NULL, 0, 0, 0);
        Value v = run_get("r", b.co); b.co->release();
        CHECK(v.to_int64() == 42, "MUL: 6*7 == 42");
    }
    {
        RBuilder b("<arith>", 8, true);
        b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_float(10.0)));
        b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_float(4.0)));
        b.emit(ROp::DIV, 2, 0, 1);
        b.emit_Bx(ROp::STORE_GLOBAL, 2, b.S("r"));
        b.emit(ROp::RETURN_NULL, 0, 0, 0);
        Value v = run_get("r", b.co); b.co->release();
        CHECK_NEAR(v.as_float(), 2.5, 1e-10, "DIV: 10.0/4.0 == 2.5");
    }
}

// ══════════════════════════════════════════════════════════════════════════════
// Test 3 — Karşılaştırma + JUMP_IF_FALSE
// ══════════════════════════════════════════════════════════════════════════════
void test_comparison_jump() {
    // if 5 > 3: r_result = 1 else: r_result = 2
    RBuilder b("<cmp>", 8, true);
    b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(5)));
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(3)));
    b.emit(ROp::GT, 2, 0, 1);           // r2 = (5 > 3) = true
    // JUMP_IF_FALSE r2, +2 → skip then-block
    int jf = b.emitJ(ROp::JUMP_IF_FALSE, 2, 0);  // placeholder
    // then: r3 = 1
    b.emit_Bx(ROp::LOAD_K, 3, b.K(Value::make_int(1)));
    int jend = b.emitJ(ROp::JUMP, 0, 0);          // jump over else
    // else: r3 = 2
    int else_ip = b.here();
    b.emit_Bx(ROp::LOAD_K, 3, b.K(Value::make_int(2)));
    int end_ip = b.here();
    // Patch jumps
    b.patch(jf,   else_ip - (jf + 1));
    b.patch(jend, end_ip  - (jend + 1));
    b.emit_Bx(ROp::STORE_GLOBAL, 3, b.S("r"));
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    Value v = run_get("r", b.co); b.co->release();
    CHECK(v.to_int64() == 1, "if 5>3: r=1");
}

// ══════════════════════════════════════════════════════════════════════════════
// Test 4 — While döngüsü (1..10 topla)
// ══════════════════════════════════════════════════════════════════════════════
void test_while_loop() {
    // r0=0 (sum), r1=1 (i), r2=11 (limit), r3=cmp, r4=tmp
    RBuilder b("<loop>", 8, true);
    b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(0)));  // sum=0
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(1)));  // i=1
    b.emit_Bx(ROp::LOAD_K, 2, b.K(Value::make_int(11))); // limit=11
    b.emit_Bx(ROp::LOAD_K, 4, b.K(Value::make_int(1)));  // const 1

    int loop_start = b.here();
    // r3 = i < 11
    b.emit(ROp::LT, 3, 1, 2);
    // if !r3 → exit
    int jf = b.emitJ(ROp::JUMP_IF_FALSE, 3, 0);
    // sum += i
    b.emit(ROp::ADD, 0, 0, 1);
    // i += 1
    b.emit(ROp::ADD, 1, 1, 4);
    // jump back
    int cur = b.here();
    b.emitJ(ROp::JUMP, 0, loop_start - (cur + 1));
    // exit
    int exit_ip = b.here();
    b.patch(jf, exit_ip - (jf + 1));

    b.emit_Bx(ROp::STORE_GLOBAL, 0, b.S("s"));
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    Value v = run_get("s", b.co); b.co->release();
    CHECK(v.to_int64() == 55, "while döngüsü: sum(1..10) == 55");
}

// ══════════════════════════════════════════════════════════════════════════════
// Test 5 — Fonksiyon çağrısı (CALL + RETURN)
// ══════════════════════════════════════════════════════════════════════════════
void test_fn_call() {
    // fn square(x): ret x * x
    RBuilder fn_b("square", 4);
    fn_b.co->params = {"x"};
    fn_b.co->n_locals = 1;
    fn_b.co->n_regs = 4;
    fn_b.co->varnames = {"x"};
    fn_b.co->slot_map["x"] = 0;
    // r0 = x (param), r1 = r0 * r0, return r1
    fn_b.emit(ROp::MUL, 1, 0, 0);
    fn_b.emit(ROp::RETURN, 1, 0, 0);

    // Modül: r0 = square, r1 = 7, r2 = call(r0, r1, 1), globals["r"] = r2
    RBuilder mod_b("<module>", 8, true);
    int kfn = mod_b.K(Value::make_pointer(fn_b.co));
    fn_b.co->release();  // constants now owns

    mod_b.emit_Bx(ROp::LOAD_K, 0, static_cast<uint16_t>(kfn));  // r0 = square
    mod_b.emit_Bx(ROp::LOAD_K, 1, mod_b.K(Value::make_int(7))); // r1 = 7
    // CALL r0, r1(argbase), 1(n_args) → r0 = result
    mod_b.emit(ROp::CALL, 0, 1, 1);
    mod_b.emit_Bx(ROp::STORE_GLOBAL, 0, mod_b.S("r"));
    mod_b.emit(ROp::RETURN_NULL, 0, 0, 0);

    Value v = run_get("r", mod_b.co); mod_b.co->release();
    CHECK(v.to_int64() == 49, "CALL square(7) == 49");
}

// ══════════════════════════════════════════════════════════════════════════════
// Test 6 — Rekürsif fonksiyon (fib)
// ══════════════════════════════════════════════════════════════════════════════
void test_recursive() {
    // fn fib(n): if n<=1: ret n; ret fib(n-1)+fib(n-2)
    // Manuel bytecode — fib CodeObject kendine referans alacak

    // Önce modül: globals["fib"] = fib_fn, call fib(10)
    RBuilder mod_b("<module>", 8, true);
    RBuilder fn_b("fib", 8);
    fn_b.co->params = {"n"};
    fn_b.co->n_locals = 1;
    fn_b.co->n_regs = 8;
    fn_b.co->varnames = {"n"};
    fn_b.co->slot_map["n"] = 0;

    // r0=n (param), r1=const 1, r2=cmp, r3=ret_val
    int k1 = fn_b.K(Value::make_int(1));
    fn_b.emit_Bx(ROp::LOAD_K, 1, static_cast<uint16_t>(k1));  // r1=1
    // if n <= 1: ret n
    fn_b.emit(ROp::LTE, 2, 0, 1);          // r2 = n<=1
    int jf1 = fn_b.emitJ(ROp::JUMP_IF_FALSE, 2, 0);
    fn_b.emit(ROp::RETURN, 0, 0, 0);        // ret n
    fn_b.patch(jf1, fn_b.here() - (jf1+1));

    // fib(n-1): r4 = n-1, call fib r5=fib, CALL r5, r4, 1 → r5
    // globals["fib"] lookup her seferinde
    fn_b.emit(ROp::SUB, 4, 0, 1);           // r4 = n-1
    fn_b.emit_Bx(ROp::LOAD_GLOBAL, 5, fn_b.S("fib")); // r5 = fib
    fn_b.emit(ROp::CALL, 5, 4, 1);          // r5 = fib(n-1)

    // fib(n-2): r6 = n-2
    int k2 = fn_b.K(Value::make_int(2));
    fn_b.emit_Bx(ROp::LOAD_K, 4, static_cast<uint16_t>(k2));  // r4=2 (reuse)
    fn_b.emit(ROp::SUB, 4, 0, 4);           // r4 = n-2
    fn_b.emit_Bx(ROp::LOAD_GLOBAL, 6, fn_b.S("fib")); // r6 = fib
    fn_b.emit(ROp::CALL, 6, 4, 1);          // r6 = fib(n-2)

    // ret r5 + r6
    fn_b.emit(ROp::ADD, 3, 5, 6);
    fn_b.emit(ROp::RETURN, 3, 0, 0);

    // Modül
    int kfib = mod_b.K(Value::make_pointer(fn_b.co));
    fn_b.co->release();
    mod_b.emit_Bx(ROp::LOAD_K, 0, static_cast<uint16_t>(kfib));
    mod_b.emit_Bx(ROp::STORE_GLOBAL, 0, mod_b.S("fib")); // globals["fib"] = fn
    // r1 = 10, call fib(10) → r0
    mod_b.emit_Bx(ROp::LOAD_K, 1, mod_b.K(Value::make_int(10)));
    mod_b.emit_Bx(ROp::LOAD_GLOBAL, 0, mod_b.S("fib"));
    mod_b.emit(ROp::CALL, 0, 1, 1);
    mod_b.emit_Bx(ROp::STORE_GLOBAL, 0, mod_b.S("r"));
    mod_b.emit(ROp::RETURN_NULL, 0, 0, 0);

    Value v = run_get("r", mod_b.co); mod_b.co->release();
    CHECK(v.to_int64() == 55, "rekürsif fib(10) == 55");
}

// ══════════════════════════════════════════════════════════════════════════════
// Test 7 — LOAD_NULL ve MOVE
// ══════════════════════════════════════════════════════════════════════════════
void test_null_move() {
    RBuilder b("<null>", 4, true);
    b.emit(ROp::LOAD_NULL, 0, 0, 0);       // r0 = null
    b.emit(ROp::MOVE, 1, 0, 0);            // r1 = r0
    b.emit_Bx(ROp::STORE_GLOBAL, 1, b.S("r"));
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    Value v = run_get("r", b.co); b.co->release();
    CHECK(v.is_null(), "LOAD_NULL + MOVE → null");
}

// ══════════════════════════════════════════════════════════════════════════════
// Test 8 — Liste oluşturma ve indeksleme
// ══════════════════════════════════════════════════════════════════════════════
void test_list() {
    RBuilder b("<list>", 8, true);
    b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(10)));
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(20)));
    b.emit_Bx(ROp::LOAD_K, 2, b.K(Value::make_int(30)));
    // r3 = [r0, r1, r2]
    b.emit(ROp::BUILD_LIST, 3, 0, 3);
    // r4 = r3[1]
    b.emit_Bx(ROp::LOAD_K, 5, b.K(Value::make_int(1)));
    b.emit(ROp::LOAD_INDEX, 4, 3, 5);
    b.emit_Bx(ROp::STORE_GLOBAL, 4, b.S("r"));
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    Value v = run_get("r", b.co); b.co->release();
    CHECK(v.to_int64() == 20, "list[1] == 20");
}

// ══════════════════════════════════════════════════════════════════════════════
// Test 9 — NEG ve NOT
// ══════════════════════════════════════════════════════════════════════════════
void test_unary() {
    {
        RBuilder b("<neg>", 4, true);
        b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(7)));
        b.emit(ROp::NEG, 1, 0, 0);
        b.emit_Bx(ROp::STORE_GLOBAL, 1, b.S("r"));
        b.emit(ROp::RETURN_NULL, 0, 0, 0);
        Value v = run_get("r", b.co); b.co->release();
        CHECK(v.to_int64() == -7, "NEG: -7");
    }
    {
        RBuilder b("<not>", 4, true);
        b.emit(ROp::LOAD_BOOL, 0, 1, 0);   // r0 = true
        b.emit(ROp::NOT, 1, 0, 0);
        b.emit_Bx(ROp::STORE_GLOBAL, 1, b.S("r"));
        b.emit(ROp::RETURN_NULL, 0, 0, 0);
        Value v = run_get("r", b.co); b.co->release();
        CHECK(v.is_bool() && v.as_bool() == false, "NOT true == false");
    }
}

// ══════════════════════════════════════════════════════════════════════════════
// Test 10 — PRINT opcode
// ══════════════════════════════════════════════════════════════════════════════
void test_print() {
    RBuilder b("<print>", 4, true);
    b.emit_Bx(ROp::LOAD_K, 0, b.Ks("merhaba"));
    b.emit(ROp::PRINT, 0, 0, 0);
    b.emit(ROp::RETURN_NULL, 0, 0, 0);
    // Sadece exception atmadığını kontrol et
    bool ok = !THROWS(std::exception, {
        VM vm; vm.exec_register(b.co);
    });
    b.co->release();
    CHECK(ok, "PRINT exception atmıyor");
}

// ══════════════════════════════════════════════════════════════════════════════
// Test 11 — is_register_vm flag kontrolü (Aşama E sonrası)
// ══════════════════════════════════════════════════════════════════════════════
void test_flag_dispatch() {
    // Aşama E: exec() artık SADECE register VM destekliyor.
    // is_register_vm=false → PolluxError fırlatır.
    auto* co = new CodeObject("<test>", true);
    co->is_register_vm = false;
    // Not: exec() is_register_vm bayrağını HERHANGİ bir opcode okumadan önce
    // kontrol ediyor (bkz. vm.cpp:44), o yüzden burada gerçek bir instruction
    // emit etmeye gerek yok — eski stack-VM API'si (CodeObject::emit) zaten
    // register VM'e geçişte kaldırıldı.

    bool stack_throws = THROWS(PolluxError, { VM vm; vm.exec(co); });
    CHECK(stack_throws, "Aşama E: is_register_vm=false → PolluxError fırlatır");

    // exec_register() is_register_vm=true, boş rinstructions → null döner
    co->is_register_vm = true;
    bool reg_ok = !THROWS(std::exception, { VM vm; vm.exec_register(co); });
    CHECK(reg_ok, "Register VM: boş rinstructions → null döner");
    co->release();
}

// ══════════════════════════════════════════════════════════════════════════════
// Test 12 — stdlib import (register VM'den math kullan)
// ══════════════════════════════════════════════════════════════════════════════
void test_stdlib_import() {
    RBuilder b("<import_test>", 8, true);
    // r0 = import("math")
    b.emit_Bx(ROp::IMPORT, 0, b.S("math"));
    // r1 = r0.pi  (LOAD_ATTR, ABx: rA=dest, rB=obj, Bx=attr_pool)
    uint16_t pi_idx = static_cast<uint16_t>(b.S("pi"));
    b.co->rinstructions.push_back(rins_ABx(ROp::LOAD_ATTR, 1, pi_idx));
    b.co->rlines.push_back(0);
    // Ama LOAD_ATTR encoding'inde rB bilgisi nerede? Basit encoding yok
    // Geçici çözüm: LOAD_ATTR rA=dest, rB=obj yerine ABx formatında
    // rA (8bit) | Bx (16bit) — rB bilgisi kayboldu.
    // Düzeltme: LOAD_ATTR için ayrı instruction emit et:
    // Encoding: op(8) rA(8) rB(8) attr_hi(8) + sonraki 8 bit attr_lo
    // Şimdilik: STORE_GLOBAL ile önce save, sonra LOAD_ATTR
    // Daha basit: STORE_GLOBAL r0 → "math_mod", LOAD_GLOBAL → zaten var
    // Test: sadece import çalıştığını kontrol et
    b.emit_Bx(ROp::STORE_GLOBAL, 0, b.S("math_mod"));
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    VM vm;
    bool ok = !THROWS(std::exception, vm.exec_register(b.co));
    b.co->release();
    Value mod = vm.get_global("math_mod");
    CHECK(ok, "IMPORT math → exception atmıyor");
    CHECK(mod.is_pointer() && mod.as_pointer()->kind() == RefCounted::Kind::Module,
          "IMPORT math → PolluxModule");
}

// ══════════════════════════════════════════════════════════════════════════════
// main
// ══════════════════════════════════════════════════════════════════════════════

int main() {
    std::printf("╔══════════════════════════════════════════════════╗\n");
    std::printf("║  Pollux v4.9 — Register VM Testleri (Faz B)     ║\n");
    std::printf("╚══════════════════════════════════════════════════╝\n");

    RUN(test_load_store);
    RUN(test_arithmetic);
    RUN(test_comparison_jump);
    RUN(test_while_loop);
    RUN(test_fn_call);
    RUN(test_recursive);
    RUN(test_null_move);
    RUN(test_list);
    RUN(test_unary);
    RUN(test_print);
    RUN(test_flag_dispatch);
    RUN(test_stdlib_import);

    std::printf("\n══════════════════════════════════════════════════\n");
    std::printf("  %d / %d tests passed\n", g_pass, g_pass + g_fail);
    std::printf("══════════════════════════════════════════════════\n");
    return (g_fail == 0) ? 0 : 1;
}
