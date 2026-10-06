// Single test runner — argv[1] = test name
#include "code_object.h"
#include "value.h"
#include "opcode.h"
#include "rop.h"
#include "object.h"
#include "vm.h"
#include "lexer.h"
#include "ast.h"
#include "parser.h"
#include "rcompiler.h"
#include <cstdio>
#include <cmath>
#include <string>
#include <cstring>

static Value eval_var(const std::string& src, const std::string& var) {
    CodeObject* co = RCompiler::compile_source(src);
    VM vm; vm.exec_register(co);
    Value v = vm.get_global(var); co->release(); return v;
}

#define OK(cond) do { if(!(cond)){printf("FAIL\n");return 1;}else{printf("PASS\n");return 0;} } while(0)

int run_test(const char* name) {
    if (!strcmp(name,"test_literal_int"))   { auto v=eval_var("let x=42","x"); OK(v.is_int()&&v.as_int48()==42); }
    if (!strcmp(name,"test_literal_float")) { auto v=eval_var("let x=3.14","x"); OK(v.is_float()); }
    if (!strcmp(name,"test_literal_string")){ auto v=eval_var("let s=\"merhaba\"","s"); OK(v.as<PolluxString>()->str()=="merhaba"); }
    if (!strcmp(name,"test_literal_bool")) { auto t=eval_var("let x=true","x"),f=eval_var("let x=false","x"); OK(t.as_bool()&&!f.as_bool()); }
    if (!strcmp(name,"test_arithmetic"))   { OK(eval_var("let r=2+3*4","r").to_int64()==14); }
    if (!strcmp(name,"test_comparison"))   { OK(eval_var("let r=3<5","r").as_bool()); }
    if (!strcmp(name,"test_unary"))        { OK(eval_var("let r=-7","r").to_int64()==-7); }
    if (!strcmp(name,"test_if_else"))      { OK(eval_var("let r=0\nif true{r=1}","r").to_int64()==1); }
    if (!strcmp(name,"test_while_loop"))   { OK(eval_var("fn run(){let i=0\nlet s=0\nwhile i<10{s=s+i\ni=i+1}\nret s}\nlet r=run()","r").to_int64()==45); }
    if (!strcmp(name,"test_fn_call"))      { OK(eval_var("fn sq(x){ret x*x}\nlet r=sq(7)","r").to_int64()==49); }
    if (!strcmp(name,"test_fn_multiple_params")) { OK(eval_var("fn add(a,b){ret a+b}\nlet r=add(10,32)","r").to_int64()==42); }
    if (!strcmp(name,"test_recursive_fib")){ OK(eval_var("fn fib(n){if n<=1{ret n}\nret fib(n-1)+fib(n-2)}\nlet r=fib(10)","r").to_int64()==55); }
    if (!strcmp(name,"test_list_literal")) { auto v=eval_var("let lst=[1,2,3]","lst"); OK(v.as<PolluxList>()->size()==3); }
    if (!strcmp(name,"test_list_index"))   { OK(eval_var("fn r(){let l=[10,20,30]\nret l[1]}\nlet r=r()","r").to_int64()==20); }
    if (!strcmp(name,"test_list_store_index")){ OK(eval_var("fn r(){let l=[1,2,3]\nl[0]=99\nret l[0]}\nlet r=r()","r").to_int64()==99); }
    if (!strcmp(name,"test_map_literal"))  { OK(eval_var("fn r(){let m={\"a\":1}\nret m[\"a\"]}\nlet r=r()","r").to_int64()==1); }
    if (!strcmp(name,"test_struct"))       { OK(eval_var("struct P{x,y}\nlet p=P(3,4)\nlet r=p.x","r").to_int64()==3); }
    if (!strcmp(name,"test_compound_assign")){ OK(eval_var("fn r(){let x=10\nx+=5\nx-=2\nret x}\nlet r=r()","r").to_int64()==13); }
    if (!strcmp(name,"test_logical"))      { OK(!eval_var("let r=true and false","r").as_bool()); }
    if (!strcmp(name,"test_string_concat")){ OK(eval_var("let s=\"a\"+\"b\"","s").as<PolluxString>()->str()=="ab"); }
    if (!strcmp(name,"test_nested_fn"))    { OK(eval_var("fn outer(x){fn inner(y){ret y*2}\nret inner(x)+1}\nlet r=outer(5)","r").to_int64()==11); }
    if (!strcmp(name,"test_try_catch"))    { OK(eval_var("let r=0\ntry{raise \"e\"}catch e{r=99}","r").to_int64()==99); }
    if (!strcmp(name,"test_import_stdlib")){ OK(eval_var("import math\nlet r=math.pi","r").is_float()); }
    if (!strcmp(name,"test_for_loop"))     { OK(eval_var("fn run(){let lst=[10,20,30]\nlet s=0\nfor x in lst{s=s+x}\nret s}\nlet r=run()","r").to_int64()==60); }
    if (!strcmp(name,"test_match_stmt"))   { OK(eval_var("let x=2\nlet r=0\nmatch x{1=>{r=10}\n2=>{r=20}\n_=>{r=99}}","r").to_int64()==20); }
    if (!strcmp(name,"test_fstring"))      { OK(eval_var("fn run(){let name=\"Pollux\"\nret f\"Hi!\"}\nlet r=run()","r").as<PolluxString>()->str()=="Hi!"); }
    if (!strcmp(name,"test_is_register_vm_flag")){ CodeObject*co=RCompiler::compile_source("let x=1"); bool ok=co->is_register_vm; co->release(); OK(ok); }
    if (!strcmp(name,"test_performance_loop")){ OK(eval_var("fn run(){let i=0\nlet s=0\nwhile i<1000000{s=s+i\ni=i+1}\nret s}\nlet r=run()","r").to_int64()==499999500000LL); }
    printf("UNKNOWN\n"); return 2;
}
int main(int argc, char* argv[]) {
    if (argc < 2) { printf("usage: test name\n"); return 1; }
    try { return run_test(argv[1]); }
    catch (const std::exception& e) { printf("EXCEPTION: %s\n", e.what()); return 1; }
}
