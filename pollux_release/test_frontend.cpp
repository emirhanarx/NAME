// ══════════════════════════════════════════════════════════════════════════════
// test_frontend.cpp — Lexer + Parser (Faz 4.6.1 / 4.6.2 / 4.6.3)
//
// Build (frontend-only — vm.cpp gerekmez):
//   g++ -std=c++17 -O2 -Wall -Wextra test_frontend.cpp -o test_frontend
// ══════════════════════════════════════════════════════════════════════════════
#include "lexer.h"
#include "ast.h"
#include "parser.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

// ── Harness ───────────────────────────────────────────────────────────────────

static int tests_run = 0, tests_passed = 0;

#define CHECK(cond, msg) do { \
    ++tests_run; \
    if (cond) { ++tests_passed; std::printf("  PASS  %s\n", msg); } \
    else        { std::printf("  FAIL  %s  (line %d)\n", msg, __LINE__); } \
} while (0)

#define THROWS(T, expr) ([&]()->bool{ try{expr;return false;}catch(const T&){return true;}catch(...){return false;}}())

#define RUN(fn) do { \
    std::printf("\n── %s ──\n", #fn); \
    try { fn(); } catch(const std::exception& e) { \
        std::printf("  EXCEPTION: %s\n", e.what()); } \
} while (0)

// ── Helpers ───────────────────────────────────────────────────────────────────

static std::vector<Token> lex(const std::string& src) {
    return Lexer(src).tokenize();
}

static Program parse(const std::string& src) {
    auto toks = lex(src);
    return Parser(std::move(toks)).parse();
}

// ══════════════════════════════════════════════════════════════════════════════
// Lexer testleri
// ══════════════════════════════════════════════════════════════════════════════

void test_lex_integers() {
    auto t = lex("42 0 1000");
    CHECK(t[0].type == TT::INT && t[0].as_int() == 42,  "42 → INT(42)");
    CHECK(t[1].type == TT::INT && t[1].as_int() == 0,   "0  → INT(0)");
    CHECK(t[2].type == TT::INT && t[2].as_int() == 1000,"1000 → INT(1000)");
}

void test_lex_floats() {
    auto t = lex("3.14 0.5");
    CHECK(t[0].type == TT::FLOAT, "3.14 → FLOAT");
    CHECK(std::fabs(t[0].as_float() - 3.14) < 1e-10, "3.14 value correct");
}

void test_lex_strings() {
    auto t = lex("\"hello\" \"world\"");
    CHECK(t[0].type == TT::STR && t[0].as_str() == "hello", "\"hello\" → STR");
    CHECK(t[1].type == TT::STR && t[1].as_str() == "world", "\"world\" → STR");
}

void test_lex_string_escapes() {
    auto t = lex("\"a\\nb\"");
    CHECK(t[0].type == TT::STR && t[0].as_str() == "a\nb", "escape \\n");
}

void test_lex_bools() {
    auto t = lex("true false");
    CHECK(t[0].type == TT::BOOL && t[0].as_bool() == true,  "true → BOOL(true)");
    CHECK(t[1].type == TT::BOOL && t[1].as_bool() == false, "false → BOOL(false)");
}

void test_lex_keywords() {
    auto t = lex("fn let mut const if else for in while return struct import");
    CHECK(t[0].type == TT::FN,     "fn");
    CHECK(t[1].type == TT::LET,    "let");
    CHECK(t[2].type == TT::MUT,    "mut");
    CHECK(t[3].type == TT::CONST,  "const");
    CHECK(t[4].type == TT::IF,     "if");
    CHECK(t[5].type == TT::ELSE,   "else");
    CHECK(t[6].type == TT::FOR,    "for");
    CHECK(t[7].type == TT::IN,     "in");
    CHECK(t[8].type == TT::WHILE,  "while");
    CHECK(t[9].type == TT::RETURN, "return");
    CHECK(t[10].type == TT::STRUCT,"struct");
    CHECK(t[11].type == TT::IMPORT,"import");
}

void test_lex_operators() {
    auto t = lex("+ - * / % == != <= >= << >> |> => ->");
    CHECK(t[0].type == TT::PLUS,      "+");
    CHECK(t[1].type == TT::MINUS,     "-");
    CHECK(t[2].type == TT::STAR,      "*");
    CHECK(t[3].type == TT::SLASH,     "/");
    CHECK(t[4].type == TT::MOD,       "%");
    CHECK(t[5].type == TT::EQ,        "==");
    CHECK(t[6].type == TT::NEQ,       "!=");
    CHECK(t[7].type == TT::LTE,       "<=");
    CHECK(t[8].type == TT::GTE,       ">=");
    CHECK(t[9].type == TT::LSHIFT,    "<<");
    CHECK(t[10].type == TT::RSHIFT,   ">>");
    CHECK(t[11].type == TT::PIPE_GT,  "|>");
    CHECK(t[12].type == TT::FAT_ARROW,"=>");
    CHECK(t[13].type == TT::ARROW,    "->");
}

void test_lex_compound_assign() {
    auto t = lex("+= -= *= /=");
    CHECK(t[0].type == TT::PLUS_EQ,  "+=");
    CHECK(t[1].type == TT::MINUS_EQ, "-=");
    CHECK(t[2].type == TT::STAR_EQ,  "*=");
    CHECK(t[3].type == TT::SLASH_EQ, "/=");
}

void test_lex_range() {
    auto t = lex(".. ..=");
    CHECK(t[0].type == TT::DOTDOT,   "..");
    CHECK(t[1].type == TT::DOTDOTEQ, "..=");
}

void test_lex_fstring() {
    auto t = lex("f\"hello {name}!\"");
    CHECK(t[0].type == TT::FSTR, "f-string → FSTR");
    const auto& parts = t[0].as_fstr();
    CHECK(parts.size() == 3, "f-string 3 part");
    CHECK(parts[0].kind == FStrPart::Kind::Lit  && parts[0].text == "hello ", "lit part");
    CHECK(parts[1].kind == FStrPart::Kind::Expr && parts[1].text == "name",   "expr part");
    CHECK(parts[2].kind == FStrPart::Kind::Lit  && parts[2].text == "!",      "trailing lit");
}

void test_lex_line_numbers() {
    auto t = lex("a\nb\nc");
    CHECK(t[0].line == 1, "first ident line 1");
    CHECK(t[2].line == 2, "second ident line 2");
    CHECK(t[4].line == 3, "third ident line 3");
}

void test_lex_comment_skip() {
    auto t = lex("a # comment\nb");
    // a, NEWLINE, b, EOF — comment skipped
    CHECK(t[0].type == TT::IDENT && t[0].as_str() == "a", "a before comment");
    CHECK(t[1].type == TT::NEWLINE, "newline after comment");
    CHECK(t[2].type == TT::IDENT && t[2].as_str() == "b", "b after comment line");
}

void test_lex_slash_slash_comment() {
    // // is now integer division, test # comment instead
    auto t = lex("x # this is a comment\ny");
    CHECK(t[0].as_str() == "x", "x before # comment");
    // after # comment, next token is y
    CHECK(t[1].as_str() == "y", "y after // comment line");
}

void test_lex_unknown_char_throws() {
    CHECK(THROWS(LexerError, lex("$")), "unknown char '$' → LexerError");
}

void test_lex_unclosed_string_throws() {
    CHECK(THROWS(LexerError, lex("\"unclosed")), "unclosed string → LexerError");
}

void test_lex_eof() {
    auto t = lex("");
    CHECK(t.back().type == TT::EOF_, "empty input → EOF_");
}

// ══════════════════════════════════════════════════════════════════════════════
// Parser testleri
// ══════════════════════════════════════════════════════════════════════════════

// Helper: get first stmt variant
template<typename T>
const T& first_stmt(const Program& p) {
    return std::get<T>(p.declarations[0]->v);
}

void test_parse_let() {
    auto p = parse("let x = 42");
    const auto& ls = first_stmt<LetStmt>(p);
    CHECK(ls.name == "x",        "let name == x");
    CHECK(!ls.mutable_,          "let is immutable");
    CHECK(!ls.constant,          "let is not const");
    const auto& num = std::get<NumberLit>(ls.value->v);
    CHECK(num.is_int && num.ival == 42, "let value == 42");
}

void test_parse_mut() {
    auto p = parse("mut x = 0");
    const auto& ls = first_stmt<LetStmt>(p);
    CHECK(ls.mutable_, "mut is mutable");
}

void test_parse_let_type_hint() {
    auto p = parse("let x: int = 5");
    const auto& ls = first_stmt<LetStmt>(p);
    CHECK(ls.type_hint.has_value() && ls.type_hint.value() == "int",
          "type hint int");
}

void test_parse_fn_decl() {
    auto p = parse("fn add(a, b) { ret a }");
    const auto& fn = first_stmt<FnDecl>(p);
    CHECK(fn.name == "add",      "fn name == add");
    CHECK(fn.params.size() == 2,"fn 2 params");
    CHECK(fn.params[0].name == "a", "param 0 == a");
    CHECK(fn.params[1].name == "b", "param 1 == b");
}

void test_parse_fn_return_type() {
    auto p = parse("fn id(x: int) -> int { ret x }");
    const auto& fn = first_stmt<FnDecl>(p);
    CHECK(fn.return_type.has_value() && fn.return_type.value() == "int",
          "return type int");
    CHECK(fn.params[0].type_hint.has_value() && fn.params[0].type_hint.value() == "int",
          "param type hint int");
}

void test_parse_if_else() {
    auto p = parse("if x > 0 { let a = 1 } else { let b = 2 }");
    const auto& is = first_stmt<IfStmt>(p);
    CHECK(!is.body.empty(),      "if body non-empty");
    CHECK(!is.else_body.empty(), "else body non-empty");
}

void test_parse_while() {
    auto p = parse("while x < 10 { x += 1 }");
    const auto& ws = first_stmt<WhileStmt>(p);
    CHECK(!ws.condition->v.valueless_by_exception(), "while condition exists");
    CHECK(!ws.body.empty(), "while body non-empty");
}

void test_parse_for() {
    auto p = parse("for i in items { print(i) }");
    const auto& fs = first_stmt<ForStmt>(p);
    CHECK(fs.var == "i",          "for var == i");
    CHECK(!fs.parallel,           "not parallel");
    CHECK(!fs.body.empty(),       "for body non-empty");
}

void test_parse_parallel_for() {
    auto p = parse("parallel for i in items { }");
    const auto& fs = first_stmt<ForStmt>(p);
    CHECK(fs.parallel, "parallel for");
}

void test_parse_struct() {
    auto p = parse("struct Point { x, y }");
    const auto& sd = first_stmt<StructDecl>(p);
    CHECK(sd.name == "Point",        "struct name");
    CHECK(sd.fields.size() == 2,     "2 fields");
    CHECK(sd.fields[0] == "x",       "field x");
    CHECK(sd.fields[1] == "y",       "field y");
}

void test_parse_struct_method() {
    auto p = parse("fn Point.len(self) -> float { ret 0.0 }");
    const auto& smd = first_stmt<StructMethodDecl>(p);
    CHECK(smd.struct_name  == "Point", "struct_name");
    CHECK(smd.method_name  == "len",   "method_name");
    CHECK(smd.return_type.value() == "float", "return type float");
}

void test_parse_import() {
    auto p = parse("import math");
    const auto& is = first_stmt<ImportStmt>(p);
    CHECK(is.module == "math", "import math");
}

void test_parse_import_alias() {
    auto p = parse("import math as m");
    const auto& is = first_stmt<ImportStmt>(p);
    CHECK(is.alias.value() == "m", "import alias m");
}

void test_parse_from_import() {
    auto p = parse("from math import sqrt");
    const auto& fi = first_stmt<FromImportStmt>(p);
    CHECK(fi.module == "math",            "from module math");
    CHECK(fi.names[0].first == "sqrt",    "import sqrt");
}

void test_parse_try_catch() {
    auto p = parse("try { raise \"err\" } catch e { print(e) }");
    const auto& tc = first_stmt<TryCatch>(p);
    CHECK(!tc.try_body.empty(),   "try body");
    CHECK(tc.err_var == "e",      "catch var e");
    CHECK(!tc.catch_body.empty(), "catch body");
}

void test_parse_raise() {
    auto p = parse("raise \"oops\"");
    const auto& rs = first_stmt<RaiseStmt>(p);
    const auto& sl = std::get<StrLit>(rs.value->v);
    CHECK(sl.value == "oops", "raise string");
}

void test_parse_binary_expr() {
    auto p = parse("let r = 2 + 3 * 4");
    const auto& ls = first_stmt<LetStmt>(p);
    // Top-level should be +
    const auto& add = std::get<BinOp>(ls.value->v);
    CHECK(add.op == "+", "top-level op is +");
    // Right side should be *
    const auto& mul = std::get<BinOp>(add.right->v);
    CHECK(mul.op == "*", "right side op is *");
}

void test_parse_comparison() {
    auto p = parse("let r = a == b");
    const auto& ls = first_stmt<LetStmt>(p);
    const auto& eq = std::get<BinOp>(ls.value->v);
    CHECK(eq.op == "==", "== operator");
}

void test_parse_unary_neg() {
    auto p = parse("let x = -5");
    const auto& ls = first_stmt<LetStmt>(p);
    const auto& un = std::get<UnaryOp>(ls.value->v);
    CHECK(un.op == "-", "unary -");
}

void test_parse_list_literal() {
    auto p = parse("let lst = [1, 2, 3]");
    const auto& ls = first_stmt<LetStmt>(p);
    const auto& ll = std::get<ListLit>(ls.value->v);
    CHECK(ll.elements.size() == 3, "list 3 elements");
}

void test_parse_map_literal() {
    auto p = parse("let m = {\"a\": 1, \"b\": 2}");
    const auto& ls = first_stmt<LetStmt>(p);
    const auto& ml = std::get<MapLit>(ls.value->v);
    CHECK(ml.pairs.size() == 2, "map 2 pairs");
}

void test_parse_index_expr() {
    auto p = parse("let x = lst[0]");
    const auto& ls = first_stmt<LetStmt>(p);
    const auto& ie = std::get<IndexExpr>(ls.value->v);
    CHECK(!ie.obj->v.valueless_by_exception(), "index obj");
}

void test_parse_attr_expr() {
    auto p = parse("let x = p.x");
    const auto& ls = first_stmt<LetStmt>(p);
    const auto& ae = std::get<AttrExpr>(ls.value->v);
    CHECK(ae.name == "x", "attr name x");
}

void test_parse_method_call() {
    auto p = parse("lst.push(99)");
    const auto& es = first_stmt<ExprStmt>(p);
    const auto& mc = std::get<MethodCallExpr>(es.expr->v);
    CHECK(mc.method == "push",    "method push");
    CHECK(mc.args.size() == 1,    "1 arg");
}

void test_parse_assign_compound() {
    auto p = parse("x += 1");
    const auto& as = first_stmt<AssignStmt>(p);
    CHECK(as.op == "+=", "compound +=");
}

void test_parse_range() {
    auto p = parse("let r = 0..10");
    const auto& ls = first_stmt<LetStmt>(p);
    const auto& re = std::get<RangeExpr>(ls.value->v);
    CHECK(!re.inclusive, ".. not inclusive");
}

void test_parse_range_inclusive() {
    auto p = parse("let r = 0..=10");
    const auto& ls = first_stmt<LetStmt>(p);
    const auto& re = std::get<RangeExpr>(ls.value->v);
    CHECK(re.inclusive, "..= inclusive");
}

void test_parse_return_stmt() {
    auto p = parse("fn f() { return 42 }");
    const auto& fn = first_stmt<FnDecl>(p);
    const auto& rs = std::get<ReturnStmt>(fn.body[0]->v);
    const auto& nl = std::get<NumberLit>(rs.value->v);
    CHECK(nl.ival == 42, "return 42");
}

void test_parse_nested_fn_call() {
    auto p = parse("let x = f(g(1), 2)");
    const auto& ls = first_stmt<LetStmt>(p);
    const auto& fc = std::get<FnCall>(ls.value->v);
    CHECK(fc.args.size() == 2, "outer call 2 args");
    // First arg should be a FnCall g(1)
    const auto& inner = std::get<FnCall>(fc.args[0]->v);
    const auto& ig = std::get<Ident>(inner.callee->v);
    CHECK(ig.name == "g", "inner call g");
}

void test_parse_error_throws() {
    CHECK(THROWS(ParseError, parse("fn { }")),   "fn without name → ParseError");
    CHECK(THROWS(ParseError, parse("let = 5")),  "let without name → ParseError");
}

void test_parse_print_stmt() {
    auto p = parse("print(42)");
    const auto& ps = first_stmt<PrintStmt>(p);
    const auto& nl = std::get<NumberLit>(ps.value->v);
    CHECK(nl.ival == 42, "print(42)");
}

void test_parse_match_stmt() {
    auto p = parse("match x { 1 => { let a = 1 } _ => { let b = 2 } }");
    const auto& ms = first_stmt<MatchStmt>(p);
    CHECK(ms.arms.size() == 2,       "2 match arms");
    CHECK(ms.arms[0].pattern != nullptr, "first arm has pattern");
    CHECK(ms.arms[1].pattern == nullptr, "wildcard arm has nullptr pattern");
}

// ══════════════════════════════════════════════════════════════════════════════
// main
// ══════════════════════════════════════════════════════════════════════════════

int main() {
    std::printf("╔═════════════════════════════════════════════════════╗\n");
    std::printf("║  Pollux v4.9 — Frontend Testleri (Lexer + Parser)   ║\n");
    std::printf("╚═════════════════════════════════════════════════════╝\n");

    // Lexer
    RUN(test_lex_integers);
    RUN(test_lex_floats);
    RUN(test_lex_strings);
    RUN(test_lex_string_escapes);
    RUN(test_lex_bools);
    RUN(test_lex_keywords);
    RUN(test_lex_operators);
    RUN(test_lex_compound_assign);
    RUN(test_lex_range);
    RUN(test_lex_fstring);
    RUN(test_lex_line_numbers);
    RUN(test_lex_comment_skip);
    RUN(test_lex_slash_slash_comment);
    RUN(test_lex_unknown_char_throws);
    RUN(test_lex_unclosed_string_throws);
    RUN(test_lex_eof);

    // Parser
    RUN(test_parse_let);
    RUN(test_parse_mut);
    RUN(test_parse_let_type_hint);
    RUN(test_parse_fn_decl);
    RUN(test_parse_fn_return_type);
    RUN(test_parse_if_else);
    RUN(test_parse_while);
    RUN(test_parse_for);
    RUN(test_parse_parallel_for);
    RUN(test_parse_struct);
    RUN(test_parse_struct_method);
    RUN(test_parse_import);
    RUN(test_parse_import_alias);
    RUN(test_parse_from_import);
    RUN(test_parse_try_catch);
    RUN(test_parse_raise);
    RUN(test_parse_binary_expr);
    RUN(test_parse_comparison);
    RUN(test_parse_unary_neg);
    RUN(test_parse_list_literal);
    RUN(test_parse_map_literal);
    RUN(test_parse_index_expr);
    RUN(test_parse_attr_expr);
    RUN(test_parse_method_call);
    RUN(test_parse_assign_compound);
    RUN(test_parse_range);
    RUN(test_parse_range_inclusive);
    RUN(test_parse_return_stmt);
    RUN(test_parse_nested_fn_call);
    RUN(test_parse_error_throws);
    RUN(test_parse_print_stmt);
    RUN(test_parse_match_stmt);

    std::printf("\n══════════════════════════════════════════════════════\n");
    std::printf("  %d / %d tests passed\n", tests_passed, tests_run);
    std::printf("══════════════════════════════════════════════════════\n");
    return (tests_passed == tests_run) ? 0 : 1;
}

// ══════════════════════════════════════════════════════════════════════════════
// TypeChecker testleri
// ══════════════════════════════════════════════════════════════════════════════
#include "typechecker.h"

static std::vector<TypeError_> tc(const std::string& src) {
    auto toks = lex(src);
    auto prog = Parser(std::move(toks)).parse();
    return typecheck(prog);
}
static bool has_no_err(const std::string& src) { return tc(src).empty(); }
static bool has_err(const std::string& src)    { return !tc(src).empty(); }

void test_tc_let_infer() {
    CHECK(has_no_err("let x = 42"),        "let x = 42 → no error");
    CHECK(has_no_err("let s = \"hello\""), "let s = str → no error");
}

void test_tc_type_hint_ok() {
    CHECK(has_no_err("let x: int = 5"),    "let x: int = 5 → ok");
    CHECK(has_no_err("let s: str = \"a\""),"let s: str = 'a' → ok");
}

void test_tc_type_hint_mismatch() {
    CHECK(has_err("let x: int = \"hello\""), "let x: int = str → error");
    CHECK(has_err("let x: str = 42"),        "let x: str = int → error");
}

void test_tc_fn_return_type() {
    CHECK(has_no_err("fn f() -> int { ret 5 }"),   "fn -> int, ret int → ok");
    CHECK(has_err("fn f() -> int { ret \"bad\" }"), "fn -> int, ret str → error");
}

void test_tc_assign_compat() {
    // x tipi int olarak çıkarılır, sonra str atanırsa hata
    CHECK(has_err("let x = 5\nx = \"str\""), "int var ← str → error");
}

void test_tc_struct_decl() {
    CHECK(has_no_err("struct Point { x, y }"), "struct decl → no error");
}

void test_tc_any_compat() {
    // Any olan değişkene herhangi bir şey atanabilir
    CHECK(has_no_err("let x = 5\nlet y = x"),  "inferred types → no error");
}

void test_tc_binop_types() {
    // Tipler çıkarılıyor — hata yok (Any geçişken)
    CHECK(has_no_err("let r = 1 + 2"),    "int+int → no error");
    CHECK(has_no_err("let r = 1.0 + 2"), "float+int → no error");
}

void test_tc_max_errors() {
    // Çok sayıda hata → max 20'de durmalı
    std::string src;
    for (int i = 0; i < 30; i++)
        src += "let x" + std::to_string(i) + ": int = \"err\"\n";
    auto errs = tc(src);
    CHECK(errs.size() <= 20, "max 20 hata toplanır");
    CHECK(!errs.empty(),     "hatalar raporlandı");
}

// Typechecker testlerini main'e ekle — main()'i yeniden yaz
// (Aşağıdaki SADECE typechecker runner — test_frontend.cpp'in main'i
//  güncellenmesi yerine ayrı main ile derleyeceğiz)
