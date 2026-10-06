// test_map.cpp — v5.4 Register VM
// Build: g++ -std=c++17 -O2 value.cpp opcode.cpp vm.cpp test_map.cpp -o test_map
#include "vm.h"
#include "object.h"
#include "rop.h"
#include "code_object.h"
#include <cstdio>
#include <stdexcept>
#include <string>

static int tests_run = 0, tests_passed = 0;
#define CHECK(cond, msg) do { ++tests_run; \
    if (cond) { ++tests_passed; std::printf("  PASS  %s\n", msg); } \
    else       { std::printf("  FAIL  %s  (line %d)\n", msg, __LINE__); } } while(0)
#define CHECK_EQ(a,b,msg) CHECK((a)==(b), msg)
#define RUN(fn) do { std::printf("\n-- %s --\n",#fn); \
    try{fn();}catch(const std::exception&e){ \
        std::printf("  EXCEPTION: %s\n",e.what()); ++tests_run; } } while(0)

static Value make_str(const char* s) { return PolluxString::make(s); }

// ── Register VM helper ────────────────────────────────────────────────────────
struct RBm {
    CodeObject* co;
    explicit RBm(const char* name, int n_regs=32, bool is_mod=true){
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
    int K(Value v)        { return co->add_const(v); }
    int Ks(const char* s) { return co->add_const(PolluxString::make(s)); }
    int here()            { return (int)co->rinstructions.size(); }
    void patch_iter(int idx, uint8_t rA, uint8_t rB, uint8_t exit_rC){
        co->rinstructions[(size_t)idx]=rins_ABC(ROp::ITER_NEXT,rA,rB,exit_rC);
    }
};

// ── Test 1: PolluxMap C++ API — basic operations ──────────────────────────────
void test_map_api_basic() {
    auto* m = new PolluxMap();
    CHECK(m->size() == 0u, "empty map size == 0");
    CHECK(m->empty(),      "empty() == true on fresh map");

    m->set(make_str("name"),    PolluxString::make("Pollux"));
    m->set(make_str("version"), Value::make_int(41));
    m->set(make_str("fast"),    Value::make_bool(true));
    CHECK(m->size() == 3u, "size == 3 after 3 inserts");

    Value name = m->get(make_str("name"));
    CHECK(name.is_pointer() && name.as_pointer()->kind()==RefCounted::Kind::String,
          "name is string");
    CHECK(name.as<PolluxString>()->str() == "Pollux", "name == 'Pollux'");

    Value ver = m->get(make_str("version"));
    CHECK(ver.to_int64() == 41, "version == 41");

    Value fast = m->get(make_str("fast"));
    CHECK(fast.is_bool() && fast.as_bool() == true, "fast == true");

    Value missing = m->get(make_str("missing"));
    CHECK(missing.is_null(), "missing key -> null");

    CHECK(m->has(make_str("name")),    "has('name') == true");
    CHECK(!m->has(make_str("missing")),"has('missing') == false");

    // Overwrite
    m->set(make_str("version"), Value::make_int(42));
    CHECK(m->get(make_str("version")).to_int64() == 42, "overwrite: version -> 42");
    CHECK(m->size() == 3u, "size unchanged after overwrite");

    // Delete
    CHECK(m->del(make_str("fast")),    "del('fast') returns true");
    CHECK(!m->del(make_str("missing")),"del('missing') returns false");
    CHECK(m->size() == 2u, "size == 2 after delete");
    CHECK(m->get(make_str("fast")).is_null(), "'fast' gone after delete");

    // get_by_str
    CHECK(m->get_by_str("name").as<PolluxString>()->str() == "Pollux",
          "get_by_str('name') == 'Pollux'");

    Value mv = Value::make_pointer(m);
    mv.as_pointer()->release();
}

// ── Test 2: PolluxMap C++ API — empty map ────────────────────────────────────
void test_map_api_empty() {
    auto* m = new PolluxMap();
    CHECK(m->size() == 0u,                     "empty size == 0");
    CHECK(m->get(make_str("k")).is_null(),      "get on empty -> null");
    CHECK(!m->has(make_str("k")),              "has on empty -> false");
    CHECK(!m->del(make_str("k")),              "del on empty -> false");
    Value mv = Value::make_pointer(m);
    mv.as_pointer()->release();
}

// ── Test 3: BUILD_MAP opcode ──────────────────────────────────────────────────
void test_build_map_opcode() {
    RBm b("<build_map>");
    b.emit_Bx(ROp::LOAD_K, 0, b.Ks("a")); b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(1)));
    b.emit_Bx(ROp::LOAD_K, 2, b.Ks("b")); b.emit_Bx(ROp::LOAD_K, 3, b.K(Value::make_int(2)));
    b.emit_Bx(ROp::LOAD_K, 4, b.Ks("c")); b.emit_Bx(ROp::LOAD_K, 5, b.K(Value::make_int(3)));
    b.emit   (ROp::BUILD_MAP, 6, 0, 3);   // r6 = {r0:r1, r2:r3, r4:r5}
    b.emit   (ROp::RETURN, 6, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_pointer(), "BUILD_MAP result is pointer");
    CHECK(r.as_pointer()->kind()==RefCounted::Kind::Map, "kind == Map");
    auto* m = r.as<PolluxMap>();
    CHECK(m->size() == 3u,              "map size == 3");
    CHECK(m->get_by_str("a").to_int64()==1, "map[a] == 1");
    CHECK(m->get_by_str("b").to_int64()==2, "map[b] == 2");
    CHECK(m->get_by_str("c").to_int64()==3, "map[c] == 3");
    r.as_pointer()->release();
}

// ── Test 4: BUILD_MAP empty ───────────────────────────────────────────────────
void test_build_map_empty() {
    RBm b("<build_map_empty>");
    b.emit(ROp::BUILD_MAP, 0, 0, 0);
    b.emit(ROp::RETURN, 0, 0, 0);
    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_pointer(), "empty BUILD_MAP is pointer");
    CHECK(r.as_pointer()->kind()==RefCounted::Kind::Map, "kind == Map");
    CHECK(r.as<PolluxMap>()->size()==0u, "empty map size == 0");
    r.as_pointer()->release();
}

// ── Test 5: map LOAD_INDEX / STORE_INDEX ─────────────────────────────────────
void test_map_indexing() {
    RBm b("<map_index>");
    b.emit_Bx(ROp::LOAD_K,    0, b.Ks("x"));
    b.emit_Bx(ROp::LOAD_K,    1, b.K(Value::make_int(10)));
    b.emit   (ROp::BUILD_MAP,  2, 0, 1);      // r2 = {"x":10}
    b.emit_Bx(ROp::LOAD_K,    3, b.Ks("y"));
    b.emit_Bx(ROp::LOAD_K,    4, b.K(Value::make_int(20)));
    b.emit   (ROp::STORE_INDEX,2, 3, 4);      // r2["y"] = 20
    b.emit_Bx(ROp::LOAD_K,    3, b.Ks("x"));
    b.emit   (ROp::LOAD_INDEX, 5, 2, 3);      // r5 = r2["x"]
    b.emit_Bx(ROp::LOAD_K,    3, b.Ks("y"));
    b.emit   (ROp::LOAD_INDEX, 6, 2, 3);      // r6 = r2["y"]
    b.emit   (ROp::ADD,        7, 5, 6);
    b.emit   (ROp::RETURN,     7, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_int() || r.is_any_int(), "map indexing result is int");
    CHECK_EQ(r.to_int64(), 30LL, "m[x]+m[y] == 30");
}

// ── Test 6: list LOAD_INDEX / STORE_INDEX ────────────────────────────────────
void test_list_indexing() {
    RBm b("<list_index>");
    b.emit_Bx(ROp::LOAD_K,    0, b.K(Value::make_int(10)));
    b.emit_Bx(ROp::LOAD_K,    1, b.K(Value::make_int(20)));
    b.emit_Bx(ROp::LOAD_K,    2, b.K(Value::make_int(30)));
    b.emit   (ROp::BUILD_LIST, 3, 0, 3);       // r3=[10,20,30]
    b.emit_Bx(ROp::LOAD_K,    4, b.K(Value::make_int(1)));
    b.emit_Bx(ROp::LOAD_K,    5, b.K(Value::make_int(99)));
    b.emit   (ROp::STORE_INDEX,3, 4, 5);       // r3[1]=99
    b.emit_Bx(ROp::LOAD_K,    4, b.K(Value::make_int(0)));
    b.emit   (ROp::LOAD_INDEX, 6, 3, 4);       // r6=r3[0]=10
    b.emit_Bx(ROp::LOAD_K,    4, b.K(Value::make_int(1)));
    b.emit   (ROp::LOAD_INDEX, 7, 3, 4);       // r7=r3[1]=99
    b.emit_Bx(ROp::LOAD_K,    4, b.K(Value::make_int(2)));
    b.emit   (ROp::LOAD_INDEX, 8, 3, 4);       // r8=r3[2]=30
    b.emit   (ROp::ADD,        9, 6, 7);
    b.emit   (ROp::ADD,        9, 9, 8);
    b.emit   (ROp::RETURN,     9, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_int() || r.is_any_int(), "list indexing result is int");
    CHECK_EQ(r.to_int64(), 139LL, "10+99+30 == 139");
}

// ── Test 7: map iteration sum ─────────────────────────────────────────────────
void test_map_iteration_sum() {
    RBm b("<map_iter_sum>", 32);
    b.emit_Bx(ROp::LOAD_K,0,b.Ks("a")); b.emit_Bx(ROp::LOAD_K,1,b.K(Value::make_int(1)));
    b.emit_Bx(ROp::LOAD_K,2,b.Ks("b")); b.emit_Bx(ROp::LOAD_K,3,b.K(Value::make_int(2)));
    b.emit_Bx(ROp::LOAD_K,4,b.Ks("c")); b.emit_Bx(ROp::LOAD_K,5,b.K(Value::make_int(3)));
    b.emit   (ROp::BUILD_MAP, 6, 0, 3);
    b.emit   (ROp::MAKE_ITER, 7, 6, 0);
    b.emit_Bx(ROp::LOAD_K,   8, b.K(Value::make_int(0)));  // sum=0
    int loop_ip = b.here();
    int ii = b.emit(ROp::ITER_NEXT, 7, 9, 0);  // k=r9
    b.emit(ROp::LOAD_INDEX, 10, 6, 9);          // r10=map[k]
    b.emit(ROp::ADD, 8, 8, 10);
    int ji = b.here(); b.emitJ(ROp::JUMP, 0, loop_ip-(ji+1));
    int ex = b.here();
    b.patch_iter(ii, 7, 9, (uint8_t)(ex-(ii+1)));
    b.emit(ROp::RETURN, 8, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_int() || r.is_any_int(), "map iter sum is int");
    CHECK_EQ(r.to_int64(), 6LL, "sum {a:1,b:2,c:3} == 6");
}

// ── Test 8: map iteration count ───────────────────────────────────────────────
void test_map_iteration_count() {
    RBm b("<map_iter_cnt>", 32);
    b.emit_Bx(ROp::LOAD_K,0,b.Ks("x")); b.emit_Bx(ROp::LOAD_K,1,b.K(Value::make_int(10)));
    b.emit_Bx(ROp::LOAD_K,2,b.Ks("y")); b.emit_Bx(ROp::LOAD_K,3,b.K(Value::make_int(20)));
    b.emit   (ROp::BUILD_MAP, 4, 0, 2);
    b.emit   (ROp::MAKE_ITER, 5, 4, 0);
    b.emit_Bx(ROp::LOAD_K,   6, b.K(Value::make_int(0)));  // count=0
    b.emit_Bx(ROp::LOAD_K,   8, b.K(Value::make_int(1)));  // r8=1 (constant)
    int loop_ip = b.here();
    int ii = b.emit(ROp::ITER_NEXT, 5, 7, 0);
    b.emit(ROp::ADD, 6, 6, 8);  // count++
    int ji = b.here(); b.emitJ(ROp::JUMP, 0, loop_ip-(ji+1));
    int ex = b.here();
    b.patch_iter(ii, 5, 7, (uint8_t)(ex-(ii+1)));
    b.emit(ROp::RETURN, 6, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_int() || r.is_any_int(), "map iter count is int");
    CHECK_EQ(r.to_int64(), 2LL, "2-entry map yields 2 keys");
}

// ── Test 9: map iteration empty ───────────────────────────────────────────────
void test_map_iteration_empty() {
    RBm b("<map_iter_empty>");
    b.emit(ROp::BUILD_MAP,  0, 0, 0);       // r0={}
    b.emit(ROp::MAKE_ITER,  1, 0, 0);       // r1=iter({})
    b.emit_Bx(ROp::LOAD_K, 2, b.K(Value::make_int(42)));
    int loop_ip = b.here();
    int ii = b.emit(ROp::ITER_NEXT, 1, 3, 0);
    b.emit_Bx(ROp::LOAD_K, 2, b.K(Value::make_int(0)));  // never reached
    int ji = b.here(); b.emitJ(ROp::JUMP, 0, loop_ip-(ji+1));
    int ex = b.here();
    b.patch_iter(ii, 1, 3, (uint8_t)(ex-(ii+1)));
    b.emit(ROp::RETURN, 2, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_int() || r.is_any_int(), "empty map iter result is int");
    CHECK_EQ(r.to_int64(), 42LL, "empty map: body never ran");
}

// ── Test 10: value_to_string for maps ────────────────────────────────────────
void test_map_to_string() {
    auto* m = new PolluxMap();
    m->set(make_str("key"), Value::make_int(42));
    Value mv = Value::make_pointer(m);
    CHECK(value_to_string(mv) == "{\"key\": 42}", "value_to_string single-entry map");
    auto* em = new PolluxMap();
    Value ev = Value::make_pointer(em);
    CHECK(value_to_string(ev) == "{}", "value_to_string empty map == '{}'");
    mv.as_pointer()->release();
    ev.as_pointer()->release();
}

// ── Test 11: PRINT map — no exception ────────────────────────────────────────
void test_print_map() {
    RBm b("<print_map>");
    b.emit_Bx(ROp::LOAD_K,   0, b.Ks("n"));
    b.emit_Bx(ROp::LOAD_K,   1, b.K(Value::make_int(7)));
    b.emit   (ROp::BUILD_MAP, 2, 0, 1);
    b.emit   (ROp::PRINT,     2, 0, 0);
    b.emit   (ROp::RETURN_NULL,0,0,0);
    bool ok = true;
    try { VM vm; vm.exec(b.co); } catch(...){ ok=false; }
    b.co->release();
    CHECK(ok, "PRINT map does not throw");
}

// ── Test 12: list iteration regression ───────────────────────────────────────
void test_list_iter_regression() {
    RBm b("<list_iter_reg>", 16);
    for (int i = 1; i <= 5; i++)
        b.emit_Bx(ROp::LOAD_K, (uint8_t)(i-1), b.K(Value::make_int(i)));
    b.emit(ROp::BUILD_LIST, 5, 0, 5);
    b.emit(ROp::MAKE_ITER,  6, 5, 0);
    b.emit_Bx(ROp::LOAD_K, 7, b.K(Value::make_int(0)));
    int loop_ip = b.here();
    int ii = b.emit(ROp::ITER_NEXT, 6, 8, 0);
    b.emit(ROp::ADD, 7, 7, 8);
    int ji = b.here(); b.emitJ(ROp::JUMP, 0, loop_ip-(ji+1));
    int ex = b.here();
    b.patch_iter(ii, 6, 8, (uint8_t)(ex-(ii+1)));
    b.emit(ROp::RETURN, 7, 0, 0);

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_int() || r.is_any_int(), "list regression: result is int");
    CHECK_EQ(r.to_int64(), 15LL, "list regression: sum(1..5) == 15");
}

int main() {
    std::printf("Pollux v5.4 -- PolluxMap Tests\n");
    RUN(test_map_api_basic);
    RUN(test_map_api_empty);
    RUN(test_build_map_opcode);
    RUN(test_build_map_empty);
    RUN(test_map_indexing);
    RUN(test_list_indexing);
    RUN(test_map_iteration_sum);
    RUN(test_map_iteration_count);
    RUN(test_map_iteration_empty);
    RUN(test_map_to_string);
    RUN(test_print_map);
    RUN(test_list_iter_regression);
    std::printf("\n==================================================\n");
    std::printf("  %d / %d tests passed\n", tests_passed, tests_run);
    std::printf("==================================================\n");
    return (tests_passed == tests_run) ? 0 : 1;
}
