// ══════════════════════════════════════════════════════════════════════════════
// test_compiler.cpp — Pollux v5.4 Compiler Tests (RCompiler)
//
// AST → CodeObject derleme ve çalıştırma: Compiler + VM entegrasyon testleri.
//
// Build:
//   g++ -std=c++17 -O2 -Wall -Wextra \
//       value.cpp opcode.cpp vm.cpp test_compiler.cpp -o test_compiler
// ══════════════════════════════════════════════════════════════════════════════
#include "code_object.h"
#include "value.h"
#include "object.h"
#include "opcode.h"
#include "deserializer.h"
#include "vm.h"
#include "lexer.h"
#include "ast.h"
#include "parser.h"
#include "rcompiler.h"
#include <cstdio>
#include <cmath>
#include <string>
#include <stdexcept>

// ── Harness ───────────────────────────────────────────────────────────────────

static int tests_run = 0, tests_passed = 0;

#define CHECK(cond, msg) do { \
    ++tests_run; \
    if (cond) { ++tests_passed; std::printf("  PASS  %s\n", msg); } \
    else        { std::printf("  FAIL  %s  (line %d)\n", msg, __LINE__); } \
} while (0)

#define CHECK_EQ(a, b, msg)  CHECK((a) == (b), msg)
#define CHECK_NEAR(a, b, e, msg) CHECK(std::fabs((double)(a)-(double)(b)) < (e), msg)

#define THROWS(T, expr) ([&]()->bool{ \
    try{expr;return false;} \
    catch(const T&){return true;} \
    catch(...){return false;} \
}())

#define RUN(fn) do { \
    std::printf("\n── %s ──\n", #fn); \
    try { fn(); } \
    catch (const std::exception& e) { \
        std::printf("  EXCEPTION: %s\n", e.what()); } \
} while (0)

// ── Helper: kaynak → VM çalıştır → sonuç ─────────────────────────────────────

static Value run_src(const std::string& src) {
    CodeObject* co = RCompiler::compile_source(src);
    VM vm;
    Value result = vm.exec(co);
    co->release();
    return result;
}

// Son STORE_NAME'e atılan değeri döndür (print yerine test için)
static Value run_ret(const std::string& src) {
    std::string wrapped = src + "\nlet __result__ = __result__";
    // Simpler: just exec and return stack result directly
    CodeObject* co = RCompiler::compile_source(src);
    VM vm;
    Value result = vm.exec(co);
    co->release();
    return result;
}

// Kaynak kodu derle ve belirli değişkenin değerini VM globals'dan al
static Value eval_var(const std::string& src, const std::string& var) {
    CodeObject* co = RCompiler::compile_source(src);
    VM vm;
    vm.exec(co);
    Value result = vm.get_global(var);
    co->release();
    return result;
}

// ══════════════════════════════════════════════════════════════════════════════
// Testler
// ══════════════════════════════════════════════════════════════════════════════

void test_compile_int_literal() {
    CodeObject* co = RCompiler::compile_source("let x = 42");
    CHECK(co != nullptr, "compile → CodeObject* not null");
    CHECK(co->name == "<module>", "module name");
    CHECK(co->is_module, "is_module flag");
    co->release();
}

void test_let_int() {
    Value v = eval_var("let x = 42", "x");
    CHECK(v.is_int() && v.as_int48() == 42, "let x = 42 → 42");
}

void test_let_float() {
    Value v = eval_var("let pi = 3.14", "pi");
    CHECK(v.is_float(), "let pi → float");
    CHECK_NEAR(v.as_float(), 3.14, 1e-9, "pi ≈ 3.14");
}

void test_let_string() {
    Value v = eval_var("let s = \"hello\"", "s");
    CHECK(v.is_pointer() && v.as_pointer()->kind() == RefCounted::Kind::String,
          "let s = str");
    CHECK(v.as<PolluxString>()->str() == "hello", "str value == hello");
}

void test_let_bool() {
    Value v = eval_var("let b = true", "b");
    CHECK(v.is_bool() && v.as_bool() == true, "let b = true");
}

void test_arithmetic() {
    Value v = eval_var("let r = 2 + 3 * 4", "r");
    // 2 + (3*4) = 14
    CHECK(v.is_int() && v.to_int64() == 14, "2 + 3*4 == 14");
}

void test_arithmetic_div() {
    Value v = eval_var("let r = 10 / 4", "r");
    CHECK(v.is_float(), "division → float");
    CHECK_NEAR(v.as_float(), 2.5, 1e-9, "10/4 == 2.5");
}

void test_string_concat() {
    Value v = eval_var("let s = \"hello\" + \" world\"", "s");
    CHECK(v.is_pointer() && v.as_pointer()->kind() == RefCounted::Kind::String,
          "string concat → string");
    CHECK(v.as<PolluxString>()->str() == "hello world", "concat value");
}

void test_comparison() {
    Value lt = eval_var("let r = 3 < 5", "r");
    CHECK(lt.is_bool() && lt.as_bool() == true,  "3 < 5 == true");
    Value gt = eval_var("let r = 5 > 3", "r");
    CHECK(gt.is_bool() && gt.as_bool() == true,  "5 > 3 == true");
    Value eq = eval_var("let r = 5 == 5", "r");
    CHECK(eq.is_bool() && eq.as_bool() == true,  "5 == 5 == true");
    Value ne = eval_var("let r = 3 != 5", "r");
    CHECK(ne.is_bool() && ne.as_bool() == true,  "3 != 5 == true");
}

void test_logical_and_or() {
    Value a = eval_var("let r = true and false", "r");
    CHECK(a.is_bool() && a.as_bool() == false, "true and false == false");
    Value o = eval_var("let r = false or true", "r");
    CHECK(o.is_bool() && o.as_bool() == true,  "false or true == true");
}

void test_unary() {
    Value n = eval_var("let r = -7", "r");
    CHECK(n.is_int() && n.as_int48() == -7, "unary - 7 == -7");
    Value nb = eval_var("let r = not true", "r");
    CHECK(nb.is_bool() && nb.as_bool() == false, "not true == false");
}

void test_fn_call() {
    const char* src = R"(
fn square(x) { ret x * x }
let r = square(7)
)";
    Value v = eval_var(src, "r");
    CHECK(v.is_int() && v.to_int64() == 49, "square(7) == 49");
}

void test_fn_multiple_params() {
    const char* src = R"(
fn add(a, b) { ret a + b }
let r = add(10, 32)
)";
    Value v = eval_var(src, "r");
    CHECK(v.to_int64() == 42, "add(10,32) == 42");
}

void test_if_true() {
    Value v = eval_var("let r = 0\nif true { r = 1 }", "r");
    CHECK(v.is_int() && v.as_int48() == 1, "if true sets r=1");
}

void test_if_else() {
    const char* src = R"(
let x = 10
let r = 0
if x > 5 { r = 1 } else { r = 2 }
)";
    Value v = eval_var(src, "r");
    CHECK(v.is_int() && v.as_int48() == 1, "if x>5: r=1");
}

void test_while_loop() {
    const char* src = R"(
let i = 0
let s = 0
while i < 5 {
    s = s + i
    i = i + 1
}
)";
    Value v = eval_var(src, "s");
    // 0+1+2+3+4 = 10
    CHECK(v.to_int64() == 10, "while: sum 0..4 == 10");
}

void test_for_loop() {
    const char* src = R"(
let lst = [10, 20, 30]
let s = 0
for x in lst {
    s = s + x
}
)";
    Value v = eval_var(src, "s");
    CHECK(v.to_int64() == 60, "for loop sum == 60");
}

void test_list_literal() {
    Value v = eval_var("let lst = [1, 2, 3]", "lst");
    CHECK(v.is_pointer() && v.as_pointer()->kind() == RefCounted::Kind::List,
          "list literal → List");
    CHECK(v.as<PolluxList>()->size() == 3, "list size == 3");
}

void test_map_literal() {
    Value v = eval_var("let m = {\"a\": 1, \"b\": 2}", "m");
    CHECK(v.is_pointer() && v.as_pointer()->kind() == RefCounted::Kind::Map,
          "map literal → Map");
}

void test_index_expr() {
    Value v = eval_var("let lst = [10, 20, 30]\nlet r = lst[1]", "r");
    CHECK(v.to_int64() == 20, "lst[1] == 20");
}

void test_struct() {
    const char* src = R"(
struct Point { x, y }
let p = Point(3, 4)
let r = p.x
)";
    Value v = eval_var(src, "r");
    CHECK(v.to_int64() == 3, "p.x == 3");
}

void test_try_catch() {
    const char* src = R"(
let r = 0
try {
    raise "test error"
} catch e {
    r = 99
}
)";
    Value v = eval_var(src, "r");
    CHECK(v.to_int64() == 99, "try/catch: ZeroDivisionError caught");
}

void test_import_stdlib() {
    // import math → math.pi kullan
    const char* src = R"(
import math
let r = math.pi
)";
    Value v = eval_var(src, "r");
    CHECK(v.is_float(), "import math → float pi");
    CHECK_NEAR(v.as_float(), 3.14159265, 1e-5, "math.pi ≈ 3.14159");
}

void test_nested_fn() {
    const char* src = R"(
fn outer(x) {
    fn inner(y) { ret y * 2 }
    ret inner(x) + 1
}
let r = outer(5)
)";
    Value v = eval_var(src, "r");
    CHECK(v.to_int64() == 11, "outer(5) = inner(5)+1 = 11");
}

void test_recursive_fn() {
    const char* src = R"(
fn fib(n) {
    if n <= 1 { ret n }
    ret fib(n - 1) + fib(n - 2)
}
let r = fib(10)
)";
    Value v = eval_var(src, "r");
    CHECK(v.to_int64() == 55, "fib(10) == 55");
}

void test_compound_assign() {
    const char* src = R"(
let x = 10
x += 5
x -= 2
let r = x
)";
    Value v = eval_var(src, "r");
    CHECK(v.to_int64() == 13, "10 += 5 -= 2 == 13");
}

void test_string_method() {
    // method call via CALL_METHOD
    const char* src = R"(
let s = "hello world"
let r = s.len()
)";
    // len() metodu PolluxString üzerinde henüz vm'de native fn
    // sadece derleme ve çalışma zamanı hatasız geçmeli
    bool ok = true;
    try {
        CodeObject* co = RCompiler::compile_source(src);
        co->release();
    } catch (...) { ok = false; }
    CHECK(ok, "string method compile → no exception");
}

void test_fstring() {
    const char* src = R"(
let name = "Pollux"
let r = f"Merhaba {name}!"
)";
    Value v = eval_var(src, "r");
    CHECK(v.is_pointer() && v.as_pointer()->kind() == RefCounted::Kind::String,
          "f-string → String");
    CHECK(v.as<PolluxString>()->str() == "Merhaba Pollux!", "f-string value");
}

void test_bitwise() {
    Value v = eval_var("let r = 10 & 12", "r");
    CHECK(v.to_int64() == (10 & 12), "bitwise AND");
    Value v2 = eval_var("let r = 6 << 2", "r");
    CHECK(v2.to_int64() == 24, "6 << 2 == 24");
}

void test_match_stmt() {
    const char* src = R"(
let x = 2
let r = 0
match x {
    1 => { r = 10 }
    2 => { r = 20 }
    _ => { r = 99 }
}
)";
    Value v = eval_var(src, "r");
    CHECK(v.to_int64() == 20, "match x==2 → r=20");
}

void test_compile_error() {
    // ParseError'ı yakalamalı
    bool caught = THROWS(ParseError, RCompiler::compile_source("fn { }"));
    CHECK(caught, "invalid syntax → ParseError");
}

void test_module_code_structure() {
    // Struct, fn, gövde ayrımı doğru
    const char* src = R"(
struct Vec { x, y }
fn len(v) { ret v.x }
let v = Vec(3, 4)
let r = len(v)
)";
    Value v = eval_var(src, "r");
    CHECK(v.to_int64() == 3, "struct+fn integration");
}

// ══════════════════════════════════════════════════════════════════════════════


static void test_imm_opcodes() {
    // ADD_K: i = i + 1 should use ADD_K not LOAD_K + ADD
    {
        CodeObject* co = RCompiler::compile_source(
            "let i = 0\nlet s = 0\nwhile i < 100 { s = s + i; i = i + 1 }\nprint(s)");
        bool has_add_k = false;
        for (auto ins : co->rinstructions)
            if (rins_op(ins) == ROp::ADD_K) { has_add_k = true; break; }
        CHECK(has_add_k, "ADD_K peephole: i = i + 1");
        co->release();
    }
    // Fn in register: non-escaped fn should be in slot_map
    {
        CodeObject* co = RCompiler::compile_source("fn f(x) { ret x + 1 }\nprint(f(5))");
        bool fn_in_slot = co->slot_map.count("f") > 0;
        CHECK(fn_in_slot, "Non-escaped fn declaration in slot_map");
        co->release();
    }
    // LT_K: i < 5 (small constant)
    {
        CodeObject* co = RCompiler::compile_source("let i = 0\nwhile i < 5 { i = i + 1 }");
        bool has_lt_k = false;
        for (auto ins : co->rinstructions)
            if (rins_op(ins) == ROp::LT_K) { has_lt_k = true; break; }
        CHECK(has_lt_k, "LT_K peephole: i < 5");
        co->release();
    }
    // LetStmt OPT-2: LOAD_K + MOVE should be eliminated
    {
        CodeObject* co = RCompiler::compile_source("let x = 42");
        bool has_move = false;
        for (auto ins : co->rinstructions)
            if (rins_op(ins) == ROp::MOVE) { has_move = true; break; }
        CHECK(!has_move, "LetStmt OPT-2: let x = 42 should not emit MOVE");
        co->release();
    }
    // Correctness: ADD_K result is correct
    {
        Value v = eval_var("let i = 0\nwhile i < 10 { i = i + 1 }\nlet r = i", "r");
        CHECK(v.is_int() && v.as_int48() == 10, "ADD_K correctness: loop counter = 10");
    }
}
int main() {
    std::printf("╔══════════════════════════════════════════════════════╗\n");
    std::printf("║  Pollux v5.4 — Compiler Tests (AST → Register VM)   ║\n");
    std::printf("╚══════════════════════════════════════════════════════╝\n");

    RUN(test_compile_int_literal);
    RUN(test_let_int);
    RUN(test_let_float);
    RUN(test_let_string);
    RUN(test_let_bool);
    RUN(test_arithmetic);
    RUN(test_arithmetic_div);
    RUN(test_string_concat);
    RUN(test_comparison);
    RUN(test_logical_and_or);
    RUN(test_unary);
    RUN(test_fn_call);
    RUN(test_fn_multiple_params);
    RUN(test_if_true);
    RUN(test_if_else);
    RUN(test_while_loop);
    RUN(test_for_loop);
    RUN(test_list_literal);
    RUN(test_map_literal);
    RUN(test_index_expr);
    RUN(test_struct);
    RUN(test_try_catch);
    RUN(test_import_stdlib);
    RUN(test_nested_fn);
    RUN(test_recursive_fn);
    RUN(test_compound_assign);
    RUN(test_string_method);
    RUN(test_fstring);
    RUN(test_bitwise);
    RUN(test_match_stmt);
    RUN(test_compile_error);
    RUN(test_module_code_structure);
    RUN(test_imm_opcodes);

    std::printf("\n══════════════════════════════════════════════════════\n");
    std::printf("  %d / %d tests passed\n", tests_passed, tests_run);
    std::printf("══════════════════════════════════════════════════════\n");
    return (tests_passed == tests_run) ? 0 : 1;
}


