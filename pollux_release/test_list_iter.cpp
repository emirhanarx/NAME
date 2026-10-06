// test_list_iter.cpp — v5.4 Register VM
// Build: g++ -std=c++17 -O2 value.cpp opcode.cpp vm.cpp test_list_iter.cpp -o test_list_iter
#include "vm.h"
#include "object.h"
#include "rop.h"
#include "code_object.h"
#include <cstdio>
#include <stdexcept>

static int tests_run = 0, tests_passed = 0;
#define CHECK(cond, msg) do { ++tests_run; \
    if (cond) { ++tests_passed; std::printf("  PASS  %s\n", msg); } \
    else       { std::printf("  FAIL  %s  (line %d)\n", msg, __LINE__); } } while(0)
#define CHECK_EQ(a,b,msg) CHECK((a)==(b), msg)
#define RUN(fn) do { std::printf("\n-- %s --\n",#fn); \
    try{fn();}catch(const std::exception&e){ \
        std::printf("  EXCEPTION: %s\n",e.what()); ++tests_run; } } while(0)

// ── Register VM helper ────────────────────────────────────────────────────────
struct RB {
    CodeObject* co;
    explicit RB(const char* name, int n_regs=32, bool is_mod=true){
        co = new CodeObject(name, is_mod);
        co->is_register_vm = true; co->n_regs = n_regs;
    }
    // ABC
    int emit(ROp op,uint8_t rA,uint8_t rB,uint8_t rC,int line=0){
        co->rinstructions.push_back(rins_ABC(op,rA,rB,rC));
        co->rlines.push_back((uint16_t)line);
        return (int)co->rinstructions.size()-1;
    }
    // ABx
    int emit_Bx(ROp op,uint8_t rA,uint16_t Bx,int line=0){
        co->rinstructions.push_back(rins_ABx(op,rA,Bx));
        co->rlines.push_back((uint16_t)line);
        return (int)co->rinstructions.size()-1;
    }
    // AsBx
    int emitJ(ROp op,uint8_t rA,int sBx,int line=0){
        co->rinstructions.push_back(rins_AsBx(op,rA,sBx));
        co->rlines.push_back((uint16_t)line);
        return (int)co->rinstructions.size()-1;
    }
    int K(Value v)        { return co->add_const(v); }
    int Ks(const char* s) { return co->add_const(PolluxString::make(s)); }
    int here()            { return (int)co->rinstructions.size(); }
};

// ── ITER_NEXT / JUMP offset helpers ──────────────────────────────────────────
// After instruction at ip=I is fetched, frame.ip = I+1
// ITER_NEXT: if done → frame.ip += rC  →  exit_ip = (iter_next_ip+1) + rC
//   so rC = exit_ip - (iter_next_ip + 1)
// JUMP: frame.ip += sBx  →  target_ip = (jump_ip+1) + sBx
//   so sBx = target_ip - (jump_ip + 1)

// ── Test 1: BUILD_LIST ────────────────────────────────────────────────────────
// r0=10, r1=20, r2=30 → r3=[r0,r1,r2] → return r3
void test_build_list_basic() {
    RB b("<test_build_list>");
    b.emit_Bx(ROp::LOAD_K,    0, b.K(Value::make_int(10)));
    b.emit_Bx(ROp::LOAD_K,    1, b.K(Value::make_int(20)));
    b.emit_Bx(ROp::LOAD_K,    2, b.K(Value::make_int(30)));
    b.emit   (ROp::BUILD_LIST, 3, 0, 3);   // r3 = [r0,r1,r2]
    b.emit   (ROp::RETURN,     3, 0, 0);

    VM vm;
    Value r = vm.exec(b.co);
    b.co->release();

    CHECK(r.is_pointer(), "BUILD_LIST result is pointer");
    CHECK(r.as_pointer()->kind()==RefCounted::Kind::List, "kind == List");
    auto* lst = r.as<PolluxList>();
    CHECK_EQ(lst->size(), 3u, "list size == 3");
    CHECK(lst->get(0).as_int48()==10, "list[0] == 10");
    CHECK(lst->get(1).as_int48()==20, "list[1] == 20");
    CHECK(lst->get(2).as_int48()==30, "list[2] == 30");
    // NOT: r.as_pointer()->release() BURADA ÇAĞRILMAMALI — r, vm.exec()'in
    // döndürdüğü ham (retain edilmemiş) bir kopya; asıl sahiplik hâlâ VM'in
    // kendi register'ında. Onu burada release etmek, VM yıkıcısı aynı nesneyi
    // ikinci kez release ettiğinde use-after-free/çift-free'ye yol açıyordu
    // (bulundu: flaky segfault + ASan, bkz. BUG_REPORT.md kök neden #4).
}

// ── Test 2: MAKE_ITER + ITER_NEXT — sum 1..10 = 55 ───────────────────────────
// Bytecode pattern (from --dis):
//   r0..r4 = 1..5 (LOAD_K)  ← we do 1..10 in r0..r9
//   r10 = BUILD_LIST r0, 10
//   r11 = MAKE_ITER r10
//   r12 = 0  (sum)
// loop_ip:
//   ITER_NEXT r11, r13, exit_offset   ← rC = exit_ip - (loop_ip+1)
//   ADD r12, r12, r13
//   JUMP sBx  → loop_ip               ← sBx = loop_ip - (jump_ip+1)
// exit_ip:
//   RETURN r12
void test_sum_1_to_10() {
    RB b("<test_sum>", 32);

    // r0..r9 = 1..10
    for (int i = 1; i <= 10; i++)
        b.emit_Bx(ROp::LOAD_K, (uint8_t)(i-1), b.K(Value::make_int(i)));

    // r10 = [r0..r9]  BUILD_LIST rA=10, rB=0, rC=10
    b.emit(ROp::BUILD_LIST, 10, 0, 10);

    // r11 = iter(r10)
    b.emit(ROp::MAKE_ITER, 11, 10, 0);

    // r12 = 0
    b.emit_Bx(ROp::LOAD_K, 12, b.K(Value::make_int(0)));

    // loop
    int loop_ip = b.here();
    // ITER_NEXT r11, r13, rC — rC filled after we know exit_ip
    // emit placeholder, then patch
    int iter_idx = b.emit(ROp::ITER_NEXT, 11, 13, 0);

    // body: r12 = r12 + r13
    b.emit(ROp::ADD, 12, 12, 13);

    // JUMP back to loop_ip
    int jump_ip = b.here();
    b.emitJ(ROp::JUMP, 0, loop_ip - (jump_ip + 1));

    // exit
    int exit_ip = b.here();

    // Patch ITER_NEXT rC — exit_ip - (iter_idx + 1)
    // Must rebuild as ABC with correct rC
    uint8_t rC_val = (uint8_t)(exit_ip - (iter_idx + 1));
    b.co->rinstructions[(size_t)iter_idx] = rins_ABC(ROp::ITER_NEXT, 11, 13, rC_val);

    b.emit(ROp::RETURN, 12, 0, 0);

    VM vm;
    Value r = vm.exec(b.co);
    b.co->release();

    CHECK(r.is_int() || r.is_any_int(), "sum result is int");
    CHECK_EQ(r.to_int64(), 55LL, "sum(1..10) == 55");
}

// ── Test 3: Empty list — loop body never executes ─────────────────────────────
void test_empty_list_loop() {
    RB b("<test_empty>");

    // r0 = []  BUILD_LIST rA=0, rB=0, rC=0
    b.emit(ROp::BUILD_LIST, 0, 0, 0);

    // r1 = iter(r0)
    b.emit(ROp::MAKE_ITER, 1, 0, 0);

    // r2 = 99
    b.emit_Bx(ROp::LOAD_K, 2, b.K(Value::make_int(99)));

    // loop
    int loop_ip = b.here();
    int iter_idx = b.emit(ROp::ITER_NEXT, 1, 3, 0);  // rC patched

    // body (never reached): r2 = 0
    b.emit_Bx(ROp::LOAD_K, 2, b.K(Value::make_int(0)));

    // JUMP back
    int jump_ip = b.here();
    b.emitJ(ROp::JUMP, 0, loop_ip - (jump_ip + 1));

    int exit_ip = b.here();

    // Patch ITER_NEXT rC
    uint8_t rC_val = (uint8_t)(exit_ip - (iter_idx + 1));
    b.co->rinstructions[(size_t)iter_idx] = rins_ABC(ROp::ITER_NEXT, 1, 3, rC_val);

    b.emit(ROp::RETURN, 2, 0, 0);

    VM vm;
    Value r = vm.exec(b.co);
    b.co->release();

    CHECK(r.is_int(), "empty-loop result is int");
    CHECK_EQ(r.to_int64(), 99LL, "x still 99 (body never ran)");
}

// ── Test 4: Nested loop — (1+2+3+4+5)^2 = 225 ────────────────────────────────
// outer: for a in [1..5], inner: for b in [1..5], total += a*b
// Layout:
//   r0..r4 = 1..5
//   r5 = [1..5]  (outer list, reused for inner each pass)
//   r6 = outer iter
//   r7 = 0  (total)
//   r8 = a  (outer var)
//   r9 = inner iter  (rebuilt each outer pass)
//   r10 = b  (inner var)
//   r11 = a*b temp
void test_nested_loop() {
    RB b("<test_nested>", 32);

    // Load 1..5 into r0..r4
    for (int i = 1; i <= 5; i++)
        b.emit_Bx(ROp::LOAD_K, (uint8_t)(i-1), b.K(Value::make_int(i)));

    // r5 = [r0..r4]
    b.emit(ROp::BUILD_LIST, 5, 0, 5);

    // r6 = iter(r5)  — outer iterator
    b.emit(ROp::MAKE_ITER, 6, 5, 0);

    // r7 = 0  (total)
    b.emit_Bx(ROp::LOAD_K, 7, b.K(Value::make_int(0)));

    // ── outer loop ────────────────────────────────────────────────────────────
    int outer_ip = b.here();
    int outer_iter_idx = b.emit(ROp::ITER_NEXT, 6, 8, 0);  // rC patched

    // Build fresh inner iterator from r5 each outer pass
    b.emit(ROp::MAKE_ITER, 9, 5, 0);

    // ── inner loop ────────────────────────────────────────────────────────────
    int inner_ip = b.here();
    int inner_iter_idx = b.emit(ROp::ITER_NEXT, 9, 10, 0);  // rC patched

    // r11 = r8 * r10
    b.emit(ROp::MUL, 11, 8, 10);
    // r7 = r7 + r11
    b.emit(ROp::ADD, 7, 7, 11);

    // JUMP back to inner_ip
    int inner_jump_ip = b.here();
    b.emitJ(ROp::JUMP, 0, inner_ip - (inner_jump_ip + 1));

    int inner_exit = b.here();

    // JUMP back to outer_ip
    int outer_jump_ip = b.here();
    b.emitJ(ROp::JUMP, 0, outer_ip - (outer_jump_ip + 1));

    int outer_exit = b.here();

    // Patch ITER_NEXT offsets
    uint8_t inner_rC = (uint8_t)(inner_exit - (inner_iter_idx + 1));
    b.co->rinstructions[(size_t)inner_iter_idx] =
        rins_ABC(ROp::ITER_NEXT, 9, 10, inner_rC);

    uint8_t outer_rC = (uint8_t)(outer_exit - (outer_iter_idx + 1));
    b.co->rinstructions[(size_t)outer_iter_idx] =
        rins_ABC(ROp::ITER_NEXT, 6, 8, outer_rC);

    b.emit(ROp::RETURN, 7, 0, 0);

    VM vm;
    Value r = vm.exec(b.co);
    b.co->release();

    CHECK(r.is_int() || r.is_any_int(), "nested-loop result is int");
    CHECK_EQ(r.to_int64(), 225LL, "(1+2+3+4+5)^2 == 225");
}

// ── Test 5: PRINT list — no exception ─────────────────────────────────────────
void test_print_list() {
    RB b("<test_print_list>");
    b.emit_Bx(ROp::LOAD_K,    0, b.K(Value::make_int(10)));
    b.emit_Bx(ROp::LOAD_K,    1, b.K(Value::make_int(20)));
    b.emit_Bx(ROp::LOAD_K,    2, b.K(Value::make_int(30)));
    b.emit   (ROp::BUILD_LIST, 3, 0, 3);
    b.emit   (ROp::PRINT,      3, 0, 0);
    b.emit   (ROp::RETURN_NULL,0, 0, 0);

    bool ok = true;
    try { VM vm; vm.exec(b.co); }
    catch (...) { ok = false; }
    b.co->release();
    CHECK(ok, "PRINT list [10,20,30] does not throw");
}

int main() {
    std::printf("Pollux v5.4 -- List & Iteration Tests\n");
    RUN(test_build_list_basic);
    RUN(test_sum_1_to_10);
    RUN(test_empty_list_loop);
    RUN(test_nested_loop);
    RUN(test_print_list);
    std::printf("\n============================================\n");
    std::printf("  %d / %d tests passed\n", tests_passed, tests_run);
    std::printf("============================================\n");
    return (tests_passed == tests_run) ? 0 : 1;
}
