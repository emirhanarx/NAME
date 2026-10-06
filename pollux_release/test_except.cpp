// test_except.cpp — v5.4 Register VM
// Build: g++ -std=c++17 -O2 value.cpp opcode.cpp vm.cpp test_except.cpp -o test_except
#include "vm.h"
#include "object.h"
#include "rop.h"
#include "code_object.h"
#include <cstdio>
#include <string>
#include <stdexcept>

static int s_pass = 0, s_fail = 0;
#define SECTION(n) std::printf("\n%s\n", (n))
#define CHECK(expr) do { \
    if (expr) { ++s_pass; std::printf("  PASS ✓  %s\n", #expr); } \
    else { ++s_fail; std::printf("  FAIL ✗  %s  (line %d)\n", #expr, __LINE__); } \
} while(0)
#define CHECK_EQ(a,b) do { \
    auto _a=(a); auto _b=(b); \
    if(_a==_b){++s_pass;std::printf("  PASS ✓  %s==%s\n",#a,#b);} \
    else{++s_fail;std::printf("  FAIL ✗  "#a"!="#b"  (line %d)\n",__LINE__);} \
} while(0)
#define CHECK_THROWS(EXC,code) do { \
    bool _ok=false; try{code;}catch(const EXC&){_ok=true;}catch(...){} \
    if(_ok){++s_pass;std::printf("  PASS ✓  "#EXC" thrown\n");} \
    else{++s_fail;std::printf("  FAIL ✗  "#EXC" not thrown (line %d)\n",__LINE__);} \
} while(0)

// ── Register VM helper ────────────────────────────────────────────────────────
struct RBE {
    CodeObject* co;
    explicit RBE(const char* name, int n_regs=32, bool is_mod=true){
        co=new CodeObject(name,is_mod);
        co->is_register_vm=true; co->n_regs=n_regs;
    }
    int emit(ROp op,uint8_t rA,uint8_t rB,uint8_t rC,int line=0){
        co->rinstructions.push_back(rins_ABC(op,rA,rB,rC));
        co->rlines.push_back((uint16_t)line);
        return (int)co->rinstructions.size()-1;
    }
    int emit_Bx(ROp op,uint8_t rA,uint16_t Bx,int line=0){
        co->rinstructions.push_back(rins_ABx(op,rA,Bx));
        co->rlines.push_back((uint16_t)line);
        return (int)co->rinstructions.size()-1;
    }
    int emitJ(ROp op,uint8_t rA,int sBx,int line=0){
        co->rinstructions.push_back(rins_AsBx(op,rA,sBx));
        co->rlines.push_back((uint16_t)line);
        return (int)co->rinstructions.size()-1;
    }
    // Patch AsBx offset
    void patch(int idx,int sBx){
        uint32_t ins=co->rinstructions[(size_t)idx];
        co->rinstructions[(size_t)idx]=rins_AsBx(rins_op(ins),rins_rA(ins),sBx);
    }
    int K(Value v)        { return co->add_const(v); }
    int Ks(const char* s) { return co->add_const(PolluxString::make(s)); }
    int S(const char* s)  { return co->intern(s); }
    int here()            { return (int)co->rinstructions.size(); }
};

// Helper: PolluxException value constant
static int make_exc_const(RBE& b, const char* type, const char* msg) {
    return b.K(PolluxException::make(type, msg));
}

// ═══════════════════════════════════════════════════════════════════════
// Test 1 — Basic try/catch
// SETUP_EXCEPT → catch_ip; RAISE → handler; return 42
// ═══════════════════════════════════════════════════════════════════════
static void test_basic_try_catch() {
    SECTION("1. Basic try/catch — exception caught, returns 42");
    RBE b("<test1>");
    // ip0: SETUP_EXCEPT → catch (patched)
    int setup_idx = b.emitJ(ROp::SETUP_EXCEPT, 0, 0);
    // ip1: r0 = exc
    b.emit_Bx(ROp::LOAD_K, 0, make_exc_const(b, "ValueError", "bad"));
    // ip2: RAISE r0
    b.emit(ROp::RAISE, 0, 0, 0);
    // ip3: POP_EXCEPT (normal path — never reached)
    b.emit(ROp::POP_EXCEPT, 0, 0, 0);
    // ip4: JUMP past (never reached)
    int jump_idx = b.emitJ(ROp::JUMP, 0, 0);
    // catch_ip = 5
    int catch_ip = b.here();
    b.patch(setup_idx, catch_ip - (setup_idx + 1));
    // catch block: discard exception (r0=exc from handler), load 42
    b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(42)));
    b.emit(ROp::RETURN, 0, 0, 0);
    // past_ip
    int past_ip = b.here();
    b.patch(jump_idx, past_ip - (jump_idx + 1));
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_int());
    CHECK(r.as_int48() == 42);
}

// ═══════════════════════════════════════════════════════════════════════
// Test 2 — No exception: POP_EXCEPT normal exit
// ═══════════════════════════════════════════════════════════════════════
static void test_no_exception() {
    SECTION("2. No exception — POP_EXCEPT, returns 2");
    RBE b("<test2>");
    int setup_idx = b.emitJ(ROp::SETUP_EXCEPT, 0, 0);
    // body: r0 = 1+1
    b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(1)));
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(1)));
    b.emit(ROp::ADD, 0, 0, 1);
    b.emit(ROp::POP_EXCEPT, 0, 0, 0);    // normal exit
    int jump_idx = b.emitJ(ROp::JUMP, 0, 0);
    // catch (never reached)
    int catch_ip = b.here();
    b.patch(setup_idx, catch_ip - (setup_idx + 1));
    b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(0)));
    b.emit(ROp::RETURN, 0, 0, 0);
    // past
    int past_ip = b.here();
    b.patch(jump_idx, past_ip - (jump_idx + 1));
    b.emit(ROp::RETURN, 0, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_int());
    CHECK(r.as_int48() == 2);
}

// ═══════════════════════════════════════════════════════════════════════
// Test 3 — Exception type and message check via exec_catch
// ═══════════════════════════════════════════════════════════════════════
static void test_exception_type_message() {
    SECTION("3. exec_catch — type and message check");
    RBE b("<test3>");
    b.emit_Bx(ROp::LOAD_K, 0, make_exc_const(b, "TypeError", "oops"));
    b.emit(ROp::RAISE, 0, 0, 0);
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    VM vm; Value ev = vm.exec_catch(b.co); b.co->release();
    CHECK(ev.is_pointer());
    CHECK(ev.as_pointer()->kind() == RefCounted::Kind::Exception);
    auto* exc = ev.as<PolluxException>();
    CHECK_EQ(exc->exc_type, std::string("TypeError"));
    CHECK_EQ(exc->message,  std::string("oops"));
    ev.as_pointer()->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 4 — Nested try: inner catches
// ═══════════════════════════════════════════════════════════════════════
static void test_nested_inner_catches() {
    SECTION("4. Nested try — inner handler catches, returns 1");
    RBE b("<test4>");
    // outer SETUP_EXCEPT
    int outer_idx = b.emitJ(ROp::SETUP_EXCEPT, 0, 0);
    // inner SETUP_EXCEPT
    int inner_idx = b.emitJ(ROp::SETUP_EXCEPT, 0, 0);
    b.emit_Bx(ROp::LOAD_K, 0, make_exc_const(b, "E", "test"));
    b.emit(ROp::RAISE, 0, 0, 0);
    b.emit(ROp::POP_EXCEPT, 0, 0, 0);  // inner normal (dead)
    int inner_jump = b.emitJ(ROp::JUMP, 0, 0);
    // inner catch
    int inner_catch = b.here();
    b.patch(inner_idx, inner_catch - (inner_idx + 1));
    b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(1)));
    b.emit(ROp::RETURN, 0, 0, 0);
    // past inner
    int past_inner = b.here();
    b.patch(inner_jump, past_inner - (inner_jump + 1));
    b.emit(ROp::POP_EXCEPT, 0, 0, 0);  // outer normal
    int outer_jump = b.emitJ(ROp::JUMP, 0, 0);
    // outer catch
    int outer_catch = b.here();
    b.patch(outer_idx, outer_catch - (outer_idx + 1));
    b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(2)));
    b.emit(ROp::RETURN, 0, 0, 0);
    // past outer
    int past_outer = b.here();
    b.patch(outer_jump, past_outer - (outer_jump + 1));
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_int());
    CHECK(r.as_int48() == 1);
}

// ═══════════════════════════════════════════════════════════════════════
// Test 5 — Nested try: outer catches (inner discarded)
// ═══════════════════════════════════════════════════════════════════════
static void test_nested_outer_catches() {
    SECTION("5. Nested try — outer handler catches, returns 99");
    RBE b("<test5>");
    int outer_idx = b.emitJ(ROp::SETUP_EXCEPT, 0, 0);
    int inner_idx = b.emitJ(ROp::SETUP_EXCEPT, 0, 0);
    b.emit(ROp::POP_EXCEPT, 0, 0, 0);   // discard inner immediately
    b.emit_Bx(ROp::LOAD_K, 0, make_exc_const(b, "E", "x"));
    b.emit(ROp::RAISE, 0, 0, 0);
    b.emit(ROp::POP_EXCEPT, 0, 0, 0);   // outer normal (dead)
    int outer_jump = b.emitJ(ROp::JUMP, 0, 0);
    int inner_catch = b.here();
    b.patch(inner_idx, inner_catch - (inner_idx + 1));
    b.emit(ROp::RETURN_NULL, 0, 0, 0);  // dead
    int outer_catch = b.here();
    b.patch(outer_idx, outer_catch - (outer_idx + 1));
    b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(99)));
    b.emit(ROp::RETURN, 0, 0, 0);
    int past = b.here();
    b.patch(outer_jump, past - (outer_jump + 1));
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_int());
    CHECK(r.as_int48() == 99);
}

// ═══════════════════════════════════════════════════════════════════════
// Test 6 — Raise in called fn → caught in caller
// ═══════════════════════════════════════════════════════════════════════
static void test_raise_in_called_fn() {
    SECTION("6. Raise in fn → caller catches");
    RBE boom("<boom>", 4, false);
    boom.co->params = {};
    boom.emit_Bx(ROp::LOAD_K, 0, make_exc_const(boom, "ValueError", "boom!"));
    boom.emit(ROp::RAISE, 0, 0, 0);
    boom.emit(ROp::RETURN_NULL, 0, 0, 0);
    Value fn_val = Value::make_pointer(boom.co);

    RBE b("<test6>");
    int setup_idx = b.emitJ(ROp::SETUP_EXCEPT, 0, 0);
    b.emit_Bx(ROp::LOAD_K, 0, b.K(fn_val));
    b.emit(ROp::CALL, 0, 1, 0);        // boom()
    b.emit(ROp::POP_EXCEPT, 0, 0, 0);
    int jump_idx = b.emitJ(ROp::JUMP, 0, 0);
    int catch_ip = b.here();
    b.patch(setup_idx, catch_ip - (setup_idx + 1));
    b.emit(ROp::RETURN, 0, 0, 0);      // return exc
    int past = b.here();
    b.patch(jump_idx, past - (jump_idx + 1));
    b.emit(ROp::RETURN_NULL, 0, 0, 0);
    boom.co->release();

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_pointer());
    CHECK(r.as_pointer()->kind() == RefCounted::Kind::Exception);
    CHECK_EQ(r.as<PolluxException>()->exc_type, std::string("ValueError"));
    CHECK_EQ(r.as<PolluxException>()->message,  std::string("boom!"));
    r.as_pointer()->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 7 — Two-level unwind: C→B→A, A catches
// ═══════════════════════════════════════════════════════════════════════
static void test_two_level_unwind() {
    SECTION("7. Two-level unwind: C→B→A, A catches");
    RBE c_fn("<c_fn>", 4, false);
    c_fn.co->params = {};
    c_fn.emit_Bx(ROp::LOAD_K, 0, make_exc_const(c_fn, "RuntimeError", "deep"));
    c_fn.emit(ROp::RAISE, 0, 0, 0);
    c_fn.emit(ROp::RETURN_NULL, 0, 0, 0);
    Value c_val = Value::make_pointer(c_fn.co);

    RBE b_fn("<b_fn>", 4, false);
    b_fn.co->params = {};
    b_fn.emit_Bx(ROp::LOAD_K, 0, b_fn.K(c_val));
    b_fn.emit(ROp::CALL, 0, 1, 0);
    b_fn.emit(ROp::RETURN_NULL, 0, 0, 0);
    Value b_val = Value::make_pointer(b_fn.co);

    RBE b("<test7>");
    int setup_idx = b.emitJ(ROp::SETUP_EXCEPT, 0, 0);
    b.emit_Bx(ROp::LOAD_K, 0, b.K(b_val));
    b.emit(ROp::CALL, 0, 1, 0);
    b.emit(ROp::POP_EXCEPT, 0, 0, 0);
    int jump_idx = b.emitJ(ROp::JUMP, 0, 0);
    int catch_ip = b.here();
    b.patch(setup_idx, catch_ip - (setup_idx + 1));
    b.emit(ROp::RETURN, 0, 0, 0);
    int past = b.here();
    b.patch(jump_idx, past - (jump_idx + 1));
    b.emit(ROp::RETURN_NULL, 0, 0, 0);
    c_fn.co->release(); b_fn.co->release();

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_pointer());
    CHECK(r.as_pointer()->kind() == RefCounted::Kind::Exception);
    CHECK_EQ(r.as<PolluxException>()->exc_type, std::string("RuntimeError"));
    CHECK_EQ(r.as<PolluxException>()->message,  std::string("deep"));
    r.as_pointer()->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 8 — Unhandled exception → PolluxRaise escapes
// ═══════════════════════════════════════════════════════════════════════
static void test_unhandled_exception() {
    SECTION("8. Unhandled exception → PolluxRaise escapes");
    RBE b("<test8>");
    b.emit_Bx(ROp::LOAD_K, 0, make_exc_const(b, "FatalError", "unhandled"));
    b.emit(ROp::RAISE, 0, 0, 0);
    b.emit(ROp::RETURN_NULL, 0, 0, 0);
    CHECK_THROWS(PolluxRaise, { VM vm; vm.exec(b.co); });
    b.co->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 9 — exec_catch returns exception Value
// ═══════════════════════════════════════════════════════════════════════
static void test_exec_catch() {
    SECTION("9. exec_catch — returns exception Value");
    RBE b("<test9>");
    b.emit_Bx(ROp::LOAD_K, 0, make_exc_const(b, "KeyError", "missing key"));
    b.emit(ROp::RAISE, 0, 0, 0);
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    VM vm; Value ev = vm.exec_catch(b.co); b.co->release();
    CHECK(ev.is_pointer());
    CHECK(ev.as_pointer()->kind() == RefCounted::Kind::Exception);
    CHECK_EQ(ev.as<PolluxException>()->exc_type, std::string("KeyError"));
    CHECK_EQ(ev.as<PolluxException>()->message,  std::string("missing key"));
    ev.as_pointer()->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 10 — Non-exception RAISE: wrapped as "Exception"
// ═══════════════════════════════════════════════════════════════════════
static void test_raise_non_exception() {
    SECTION("10. Non-exception RAISE — wrapped as 'Exception'");
    RBE b("<test10>");
    b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(42)));
    b.emit(ROp::RAISE, 0, 0, 0);
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    VM vm; Value ev = vm.exec_catch(b.co); b.co->release();
    CHECK(ev.is_pointer());
    CHECK(ev.as_pointer()->kind() == RefCounted::Kind::Exception);
    CHECK_EQ(ev.as<PolluxException>()->exc_type, std::string("Exception"));
    ev.as_pointer()->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 11 — Traceback: frame names added during unwind
// ═══════════════════════════════════════════════════════════════════════
static void test_traceback_entries() {
    SECTION("11. Traceback — frame names during unwind");
    RBE inner("<inner_fn>", 4, false);
    inner.co->params = {};
    inner.emit_Bx(ROp::LOAD_K, 0, make_exc_const(inner, "TraceTest", "trace me"));
    inner.emit(ROp::RAISE, 0, 0, 0);
    inner.emit(ROp::RETURN_NULL, 0, 0, 0);
    Value fn_val = Value::make_pointer(inner.co);

    RBE b("<test11>");
    b.emit_Bx(ROp::LOAD_K, 0, b.K(fn_val));
    b.emit(ROp::CALL, 0, 1, 0);
    b.emit(ROp::RETURN_NULL, 0, 0, 0);
    inner.co->release();

    VM vm; Value ev = vm.exec_catch(b.co); b.co->release();
    CHECK(ev.is_pointer());
    CHECK(ev.as_pointer()->kind() == RefCounted::Kind::Exception);
    auto* exc = ev.as<PolluxException>();
    CHECK(exc->traceback.size() >= 1);
    bool found = false;
    for (auto& e : exc->traceback)
        if (e.find("inner_fn") != std::string::npos) found = true;
    CHECK(found);
    ev.as_pointer()->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 12 — Rethrow: catch block re-raises, outer catches
// ═══════════════════════════════════════════════════════════════════════
static void test_rethrow() {
    SECTION("12. Rethrow in catch block — outer catches");
    RBE b("<test12>");
    int outer_idx = b.emitJ(ROp::SETUP_EXCEPT, 0, 0);
    int inner_idx = b.emitJ(ROp::SETUP_EXCEPT, 0, 0);
    b.emit_Bx(ROp::LOAD_K, 0, make_exc_const(b, "MyError", "rethrow me"));
    b.emit(ROp::RAISE, 0, 0, 0);
    b.emit(ROp::POP_EXCEPT, 0, 0, 0);  // dead
    int inner_jump = b.emitJ(ROp::JUMP, 0, 0);
    int inner_catch = b.here();
    b.patch(inner_idx, inner_catch - (inner_idx + 1));
    b.emit(ROp::RAISE, 0, 0, 0);       // rethrow (r0 = exc from handler)
    int past_inner = b.here();
    b.patch(inner_jump, past_inner - (inner_jump + 1));
    b.emit(ROp::POP_EXCEPT, 0, 0, 0);  // outer normal (dead)
    int outer_jump = b.emitJ(ROp::JUMP, 0, 0);
    int outer_catch = b.here();
    b.patch(outer_idx, outer_catch - (outer_idx + 1));
    b.emit(ROp::RETURN, 0, 0, 0);
    int past_outer = b.here();
    b.patch(outer_jump, past_outer - (outer_jump + 1));
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_pointer());
    CHECK(r.as_pointer()->kind() == RefCounted::Kind::Exception);
    CHECK_EQ(r.as<PolluxException>()->exc_type, std::string("MyError"));
    CHECK_EQ(r.as<PolluxException>()->message,  std::string("rethrow me"));
    r.as_pointer()->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 13 — Exception stored in register and returned
// ═══════════════════════════════════════════════════════════════════════
static void test_exception_in_register() {
    SECTION("13. Exception stored and returned via register");
    RBE b("<test13>");
    int setup_idx = b.emitJ(ROp::SETUP_EXCEPT, 0, 0);
    b.emit_Bx(ROp::LOAD_K, 0, make_exc_const(b, "IndexError", "out of range"));
    b.emit(ROp::RAISE, 0, 0, 0);
    b.emit(ROp::POP_EXCEPT, 0, 0, 0);
    b.emitJ(ROp::JUMP, 0, 2);          // past catch
    int catch_ip = b.here();
    b.patch(setup_idx, catch_ip - (setup_idx + 1));
    // r0 = exc (from handler), store in r1
    b.emit(ROp::MOVE, 1, 0, 0);
    b.emit(ROp::RETURN, 1, 0, 0);
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_pointer());
    CHECK(r.as_pointer()->kind() == RefCounted::Kind::Exception);
    CHECK_EQ(r.as<PolluxException>()->exc_type, std::string("IndexError"));
    r.as_pointer()->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 14 — PolluxException::format()
// ═══════════════════════════════════════════════════════════════════════
static void test_format() {
    SECTION("14. PolluxException::format() content");
    auto* exc = new PolluxException("RuntimeError", "something failed");
    exc->add_frame("my_fn", 10);
    exc->add_frame("<module>", 2);
    std::string fmt = exc->format();
    exc->release();
    CHECK(fmt.find("RuntimeError")    != std::string::npos);
    CHECK(fmt.find("something failed")!= std::string::npos);
    CHECK(fmt.find("my_fn")           != std::string::npos);
    CHECK(fmt.find("10")              != std::string::npos);
}

// ═══════════════════════════════════════════════════════════════════════
// Test 15 — Stack cleanup after exception
// ═══════════════════════════════════════════════════════════════════════
static void test_stack_cleanup() {
    SECTION("15. Stack cleanup: handler entry with clean state");
    RBE b("<test15>");
    int setup_idx = b.emitJ(ROp::SETUP_EXCEPT, 0, 0);
    // Dirty registers before raise
    b.emit_Bx(ROp::LOAD_K, 5, b.K(Value::make_int(1)));
    b.emit_Bx(ROp::LOAD_K, 6, b.K(Value::make_int(2)));
    b.emit_Bx(ROp::LOAD_K, 0, make_exc_const(b, "StackTest", "ok"));
    b.emit(ROp::RAISE, 0, 0, 0);
    b.emit(ROp::POP_EXCEPT, 0, 0, 0);
    b.emitJ(ROp::JUMP, 0, 1);
    int catch_ip = b.here();
    b.patch(setup_idx, catch_ip - (setup_idx + 1));
    b.emit(ROp::RETURN, 0, 0, 0);
    b.emit(ROp::RETURN_NULL, 0, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_pointer());
    CHECK(r.as_pointer()->kind() == RefCounted::Kind::Exception);
    CHECK_EQ(r.as<PolluxException>()->exc_type, std::string("StackTest"));
    r.as_pointer()->release();
}

int main() {
    std::printf("==================================================\n");
    std::printf(" Pollux v5.4 — Exception Handling Tests\n");
    std::printf("==================================================\n");

    test_basic_try_catch();
    test_no_exception();
    test_exception_type_message();
    test_nested_inner_catches();
    test_nested_outer_catches();
    test_raise_in_called_fn();
    test_two_level_unwind();
    test_unhandled_exception();
    test_exec_catch();
    test_raise_non_exception();
    test_traceback_entries();
    test_rethrow();
    test_exception_in_register();
    test_format();
    test_stack_cleanup();

    std::printf("\n==================================================\n");
    int total = s_pass + s_fail;
    std::printf(" RESULT: %d / %d tests passed", s_pass, total);
    if (s_fail==0) std::printf("  ✓  ALL PASSED\n");
    else           std::printf("  ✗  %d FAILED\n", s_fail);
    std::printf("==================================================\n");
    return s_fail ? 1 : 0;
}
