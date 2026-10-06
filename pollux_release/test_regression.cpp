// test_regression.cpp — Gap testleri: scope, string compare, map methods,
// recursion limits, negative indexing, cycle collector, truthiness,
// exception edge cases, pattern match, new opcodes.

#include <cstdio>
#include <cstring>
#include <string>
#include "rcompiler.h"
#include "vm.h"

// ── Helpers ──────────────────────────────────────────────────────────────────
static int tests_run = 0, tests_passed = 0;

#define CHECK(cond, msg) do { \
    ++tests_run; \
    if (cond) { ++tests_passed; } \
    else { std::printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while(0)

#define CHECK_EQ(a,b,msg) CHECK((a)==(b), msg)

#define RUN(fn) do { \
    std::printf("  %-45s ", #fn); \
    fn(); \
    std::printf("\n"); \
} while(0)

// run_stdout not needed for these tests — use eval_var + run_throws instead
// (VM doesn't expose print_hook; tests use observable state via variables)

static bool run_throws(const std::string& src, const std::string& exc_type = "") {
    CodeObject* co = RCompiler::compile_source(src);
    VM vm;
    bool threw = false;
    std::string got_type;
    try { vm.exec(co); }
    catch (const PolluxRaise& ex) {
        threw = true;
        if (ex.exc.is_pointer() &&
            ex.exc.as_pointer()->kind() == RefCounted::Kind::Exception)
            got_type = ex.exc.as<PolluxException>()->exc_type;
    }
    catch (const PolluxError& e) {
        threw = true;
        std::string w = e.what();
        // Extract type from "TypeName: message"
        auto colon = w.find(':');
        got_type = (colon != std::string::npos) ? w.substr(0, colon) : w;
    }
    catch (...) { threw = true; }
    co->release();
    if (!exc_type.empty() && threw) return got_type == exc_type;
    return threw;
}

// safe_eval_var: catches exceptions and returns null
static Value safe_eval_var(const std::string& src, const std::string& var) {
    CodeObject* co = RCompiler::compile_source(src);
    VM vm;
    try { vm.exec(co); } catch (...) {}
    Value v = vm.get_global(var);
    co->release();
    return v;
}

static Value run_val(const std::string& src) {
    CodeObject* co = RCompiler::compile_source(src);
    VM vm; vm.exec(co); co->release();
    return Value::make_null();
}

static Value eval_var(const std::string& src, const std::string& var) {
    CodeObject* co = RCompiler::compile_source(src);
    VM vm;
    try { vm.exec(co); }
    catch (const PolluxRaise& ex) {
        std::printf("[eval_var: unhandled PolluxRaise in test] ");
        co->release(); return Value::make_null();
    }
    catch (const std::exception& ex) {
        std::printf("[eval_var: C++ exception: %s] ", ex.what());
        co->release(); return Value::make_null();
    }
    Value v = vm.get_global(var);
    co->release();
    return v;
}
// exec_source: run and discard result (for side-effect tests)
static void exec_source(const std::string& src) {
    CodeObject* co = RCompiler::compile_source(src);
    VM vm; vm.exec(co); co->release();
}

// ── Scope Tests ───────────────────────────────────────────────────────────────
static void test_scope_for_isolated() {
    Value v = eval_var("let i = 99\nfor i in [1,2,3]{}\nlet r = i", "r");
    CHECK(v.is_int() && v.as_int48() == 99, "for loop var doesn't leak to outer scope");
}
static void test_scope_while_isolated() {
    Value v = eval_var("let x = 0\nwhile x < 3 { let y = x * 2; x = x + 1 }\nlet r = x", "r");
    CHECK(v.is_int() && v.as_int48() == 3, "while body let doesn't affect outer scope");
    // y should NOT exist in outer scope
    // (can't easily test absence, but at least x = 3 correct)
}
static void test_scope_nested_for() {
    Value v = eval_var("let i = 0\nlet j = 0\nfor i in [1,2]{ for j in [3,4]{} }\nlet ri=i\nlet rj=j", "ri");
    CHECK(v.is_int() && v.as_int48() == 0, "outer i unchanged after nested for");
}
static void test_scope_fn_no_leak() {
    Value v = eval_var("fn f() { let x = 42 }\nf()\nlet r = null\ntry{r=x}catch e{r=99}", "r");
    CHECK(v.is_int() && v.as_int48() == 99, "fn local x not visible in module scope");
}

// ── String Comparison ─────────────────────────────────────────────────────────
static void test_str_lt() {
    Value v = eval_var("let r = \"a\" < \"b\"", "r");
    CHECK(v.is_bool() && v.as_bool() == true, "\"a\" < \"b\" is true");
}
static void test_str_gt() {
    Value v = eval_var("let r = \"b\" > \"a\"", "r");
    CHECK(v.is_bool() && v.as_bool() == true, "\"b\" > \"a\" is true");
}
static void test_str_eq_content() {
    Value v = eval_var("let r = \"abc\" == \"abc\"", "r");
    CHECK(v.is_bool() && v.as_bool() == true, "\"abc\" == \"abc\" (content equality)");
}
static void test_str_neq_content() {
    Value v = eval_var("let r = \"abc\" != \"abd\"", "r");
    CHECK(v.is_bool() && v.as_bool() == true, "\"abc\" != \"abd\"");
}
static void test_str_sort() {
    Value v = eval_var("let l=[\"c\",\"a\",\"b\"]\nl.sort()\nlet r=l[0]", "r");
    CHECK(v.is_pointer() &&
          v.as_pointer()->kind() == RefCounted::Kind::String &&
          v.as<PolluxString>()->str() == "a", "string sort: first = \"a\"");
}

// ── Map New Methods ───────────────────────────────────────────────────────────
static void test_map_update() {
    Value v = eval_var("let a={\"x\":1}\nlet b={\"y\":2}\na.update(b)\nlet r=a[\"y\"]", "r");
    CHECK(v.is_int() && v.as_int48() == 2, "map.update() copies keys from other map");
}
static void test_map_pop_existing() {
    Value v = eval_var("let m={\"a\":42}\nlet r=m.pop(\"a\")", "r");
    CHECK(v.is_int() && v.as_int48() == 42, "map.pop() returns value of removed key");
}
static void test_map_pop_default() {
    Value v = eval_var("let m={}\nlet r=m.pop(\"x\",99)", "r");
    CHECK(v.is_int() && v.as_int48() == 99, "map.pop() missing key returns default");
}
static void test_map_pop_no_default_throws() {
    bool threw = run_throws("let m={}\nm.pop(\"x\")");
    CHECK(threw, "map.pop() missing key without default throws");
}
static void test_map_copy_independent() {
    Value v = eval_var("let a={\"x\":1}\nlet b=a.copy()\nb[\"x\"]=2\nlet r=a[\"x\"]", "r");
    CHECK(v.is_int() && v.as_int48() == 1, "map.copy() creates independent copy");
}

// ── Negative Indexing ─────────────────────────────────────────────────────────
static void test_list_neg_idx_last() {
    Value v = eval_var("let l=[10,20,30]\nlet r=l[-1]", "r");
    CHECK(v.is_int() && v.as_int48() == 30, "list[-1] is last element");
}
static void test_list_neg_idx_second_last() {
    Value v = eval_var("let l=[10,20,30]\nlet r=l[-2]", "r");
    CHECK(v.is_int() && v.as_int48() == 20, "list[-2] is second to last");
}
static void test_list_neg_idx_first() {
    Value v = eval_var("let l=[10,20,30]\nlet r=l[-3]", "r");
    CHECK(v.is_int() && v.as_int48() == 10, "list[-3] is first element");
}
static void test_list_neg_idx_oob() {
    bool threw = run_throws("let l=[1,2,3]\nlet r=l[-4]");
    CHECK(threw, "list[-4] on len-3 list throws IndexError");
}
static void test_str_neg_idx() {
    Value v = eval_var("let s=\"hello\"\nlet r=s[-1]", "r");
    CHECK(v.is_pointer() &&
          v.as<PolluxString>()->str() == "o", "string[-1] is last char");
}

// ── Recursion Limits ──────────────────────────────────────────────────────────
static void test_recursion_catchable() {
    Value v = eval_var(
        "fn f(n){ret f(n+1)}\n"
        "let r = null\n"
        "try{f(0)}catch e{r=e.type}", "r");
    CHECK(v.is_pointer() &&
          v.as<PolluxString>()->str() == "RecursionError",
          "RecursionError caught by try/catch");
}
static void test_mutual_recursion_limit() {
    bool threw = run_throws(
        "fn f(n){ret g(n+1)}\nfn g(n){ret f(n+1)}\nf(0)");
    CHECK(threw, "mutual infinite recursion → RecursionError");
}
static void test_normal_deep_recursion() {
    Value v = eval_var("fn f(n){if n<=0{ret 0}ret f(n-1)}\nlet r=f(500000)", "r");
    CHECK(v.is_int() && v.as_int48() == 0, "deep TCO recursion 500K works");
}

// ── Truthiness ────────────────────────────────────────────────────────────────
static void test_truthiness() {
    auto t = [](const char* src, bool expected, const char* msg) {
        std::string code = std::string("let r = 0\nif ") + src + " { r = 1 }";
        Value v = eval_var(code, "r");
        CHECK(v.is_int() && ((v.as_int48() == 1) == expected), msg);
    };
    // Falsy
    t("0",    false, "0 is falsy");
    t("0.0",  false, "0.0 is falsy");
    t("\"\"", false, "empty string is falsy");
    t("[]",   false, "empty list is falsy");
    t("{}",   false, "empty map is falsy");
    t("null", false, "null is falsy");
    t("false",false, "false is falsy");
    // Truthy
    t("1",    true,  "1 is truthy");
    t("-1",   true,  "-1 is truthy");
    t("0.1",  true,  "0.1 is truthy");
    t("\"x\"",true,  "non-empty string is truthy");
    t("[1]",  true,  "non-empty list is truthy");
    t("{\"a\":1}", true, "non-empty map is truthy");
    t("true", true,  "true is truthy");
}

// ── Exception Edge Cases ──────────────────────────────────────────────────────
static void test_exc_in_for_body() {
    Value v = eval_var(
        "let caught = 0\n"
        "for x in [1,2,3] {\n"
        "  try { if x == 2 { let _ = 1/0 } }\n"
        "  catch e { caught = caught + 1 }\n"
        "}\n"
        "let r = caught", "r");
    CHECK(v.is_int() && v.as_int48() == 1, "exception caught inside for loop body");
}
static void test_exc_traceback_access() {
    Value v = eval_var(
        "fn f() { let x = 1/0 }\n"
        "let tb = null\n"
        "try { f() } catch e { tb = e.traceback }\n"
        "let r = tb.len()", "r");
    CHECK(v.is_int() && v.as_int48() >= 1, "exception.traceback is accessible list");
}
static void test_exc_raise_custom() {
    Value v = eval_var(
        "let t = null\n"
        "try { raise \"myerr\" }\n"
        "catch e { t = e.type }", "t");
    CHECK(v.is_pointer() &&
          v.as<PolluxString>()->str() == "Exception",
          "raise string → Exception type");
}
static void test_exc_from_native() {
    bool threw = run_throws("let m={}\nm.pop(\"missing\")");
    CHECK(threw, "native map.pop missing key → exception");
}

// ── Cycle Collector ───────────────────────────────────────────────────────────
static void test_cycle_map_basic() {
    // Just shouldn't crash or leak (observable: runs to completion)
    Value v = eval_var(
        "let i = 0\n"
        "while i < 10000 {\n"
        "  let a = {}\n"
        "  let b = {}\n"
        "  a[\"b\"] = b\n"
        "  b[\"a\"] = a\n"
        "  i = i + 1\n"
        "}\n"
        "let r = 1", "r");
    CHECK(v.is_int() && v.as_int48() == 1, "10K map cycles collected without crash");
}
static void test_cycle_self_ref_list() {
    Value v = eval_var(
        "let x = []\nx.append(x)\nlet r = 1", "r");
    CHECK(v.is_int() && v.as_int48() == 1, "self-referential list handled");
}
static void test_cycle_chain() {
    Value v = eval_var(
        "let i = 0\n"
        "while i < 500 {\n"
        "  let head = {\"val\":0}\n"
        "  let cur = head\n"
        "  let j = 1\n"
        "  while j < 10 {\n"
        "    let next = {\"val\":j,\"prev\":cur}\n"
        "    cur[\"next\"] = next\n"
        "    cur = next\n"
        "    j = j + 1\n"
        "  }\n"
        "  cur[\"next\"] = head\n"
        "  i = i + 1\n"
        "}\n"
        "let r = 1", "r");
    CHECK(v.is_int() && v.as_int48() == 1, "500 deep cycle chains collected");
}

// ── New Opcodes Correctness ───────────────────────────────────────────────────
static void test_add_k_correctness() {
    Value v = eval_var(
        "let i = 0\nlet s = 0\n"
        "while i < 100 { s = s + i; i = i + 1 }\n"
        "let r = s", "r");
    CHECK(v.is_int() && v.as_int48() == 4950, "ADD_K: sum 0..99 = 4950");
}
static void test_lt_k_boundary() {
    Value v = eval_var(
        "let i = 0\nwhile i < 5 { i = i + 1 }\nlet r = i", "r");
    CHECK(v.is_int() && v.as_int48() == 5, "LT_K: i < 5 stops at exactly 5");
}
static void test_lte_k() {
    Value v = eval_var(
        "let i = 0\nwhile i <= 5 { i = i + 1 }\nlet r = i", "r");
    CHECK(v.is_int() && v.as_int48() == 6, "LTE_K: i <= 5 stops at exactly 6");
}
static void test_sub_k() {
    Value v = eval_var(
        "let i = 10\nlet s = 0\n"
        "while i > 0 { s = s + i; i = i - 1 }\n"
        "let r = s", "r");
    CHECK(v.is_int() && v.as_int48() == 55, "SUB_K: sum 10..1 = 55");
}

// ── Pattern Match ─────────────────────────────────────────────────────────────
static void test_match_int() {
    Value v = eval_var(
        "let x = 2\n"
        "let r = 0\n"
        "match x { 1=>{ r=1 } 2=>{ r=2 } _=>{ r=99 } }", "r");
    CHECK(v.is_int() && v.as_int48() == 2, "match: int literal arm 2");
}
static void test_match_string() {
    Value v = eval_var(
        "let s = \"hello\"\n"
        "let r = 0\n"
        "match s { \"hi\"=>{ r=1 } \"hello\"=>{ r=2 } _=>{ r=99 } }", "r");
    CHECK(v.is_int() && v.as_int48() == 2, "match: string literal arm");
}
static void test_match_wildcard() {
    Value v = eval_var(
        "let x = 42\n"
        "let r = 0\n"
        "match x { 1=>{ r=1 } _=>{ r=99 } }", "r");
    CHECK(v.is_int() && v.as_int48() == 99, "match: wildcard catches unmatched");
}
static void test_match_no_match_no_wildcard() {
    Value v = eval_var(
        "let x = 99\n"
        "let r = 0\n"
        "match x { 1=>{ r=1 } 2=>{ r=2 } }\n"
        "r = r + 1", "r");  // r stays 0, then +1 = 1
    CHECK(v.is_int() && v.as_int48() == 1, "match: no arm matches, no wildcard → skip");
}

// ── RC / Memory Correctness ───────────────────────────────────────────────────
static void test_rc_string_concat() {
    // Concatenation shouldn't double-free or leak
    Value v = eval_var(
        "let s = \"\"\n"
        "let i = 0\n"
        "while i < 1000 { s = s + \"x\"; i = i + 1 }\n"
        "let r = s.len()", "r");
    CHECK(v.is_int() && v.as_int48() == 1000, "RC: 1000 string concats correct");
}
static void test_rc_closure_upvalue() {
    Value v = eval_var(
        "fn make() {\n"
        "  let n = 0\n"
        "  fn inc() { n = n + 1; ret n }\n"
        "  ret inc\n"
        "}\n"
        "let c = make()\n"
        "c(); c(); c()\n"
        "let r = c()", "r");
    CHECK(v.is_int() && v.as_int48() == 4, "RC: closure upvalue shared correctly");
}
static void test_rc_struct_fields() {
    Value v = eval_var(
        "struct Node { val next }\n"
        "let head = null\n"
        "let i = 0\n"
        "while i < 100 {\n"
        "  head = Node(i, head)\n"
        "  i = i + 1\n"
        "}\n"
        "let r = head.val", "r");
    CHECK(v.is_int() && v.as_int48() == 99, "RC: struct linked list 100 nodes");
}

// ── main ──────────────────────────────────────────────────────────────────────
int main() {
    std::printf("╔══════════════════════════════════════════════════════╗\n");
    std::printf("║  Pollux v5.4 — Regression / Gap Tests               ║\n");
    std::printf("╚══════════════════════════════════════════════════════╝\n\n");

    std::printf("[ Scope ]\n");
    RUN(test_scope_for_isolated);
    RUN(test_scope_while_isolated);
    RUN(test_scope_nested_for);
    RUN(test_scope_fn_no_leak);

    std::printf("\n[ String Comparison ]\n");
    RUN(test_str_lt);
    RUN(test_str_gt);
    RUN(test_str_eq_content);
    RUN(test_str_neq_content);
    RUN(test_str_sort);

    std::printf("\n[ Map New Methods ]\n");
    RUN(test_map_update);
    RUN(test_map_pop_existing);
    RUN(test_map_pop_default);
    RUN(test_map_pop_no_default_throws);
    RUN(test_map_copy_independent);

    std::printf("\n[ Negative Indexing ]\n");
    RUN(test_list_neg_idx_last);
    RUN(test_list_neg_idx_second_last);
    RUN(test_list_neg_idx_first);
    RUN(test_list_neg_idx_oob);
    RUN(test_str_neg_idx);

    std::printf("\n[ Recursion Limits ]\n");
    RUN(test_recursion_catchable);
    RUN(test_mutual_recursion_limit);
    RUN(test_normal_deep_recursion);

    std::printf("\n[ Truthiness ]\n");
    RUN(test_truthiness);

    std::printf("\n[ Exception Edge Cases ]\n");
    RUN(test_exc_in_for_body);
    RUN(test_exc_traceback_access);
    RUN(test_exc_raise_custom);
    RUN(test_exc_from_native);

    std::printf("\n[ Cycle Collector ]\n");
    RUN(test_cycle_map_basic);
    RUN(test_cycle_self_ref_list);
    RUN(test_cycle_chain);

    std::printf("\n[ New Opcodes (ADD_K/LT_K/etc.) ]\n");
    RUN(test_add_k_correctness);
    RUN(test_lt_k_boundary);
    RUN(test_lte_k);
    RUN(test_sub_k);

    std::printf("\n[ Pattern Match ]\n");
    RUN(test_match_int);
    RUN(test_match_string);
    RUN(test_match_wildcard);
    RUN(test_match_no_match_no_wildcard);

    std::printf("\n[ RC / Memory ]\n");
    RUN(test_rc_string_concat);
    RUN(test_rc_closure_upvalue);
    RUN(test_rc_struct_fields);

    std::printf("\n══════════════════════════════════════════════════════\n");
    std::printf("  %d / %d tests passed\n", tests_passed, tests_run);
    std::printf("══════════════════════════════════════════════════════\n");
    return (tests_passed == tests_run) ? 0 : 1;
}
