// test_struct.cpp — v5.4 Register VM
// Build: g++ -std=c++17 -O2 value.cpp opcode.cpp vm.cpp test_struct.cpp -o test_struct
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
    if (_a==_b) { ++s_pass; std::printf("  PASS ✓  %s == %s\n", #a, #b); } \
    else { ++s_fail; std::printf("  FAIL ✗  " #a " != " #b "  (line %d)\n", __LINE__); } \
} while(0)
#define CHECK_THROWS(EXC, code) do { \
    bool _ok = false; \
    try { code; } catch(const EXC&) { _ok=true; } catch(...) {} \
    if (_ok) { ++s_pass; std::printf("  PASS ✓  " #EXC " thrown: %s\n", #code); } \
    else { ++s_fail; std::printf("  FAIL ✗  " #EXC " not thrown  (line %d)\n", __LINE__); } \
} while(0)

// ── Register VM helper ────────────────────────────────────────────────────────
struct RBS {
    CodeObject* co;
    explicit RBS(const char* name, int n_regs=32, bool is_mod=true){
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
    int S(const char* s)  { return co->intern(s); }
    int here()            { return (int)co->rinstructions.size(); }
};

// Helper: register VM'de struct instance oluştur
// sdef_val: StructDef value; args: argüman register'ları başlangıcı
// CALL rA=sdef_reg, rB=args_start, rC=n_args
// rA'ya result yazılır (callee register'ına)

// ═══════════════════════════════════════════════════════════════════════
// Test 1 — StructDef C++ API
// ═══════════════════════════════════════════════════════════════════════
static void test_structdef_basics() {
    SECTION("1. StructDef — field_index correctness");
    Value def_v = StructDef::make("Point", {"x","y"});
    auto* def   = def_v.as<StructDef>();
    CHECK(def->kind() == RefCounted::Kind::Struct);
    CHECK_EQ(def->name, std::string("Point"));
    CHECK_EQ(static_cast<int>(def->fields.size()), 2);
    CHECK_EQ(def->get_field_idx("x"), 0);
    CHECK_EQ(def->get_field_idx("y"), 1);
    CHECK_EQ(def->get_field_idx("z"), -1);
    CHECK(!def->has_method("area"));
    def_v.as_pointer()->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 2 — Struct instance creation via CALL
// Point(3,4) → p; check p.x==3, p.y==4
// r0=StructDef, r1=3, r2=4 → CALL r0,r1,2 → r0=instance
// ═══════════════════════════════════════════════════════════════════════
static void test_instance_creation() {
    SECTION("2. Struct instance: Point(3, 4)");
    Value def_v = StructDef::make("Point", {"x","y"});
    RBS b("<test_inst>");
    b.emit_Bx(ROp::LOAD_K,    0, b.K(def_v));              // r0=StructDef
    b.emit_Bx(ROp::LOAD_K,    1, b.K(Value::make_int(3))); // r1=3
    b.emit_Bx(ROp::LOAD_K,    2, b.K(Value::make_int(4))); // r2=4
    b.emit   (ROp::CALL,       0, 1, 2);                    // r0=Point(r1,r2)
    b.emit   (ROp::RETURN,     0, 0, 0);
    def_v.as_pointer()->release();

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_pointer());
    CHECK(r.as_pointer()->kind() == RefCounted::Kind::StructInstance);
    auto* inst = r.as<StructInstance>();
    CHECK_EQ(inst->def()->name, std::string("Point"));
    CHECK(inst->get_slot(0).as_int48() == 3);
    CHECK(inst->get_slot(1).as_int48() == 4);
    // NOT: r.as_pointer()->release() BURADA ÇAĞRILMAMALI — r, vm.exec()'in
    // döndürdüğü ham (retain edilmemiş) bir kopya; asıl sahiplik hâlâ VM'in
    // kendi register'ında. Onu burada release etmek, VM yıkıcısı aynı nesneyi
    // ikinci kez release ettiğinde use-after-free/çift-free'ye yol açıyordu
    // (bulundu: flaky segfault + ASan, bkz. BUG_REPORT.md kök neden #4).
    // VM'in kendi destructor'ı zaten register'ı düzgün release ediyor.
}

// ═══════════════════════════════════════════════════════════════════════
// Test 3 — LOAD_ATTR: p.x + p.y
// r0=Point(10,20), r1=r0.x, r2=r0.y, r3=r1+r2 → 30
// LOAD_ATTR rA, rB, rC: rA = rB.string_pool[rC]
// ═══════════════════════════════════════════════════════════════════════
static void test_load_attr() {
    SECTION("3. LOAD_ATTR: p.x + p.y = 30");
    Value def_v = StructDef::make("Point", {"x","y"});
    RBS b("<test_load_attr>");
    int ix = b.S("x"), iy = b.S("y");
    b.emit_Bx(ROp::LOAD_K, 0, b.K(def_v));
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(10)));
    b.emit_Bx(ROp::LOAD_K, 2, b.K(Value::make_int(20)));
    b.emit   (ROp::CALL,    0, 1, 2);                       // r0=Point(10,20)
    b.emit   (ROp::LOAD_ATTR, 1, 0, (uint8_t)ix);          // r1=r0.x
    b.emit   (ROp::LOAD_ATTR, 2, 0, (uint8_t)iy);          // r2=r0.y
    b.emit   (ROp::ADD,    3, 1, 2);
    b.emit   (ROp::RETURN, 3, 0, 0);
    def_v.as_pointer()->release();

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.to_int64() == 30);
}

// ═══════════════════════════════════════════════════════════════════════
// Test 4 — STORE_ATTR: p.x = 99
// STORE_ATTR rA=obj, rB=val, rC=attr_idx
// ═══════════════════════════════════════════════════════════════════════
static void test_store_attr() {
    SECTION("4. STORE_ATTR: p.x = 99");
    Value def_v = StructDef::make("Point", {"x","y"});
    RBS b("<test_store_attr>");
    int ix = b.S("x");
    b.emit_Bx(ROp::LOAD_K,    0, b.K(def_v));
    b.emit_Bx(ROp::LOAD_K,    1, b.K(Value::make_int(1)));
    b.emit_Bx(ROp::LOAD_K,    2, b.K(Value::make_int(2)));
    b.emit   (ROp::CALL,       0, 1, 2);                    // r0=Point(1,2)
    b.emit_Bx(ROp::LOAD_K,    1, b.K(Value::make_int(99)));
    b.emit   (ROp::STORE_ATTR, 0, 1, (uint8_t)ix);          // r0.x = r1
    b.emit   (ROp::LOAD_ATTR,  1, 0, (uint8_t)ix);          // r1 = r0.x
    b.emit   (ROp::RETURN,     1, 0, 0);
    def_v.as_pointer()->release();

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.to_int64() == 99);
}

// ═══════════════════════════════════════════════════════════════════════
// Test 5 — Constructor ArityError
// ═══════════════════════════════════════════════════════════════════════
static void test_constructor_arity_error() {
    SECTION("5. Constructor ArityError: Point(1) not Point(x,y)");
    Value def_v = StructDef::make("Nokta", {"x","y"});
    RBS b("<test_arity>");
    b.emit_Bx(ROp::LOAD_K, 0, b.K(def_v));
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(1)));
    b.emit   (ROp::CALL,   0, 1, 1);   // 1 arg, 2 expected
    b.emit   (ROp::RETURN_NULL, 0, 0, 0);
    def_v.as_pointer()->release();
    CHECK_THROWS(ArityError, { VM vm; vm.exec(b.co); });
    b.co->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 6 — AttributeError: undefined field read
// ═══════════════════════════════════════════════════════════════════════
static void test_undefined_field_read() {
    SECTION("6. AttributeError: read undefined field 'z'");
    Value def_v = StructDef::make("Point", {"x","y"});
    RBS b("<test_undef_read>");
    int iz = b.S("z");
    b.emit_Bx(ROp::LOAD_K, 0, b.K(def_v));
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(3)));
    b.emit_Bx(ROp::LOAD_K, 2, b.K(Value::make_int(4)));
    b.emit   (ROp::CALL,      0, 1, 2);
    b.emit   (ROp::LOAD_ATTR, 1, 0, (uint8_t)iz);
    b.emit   (ROp::RETURN_NULL,0,0,0);
    def_v.as_pointer()->release();
    CHECK_THROWS(AttributeError, { VM vm; vm.exec(b.co); });
    b.co->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 7 — AttributeError: undefined field write
// ═══════════════════════════════════════════════════════════════════════
static void test_undefined_field_write() {
    SECTION("7. AttributeError: write undefined field 'z'");
    Value def_v = StructDef::make("Point", {"x","y"});
    RBS b("<test_undef_write>");
    int iz = b.S("z");
    b.emit_Bx(ROp::LOAD_K,    0, b.K(def_v));
    b.emit_Bx(ROp::LOAD_K,    1, b.K(Value::make_int(3)));
    b.emit_Bx(ROp::LOAD_K,    2, b.K(Value::make_int(4)));
    b.emit   (ROp::CALL,       0, 1, 2);
    b.emit_Bx(ROp::LOAD_K,    1, b.K(Value::make_int(99)));
    b.emit   (ROp::STORE_ATTR, 0, 1, (uint8_t)iz);
    b.emit   (ROp::RETURN_NULL,0,0,0);
    def_v.as_pointer()->release();
    CHECK_THROWS(AttributeError, { VM vm; vm.exec(b.co); });
    b.co->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 8 — CALL_METHOD: area(r,w) → r*w
// fn area(self, w): ret self.x * w
// p = Rect(6), p.area(7) → 42
// Method call: LOAD_ATTR r_method, r_obj, attr_idx
//              CALL r_method, r_obj, n (self inject)
// ═══════════════════════════════════════════════════════════════════════
static void test_call_method_area() {
    SECTION("8. Method call: rect.area(w) = x*w");
    // fn area(self, w): return self.x * w
    RBS fn("<Rect.area>", 8, false);
    fn.co->params = {"self","w"};
    int ix = fn.S("x");
    // r0=self, r1=w
    fn.emit(ROp::LOAD_ATTR, 2, 0, (uint8_t)ix); // r2=self.x
    fn.emit(ROp::MUL,       3, 2, 1);            // r3=r2*r1
    fn.emit(ROp::RETURN,    3, 0, 0);
    Value fn_val = Value::make_pointer(fn.co);

    Value def_v = StructDef::make("Rect", {"x"});
    def_v.as<StructDef>()->add_method("area", fn_val);

    RBS b("<test_method_area>");
    int iarea = b.S("area");
    b.emit_Bx(ROp::LOAD_K, 0, b.K(def_v));
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(6)));
    b.emit   (ROp::CALL,   0, 1, 1);              // r0=Rect(6)
    // LOAD_ATTR r1 = r0.area  (method)
    b.emit   (ROp::LOAD_ATTR, 1, 0, (uint8_t)iarea);
    // CALL r1(method), r0(self+arg start), n_user=1
    // But method needs self: compiler injects self when n_params==n_args+1
    // r2 = 7 (user arg)
    b.emit_Bx(ROp::LOAD_K, 2, b.K(Value::make_int(7)));
    // CALL: r1=callee, r2=args_start, n=1; self=r1-1=r0 gets injected by VM
    b.emit   (ROp::CALL, 1, 2, 1);
    b.emit   (ROp::RETURN, 1, 0, 0);
    def_v.as_pointer()->release(); fn.co->release();

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.to_int64() == 42);
}

// ═══════════════════════════════════════════════════════════════════════
// Test 9 — Method returning string concat
// ═══════════════════════════════════════════════════════════════════════
static void test_call_method_string() {
    SECTION("9. Method returning string: name() = first+last");
    // fn name(self): ret self.first + " " + self.last
    RBS fn("<Person.name>", 8, false);
    fn.co->params = {"self"};
    int ifirst = fn.S("first"), ilast = fn.S("last");
    // r0=self
    fn.emit(ROp::LOAD_ATTR, 1, 0, (uint8_t)ifirst); // r1=first
    fn.emit(ROp::LOAD_ATTR, 2, 0, (uint8_t)ilast);  // r2=last
    fn.emit_Bx(ROp::LOAD_K, 3, fn.K(PolluxString::make(" ")));
    fn.emit(ROp::ADD, 4, 1, 3);  // r4=first+" "
    fn.emit(ROp::ADD, 5, 4, 2);  // r5=first+" "+last
    fn.emit(ROp::RETURN, 5, 0, 0);
    Value fn_val = Value::make_pointer(fn.co);

    Value def_v = StructDef::make("Person", {"first","last"});
    def_v.as<StructDef>()->add_method("name", fn_val);

    RBS b("<test_method_str>");
    int iname = b.S("name");
    b.emit_Bx(ROp::LOAD_K, 0, b.K(def_v));
    b.emit_Bx(ROp::LOAD_K, 1, b.K(PolluxString::make("John")));
    b.emit_Bx(ROp::LOAD_K, 2, b.K(PolluxString::make("Doe")));
    b.emit   (ROp::CALL,   0, 1, 2);              // r0=Person("John","Doe")
    b.emit   (ROp::LOAD_ATTR, 1, 0, (uint8_t)iname);
    b.emit   (ROp::CALL,   1, 2, 0);              // r1=r0.name()  (no user args)
    b.emit   (ROp::RETURN, 1, 0, 0);
    def_v.as_pointer()->release(); fn.co->release();

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.is_pointer());
    std::string s = r.as<PolluxString>()->str();
    CHECK_EQ(s, std::string("John Doe"));
    // NOT: r burada release edilmiyor — bkz. satır ~103'teki açıklama
    // (VM'in kendi register'ı zaten sahip, destructor onu düzgün temizler).
}

// ═══════════════════════════════════════════════════════════════════════
// Test 10 — Method mutates self field
// ═══════════════════════════════════════════════════════════════════════
static void test_method_mutates_self() {
    SECTION("10. Method mutates self: counter.inc()");
    // fn inc(self): self.n = self.n + 1
    RBS fn("<Counter.inc>", 8, false);
    fn.co->params = {"self"};
    int in = fn.S("n");
    fn.emit(ROp::LOAD_ATTR,  1, 0, (uint8_t)in);           // r1=self.n
    fn.emit_Bx(ROp::LOAD_K, 2, fn.K(Value::make_int(1)));  // r2=1
    fn.emit(ROp::ADD,        3, 1, 2);                       // r3=n+1
    fn.emit(ROp::STORE_ATTR, 0, 3, (uint8_t)in);            // self.n=r3
    fn.emit(ROp::RETURN_NULL,0,0,0);
    Value fn_val = Value::make_pointer(fn.co);

    Value def_v = StructDef::make("Counter", {"n"});
    def_v.as<StructDef>()->add_method("inc", fn_val);

    RBS b("<test_mutate>");
    int iinc = b.S("inc"), inn = b.S("n");
    b.emit_Bx(ROp::LOAD_K, 0, b.K(def_v));
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(0)));
    b.emit   (ROp::CALL,   0, 1, 1);               // r0=Counter(0)
    // Call inc() 3 times
    for (int i = 0; i < 3; i++) {
        b.emit(ROp::LOAD_ATTR, 1, 0, (uint8_t)iinc);
        b.emit(ROp::CALL,      1, 2, 0);            // inc() no user args
    }
    // return r0.n
    b.emit(ROp::LOAD_ATTR, 1, 0, (uint8_t)inn);
    b.emit(ROp::RETURN, 1, 0, 0);
    def_v.as_pointer()->release(); fn.co->release();

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.to_int64() == 3);
}

// ═══════════════════════════════════════════════════════════════════════
// Test 11 — Nested struct: Line(Point(0,0), Point(3,4))
// ═══════════════════════════════════════════════════════════════════════
static void test_nested_struct() {
    SECTION("11. Nested struct: line.a.x == 0");
    Value pt_def = StructDef::make("Point", {"x","y"});
    Value ln_def = StructDef::make("Line",  {"a","b"});

    RBS b("<test_nested>", 16);
    int ia = b.S("a"), ix = b.S("x");
    // p1 = Point(0,0)
    b.emit_Bx(ROp::LOAD_K, 0, b.K(pt_def));
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(0)));
    b.emit_Bx(ROp::LOAD_K, 2, b.K(Value::make_int(0)));
    b.emit   (ROp::CALL,   0, 1, 2);    // r0=Point(0,0)
    // p2 = Point(3,4)
    b.emit_Bx(ROp::LOAD_K, 3, b.K(pt_def));
    b.emit_Bx(ROp::LOAD_K, 4, b.K(Value::make_int(3)));
    b.emit_Bx(ROp::LOAD_K, 5, b.K(Value::make_int(4)));
    b.emit   (ROp::CALL,   3, 4, 2);    // r3=Point(3,4)
    // line = Line(r0, r3)
    b.emit_Bx(ROp::LOAD_K, 6, b.K(ln_def));
    b.emit   (ROp::CALL,   6, 0, 2);    // r6=Line(r0,r3)  args=r0..r1? No, r0 and r3
    // Wait — BUILD_ARGS: args must be contiguous
    // Rebuild: move r3→r1
    pt_def.as_pointer()->release();
    ln_def.as_pointer()->release();
    b.co->release();

    // Simpler: keep args contiguous
    pt_def = StructDef::make("Point", {"x","y"});
    ln_def = StructDef::make("Line",  {"a","b"});
    RBS b2("<test_nested2>", 16);
    int ia2 = b2.S("a"), ix2 = b2.S("x");
    // r0=PointDef, r1=0, r2=0 → r0=p1=Point(0,0)
    b2.emit_Bx(ROp::LOAD_K, 0, b2.K(pt_def));
    b2.emit_Bx(ROp::LOAD_K, 1, b2.K(Value::make_int(0)));
    b2.emit_Bx(ROp::LOAD_K, 2, b2.K(Value::make_int(0)));
    b2.emit   (ROp::CALL,   0, 1, 2);   // r0=Point(0,0)
    // r1=PointDef, r2=3, r3=4 → r1=p2=Point(3,4)
    b2.emit_Bx(ROp::LOAD_K, 1, b2.K(pt_def));
    b2.emit_Bx(ROp::LOAD_K, 2, b2.K(Value::make_int(3)));
    b2.emit_Bx(ROp::LOAD_K, 3, b2.K(Value::make_int(4)));
    b2.emit   (ROp::CALL,   1, 2, 2);   // r1=Point(3,4)
    // r2=LineDef, args=r0,r1 → r2=Line(p1,p2)
    b2.emit_Bx(ROp::LOAD_K, 2, b2.K(ln_def));
    b2.emit   (ROp::CALL,   2, 0, 2);   // r2=Line(r0,r1)
    // r3 = r2.a  (Point(0,0))
    b2.emit(ROp::LOAD_ATTR, 3, 2, (uint8_t)ia2);
    // r4 = r3.x
    b2.emit(ROp::LOAD_ATTR, 4, 3, (uint8_t)ix2);
    b2.emit(ROp::RETURN, 4, 0, 0);
    pt_def.as_pointer()->release();
    ln_def.as_pointer()->release();

    VM vm; Value r = vm.exec(b2.co); b2.co->release();
    CHECK(r.to_int64() == 0);
}

// ═══════════════════════════════════════════════════════════════════════
// Test 12 — Struct in list: [p1, p2] → p2.x
// ═══════════════════════════════════════════════════════════════════════
static void test_struct_in_list() {
    SECTION("12. Struct in list: list[1].x == 10");
    Value def_v = StructDef::make("Point", {"x","y"});
    RBS b("<test_struct_list>", 16);
    int ix = b.S("x");
    // r0=Point(5,6)
    b.emit_Bx(ROp::LOAD_K, 0, b.K(def_v));
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(5)));
    b.emit_Bx(ROp::LOAD_K, 2, b.K(Value::make_int(6)));
    b.emit   (ROp::CALL,   0, 1, 2);
    // r1=Point(10,20)
    b.emit_Bx(ROp::LOAD_K, 3, b.K(def_v));
    b.emit_Bx(ROp::LOAD_K, 4, b.K(Value::make_int(10)));
    b.emit_Bx(ROp::LOAD_K, 5, b.K(Value::make_int(20)));
    b.emit   (ROp::CALL,   3, 4, 2);   // r3=Point(10,20)
    // r1=r3 (move for BUILD_LIST contiguous)
    // BUILD_LIST r4, r0, 2 → r4=[r0, r1] but r1=? contiguous r0,r3 issue
    // Use MOVE: r1=r3
    b.emit(ROp::MOVE, 1, 3, 0);
    // r2=[r0,r1]  BUILD_LIST r2, r0, 2
    b.emit(ROp::BUILD_LIST, 2, 0, 2);
    // r3 = r2[1]
    b.emit_Bx(ROp::LOAD_K,    3, b.K(Value::make_int(1)));
    b.emit   (ROp::LOAD_INDEX, 4, 2, 3);  // r4=r2[1]=Point(10,20)
    b.emit   (ROp::LOAD_ATTR,  5, 4, (uint8_t)ix); // r5=r4.x
    b.emit   (ROp::RETURN, 5, 0, 0);
    def_v.as_pointer()->release();

    VM vm; Value r = vm.exec(b.co); b.co->release();
    CHECK(r.to_int64() == 10);
}

// ═══════════════════════════════════════════════════════════════════════
// Test 13 — AttributeError: undefined method via LOAD_ATTR
// ═══════════════════════════════════════════════════════════════════════
static void test_undefined_method() {
    SECTION("13. AttributeError: undefined method 'fly'");
    Value def_v = StructDef::make("Bird", {"name"});
    RBS b("<test_undef_method>");
    int ifly = b.S("fly");
    b.emit_Bx(ROp::LOAD_K, 0, b.K(def_v));
    b.emit_Bx(ROp::LOAD_K, 1, b.K(PolluxString::make("sparrow")));
    b.emit   (ROp::CALL,   0, 1, 1);
    b.emit   (ROp::LOAD_ATTR, 1, 0, (uint8_t)ifly);
    b.emit   (ROp::RETURN_NULL,0,0,0);
    def_v.as_pointer()->release();
    CHECK_THROWS(AttributeError, { VM vm; vm.exec(b.co); });
    b.co->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 14 — Method ArityError
// ═══════════════════════════════════════════════════════════════════════
static void test_method_arity_error() {
    SECTION("14. ArityError: method expects 1 user arg, got 0");
    RBS fn("<T.mul>", 8, false);
    fn.co->params = {"self","factor"};
    int iv = fn.S("v");
    fn.emit(ROp::LOAD_ATTR, 1, 0, (uint8_t)iv);
    fn.emit_Bx(ROp::LOAD_K, 2, fn.K(Value::make_int(0)));
    fn.emit(ROp::MUL, 3, 1, 2);
    fn.emit(ROp::RETURN, 3, 0, 0);
    Value fn_val = Value::make_pointer(fn.co);

    Value def_v = StructDef::make("T", {"v"});
    def_v.as<StructDef>()->add_method("mul", fn_val);

    RBS b("<test_method_arity>");
    int imul = b.S("mul");
    b.emit_Bx(ROp::LOAD_K, 0, b.K(def_v));
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(5)));
    b.emit   (ROp::CALL,   0, 1, 1);
    b.emit   (ROp::LOAD_ATTR, 1, 0, (uint8_t)imul);
    b.emit   (ROp::CALL,   1, 2, 0);   // 0 user args, but needs 1
    b.emit   (ROp::RETURN_NULL,0,0,0);
    def_v.as_pointer()->release(); fn.co->release();

    CHECK_THROWS(ArityError, { VM vm; vm.exec(b.co); });
    b.co->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 15 — type_name and value_to_string
// ═══════════════════════════════════════════════════════════════════════
static void test_type_name_and_str() {
    SECTION("15. type_name and value_to_string for struct_instance");
    Value def_v = StructDef::make("Vec2", {"x","y"});
    Value args[2] = {Value::make_int(1), Value::make_int(2)};
    Value inst = StructInstance::make(def_v, args, 2);

    CHECK_EQ(std::string(inst.type_name()), std::string("struct_instance"));
    std::string s = value_to_string(inst);
    CHECK(s.find("Vec2") != std::string::npos);

    inst.as_pointer()->release();
    def_v.as_pointer()->release();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 16 — RefCount lifecycle
// ═══════════════════════════════════════════════════════════════════════
static void test_refcount() {
    SECTION("16. RefCount — instance lifetime");
    Value def_v = StructDef::make("Pt", {"x"});
    CHECK(def_v.as_pointer()->ref_count() == 1);
    Value args[1] = {Value::make_int(7)};
    Value inst_v  = StructInstance::make(def_v, args, 1);
    CHECK(def_v.as_pointer()->ref_count() == 2);
    CHECK(inst_v.as_pointer()->ref_count() == 1);
    inst_v.as_pointer()->release();
    CHECK(def_v.as_pointer()->ref_count() == 1);
    def_v.as_pointer()->release();
    CHECK(true);
}

int main() {
    std::printf("==================================================\n");
    std::printf(" Pollux v5.4 — Struct / LOAD_ATTR / CALL_METHOD\n");
    std::printf("==================================================\n");

    test_structdef_basics();
    test_instance_creation();
    test_load_attr();
    test_store_attr();
    test_constructor_arity_error();
    test_undefined_field_read();
    test_undefined_field_write();
    test_call_method_area();
    test_call_method_string();
    test_method_mutates_self();
    test_nested_struct();
    test_struct_in_list();
    test_undefined_method();
    test_method_arity_error();
    test_type_name_and_str();
    test_refcount();

    std::printf("\n==================================================\n");
    int total = s_pass + s_fail;
    std::printf(" RESULT: %d / %d tests passed", s_pass, total);
    if (s_fail == 0) std::printf("  ✓  ALL PASSED\n");
    else             std::printf("  ✗  %d FAILED\n", s_fail);
    std::printf("==================================================\n");
    return s_fail ? 1 : 0;
}
