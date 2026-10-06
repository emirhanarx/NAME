#include "lexer.h"
#include "ast.h"
#include "parser.h"
#include "typechecker.h"
#include <cstdio>
#include <string>

static int tests_run=0, tests_passed=0;
#define CHECK(c,m) do{++tests_run;if(c){++tests_passed;std::printf("  PASS  %s\n",m);}else{std::printf("  FAIL  %s (line %d)\n",m,__LINE__);}}while(0)
#define RUN(fn) do{std::printf("\n── %s ──\n",#fn);try{fn();}catch(const std::exception&e){std::printf("  EXCEPTION: %s\n",e.what());}}while(0)

static std::vector<TypeError_> tc(const std::string& src) {
    auto toks = Lexer(src).tokenize();
    auto prog  = Parser(std::move(toks)).parse();
    return typecheck(prog);
}
static bool ok(const std::string& s)  { return tc(s).empty(); }
static bool err(const std::string& s) { return !tc(s).empty(); }

void test_infer()        { CHECK(ok("let x = 42"), "let x=42 ok"); CHECK(ok("let s=\"hi\""), "let s=str ok"); }
void test_hint_ok()      { CHECK(ok("let x: int = 5"), "int=5 ok"); CHECK(ok("let s: str = \"a\""), "str=a ok"); }
void test_hint_fail()    { CHECK(err("let x: int = \"bad\""), "int=str error"); CHECK(err("let x: str = 42"), "str=int error"); }
void test_fn_ret_ok()    { CHECK(ok("fn f() -> int { ret 5 }"), "fn->int ret int ok"); }
void test_fn_ret_fail()  { CHECK(err("fn f() -> int { ret \"bad\" }"), "fn->int ret str fail"); }
void test_assign_fail()  { CHECK(err("let x = 5\nx = \"str\""), "int var <- str error"); }
void test_struct()       { CHECK(ok("struct Point { x, y }"), "struct ok"); }
void test_any()          { CHECK(ok("let x = 5\nlet y = x"), "inferred ok"); }
void test_binop()        { CHECK(ok("let r = 1 + 2"), "int+int ok"); CHECK(ok("let r = 1.0 + 2"), "float+int ok"); }
void test_max_errors()   {
    std::string src;
    for (int i=0;i<30;i++) src += "let x"+std::to_string(i)+": int = \"err\"\n";
    auto errs = tc(src);
    CHECK(errs.size() <= 20, "max 20 hata");
    CHECK(!errs.empty(),     "hatalar raporlandı");
}
void test_error_format() {
    auto errs = tc("let x: int = \"bad\"");
    CHECK(!errs.empty(), "hata var");
    std::string fmt = errs[0].format();
    CHECK(fmt.find("TypeError") != std::string::npos, "format 'TypeError' iceriyor");
    CHECK(fmt.find("line")      != std::string::npos, "format 'line' iceriyor");
}
void test_fn_infer_scope() {
    // Fonksiyon içindeki let de kontrol edilmeli
    CHECK(ok("fn f() { let x: int = 5 }"), "fn içi let ok");
    CHECK(err("fn f() { let x: int = \"bad\" }"), "fn içi tip hatası");
}
void test_if_scope()     { CHECK(ok("if true { let x = 1 }"), "if scope ok"); }
void test_while_scope()  { CHECK(ok("while false { let x = 1 }"), "while scope ok"); }
void test_for_scope()    { CHECK(ok("for i in lst { let x = i }"), "for scope ok"); }
void test_try_catch()    {
    CHECK(ok("try { let x = 1 } catch e { let y = e }"), "try-catch ok");
}

int main() {
    std::printf("╔══════════════════════════════════════════════════╗\n");
    std::printf("║  Pollux v4.9 — TypeChecker Testleri              ║\n");
    std::printf("╚══════════════════════════════════════════════════╝\n");
    RUN(test_infer); RUN(test_hint_ok); RUN(test_hint_fail);
    RUN(test_fn_ret_ok); RUN(test_fn_ret_fail); RUN(test_assign_fail);
    RUN(test_struct); RUN(test_any); RUN(test_binop);
    RUN(test_max_errors); RUN(test_error_format);
    RUN(test_fn_infer_scope); RUN(test_if_scope);
    RUN(test_while_scope); RUN(test_for_scope); RUN(test_try_catch);
    std::printf("\n══════════════════════════════════════════════════\n");
    std::printf("  %d / %d tests passed\n", tests_passed, tests_run);
    std::printf("══════════════════════════════════════════════════\n");
    return (tests_passed==tests_run) ? 0 : 1;
}
