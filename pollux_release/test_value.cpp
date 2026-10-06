// ══════════════════════════════════════════════════════════════════════════════
// test_value.cpp — NaN-boxing unit tests
//
//   g++ -std=c++17 -O2 -Wall -Wextra value.cpp test_value.cpp -o test_value
// ══════════════════════════════════════════════════════════════════════════════
#include "value.h"
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <string>

// ── Minimal test harness ─────────────────────────────────────────────────────
static int  s_total  = 0;
static int  s_passed = 0;
static const char* s_section = "";

#define SECTION(name)  do { s_section = (name); \
    printf("\n%s\n", s_section); } while(0)

#define CHECK(expr) do {                                                       \
    s_total++;                                                                 \
    if (expr) { s_passed++; printf("  PASS  %s\n", #expr); }                  \
    else { printf("  FAIL  %s  (line %d)\n", #expr, __LINE__); }              \
} while(0)

#define CHECK_EQ(a, b) do {                                                    \
    s_total++;                                                                 \
    auto _a = (a); auto _b = (b);                                              \
    if (_a == _b) { s_passed++; printf("  PASS  %s == %s\n", #a, #b); }       \
    else { printf("  FAIL  %s != %s  (line %d)\n", #a, #b, __LINE__); }       \
} while(0)


// ── Concrete RefCounted subclass for pointer tests ────────────────────────────
class DummyObj : public RefCounted {
public:
    explicit DummyObj(int tag) : tag_(tag) {}
    Kind kind() const noexcept override { return Kind::Module; }  // arbitrary
    int  tag()  const noexcept { return tag_; }
private:
    int tag_;
};


// ══════════════════════════════════════════════════════════════════════════════
int main() {
    printf("══════════════════════════════════════════\n");
    printf(" Pollux NaN-boxing — Value unit tests\n");
    printf("══════════════════════════════════════════\n");

    // ── 1. Size and layout ───────────────────────────────────────────────────
    SECTION("1. Size and layout guarantees");
    CHECK(sizeof(Value) == 8);

    // Verify bit constants
    CHECK(Value::kTagBase    == 0x7FFC000000000000ULL);
    CHECK(Value::kTaggedMask == 0xFFFC000000000000ULL);
    CHECK(Value::kInt48Min   == -(1LL << 47));
    CHECK(Value::kInt48Max   ==  (1LL << 47) - 1);


    // ── 2. Null ──────────────────────────────────────────────────────────────
    SECTION("2. Null");
    Value vn = Value::make_null();
    CHECK(vn.is_null());
    CHECK(!vn.is_bool());
    CHECK(!vn.is_int());
    CHECK(!vn.is_float());
    CHECK(!vn.is_pointer());
    CHECK(!vn.truthy());
    CHECK_EQ(std::string(vn.type_name()), std::string("null"));
    CHECK_EQ(vn.debug_str(), std::string("null"));

    // Two nulls are equal
    CHECK(vn == Value::make_null());


    // ── 3. Bool ─────────────────────────────────────────────────────────────
    SECTION("3. Bool");
    Value vtrue  = Value::make_bool(true);
    Value vfalse = Value::make_bool(false);

    CHECK(vtrue.is_bool());
    CHECK(vtrue.as_bool()  == true);
    CHECK(!vfalse.as_bool());
    CHECK(vtrue.truthy());
    CHECK(!vfalse.truthy());
    CHECK(vtrue  == Value::make_bool(true));
    CHECK(vfalse == Value::make_bool(false));
    CHECK(vtrue  != vfalse);
    CHECK_EQ(vtrue.debug_str(),  std::string("true"));
    CHECK_EQ(vfalse.debug_str(), std::string("false"));


    // ── 4. Float ─────────────────────────────────────────────────────────────
    SECTION("4. Float");
    Value vpi   = Value::make_float(3.14159);
    Value vneg  = Value::make_float(-1.5);
    Value vzero = Value::make_float(0.0);

    CHECK(vpi.is_float());
    CHECK(!vpi.is_tagged());
    CHECK(std::abs(vpi.as_float() - 3.14159) < 1e-10);
    CHECK(vneg.as_float() == -1.5);
    CHECK(!vzero.truthy());
    CHECK(vpi.truthy());
    CHECK_EQ(std::string(vpi.type_name()), std::string("float"));

    // Float round-trip
    double vals[] = {0.0, 1.0, -1.0, 1e100, -1e100, 0.1, 1.0/3.0};
    for (double d : vals) {
        Value v = Value::make_float(d);
        CHECK(v.is_float());
        CHECK(v.as_float() == d);
    }

    // NaN canonicalization — hardware NaN must not leak a tagged value
    Value vnan = Value::make_float(std::numeric_limits<double>::quiet_NaN());
    CHECK(vnan.is_float());         // not tagged
    CHECK(!vnan.is_null());
    CHECK(std::isnan(vnan.as_float()));
    // Ensure our canonical NaN has bit50=0 (not a Pollux tagged value)
    CHECK((vnan.raw_bits() & Value::kPolluxBit) == 0);

    // Infinity
    Value vinf  = Value::make_float(std::numeric_limits<double>::infinity());
    Value vninf = Value::make_float(-std::numeric_limits<double>::infinity());
    CHECK(vinf.is_float());
    CHECK(std::isinf(vinf.as_float()));
    CHECK_EQ(vinf.debug_str(),  std::string("inf"));
    CHECK_EQ(vninf.debug_str(), std::string("-inf"));


    // ── 5. Int48 inline ──────────────────────────────────────────────────────
    SECTION("5. Int48 inline");
    Value vzero_i = Value::make_int(0);
    Value vone    = Value::make_int(1);
    Value vnegone = Value::make_int(-1);
    Value vmax48  = Value::make_int(Value::kInt48Max);
    Value vmin48  = Value::make_int(Value::kInt48Min);

    CHECK(vzero_i.is_int());
    CHECK(vzero_i.is_tagged());
    CHECK(vzero_i.as_int48() == 0);
    CHECK(vone.as_int48()    == 1);
    CHECK(vnegone.as_int48() == -1);
    CHECK(vmax48.as_int48()  == Value::kInt48Max);
    CHECK(vmin48.as_int48()  == Value::kInt48Min);

    // Sign extension correctness
    CHECK(vnegone.as_int48() < 0);
    CHECK(vmin48.as_int48()  < 0);

    // Inline int does NOT produce a pointer
    CHECK(!vzero_i.is_pointer());
    CHECK(!vone.is_pointer());

    // Truthiness
    CHECK(!vzero_i.truthy());
    CHECK(vone.truthy());
    CHECK(vnegone.truthy());

    CHECK_EQ(std::string(vone.type_name()), std::string("int"));
    CHECK_EQ(vone.debug_str(), std::string("1"));
    CHECK_EQ(vnegone.debug_str(), std::string("-1"));


    // ── 6. Int64 boxing ──────────────────────────────────────────────────────
    SECTION("6. Int64 boxing (overflow)");
    int64_t big_pos = Value::kInt48Max + 1;
    int64_t big_neg = Value::kInt48Min - 1;

    Value vbig_p = Value::make_int(big_pos);
    Value vbig_n = Value::make_int(big_neg);

    // Must be pointer (boxed)
    CHECK(vbig_p.is_pointer());
    CHECK(vbig_n.is_pointer());
    CHECK(vbig_p.as_pointer()->kind() == RefCounted::Kind::BoxedInt);
    CHECK(vbig_n.as_pointer()->kind() == RefCounted::Kind::BoxedInt);

    CHECK(vbig_p.as<BoxedInt>()->value() == big_pos);
    CHECK(vbig_n.as<BoxedInt>()->value() == big_neg);

    // is_any_int true for both inline and boxed
    CHECK(vone.is_any_int());
    CHECK(vbig_p.is_any_int());

    // to_int64
    CHECK(vone.to_int64()   == 1);
    CHECK(vbig_p.to_int64() == big_pos);

    // Equality: boxed == boxed, boxed == float coercion
    Value vbig_p2 = Value::make_int(big_pos);
    CHECK(vbig_p == vbig_p2);
    vbig_p.as_pointer()->release();   // vbig_p2 still alive
    vbig_p2.as_pointer()->release();

    // Cleanup big_neg
    vbig_n.as_pointer()->release();


    // ── 7. Pointer ───────────────────────────────────────────────────────────
    SECTION("7. Pointer (RefCounted)");
    auto* obj = new DummyObj(42);   // ref_count = 1
    Value vptr = Value::make_pointer(obj);

    CHECK(vptr.is_pointer());
    CHECK(vptr.is_tagged());
    CHECK(!vptr.is_null());
    CHECK(!vptr.is_int());
    CHECK(vptr.truthy());
    CHECK(vptr.as_pointer() == obj);
    CHECK(vptr.as<DummyObj>()->tag() == 42);

    // Same pointer → equal
    Value vptr2 = Value::make_pointer(obj);
    CHECK(vptr == vptr2);

    // Different object → not equal
    auto* obj2 = new DummyObj(99);
    Value vptr3 = Value::make_pointer(obj2);
    CHECK(vptr != vptr3);

    obj->release();   // ref was 1, now 0 → deleted
    obj2->release();


    // ── 8. RefCounted reference counting ─────────────────────────────────────
    SECTION("8. RefCounted RC mechanics");
    auto* rc = new DummyObj(0);
    CHECK(rc->ref_count() == 1);

    rc->retain();
    CHECK(rc->ref_count() == 2);

    rc->retain();
    CHECK(rc->ref_count() == 3);

    rc->release();
    CHECK(rc->ref_count() == 2);

    rc->release();
    CHECK(rc->ref_count() == 1);

    rc->release();  // → 0, object deleted (no crash = pass)
    CHECK(true);    // survived


    // ── 9. ValueHandle RAII ───────────────────────────────────────────────────
    SECTION("9. ValueHandle RAII");

    // Scalar (no RC changes)
    {
        ValueHandle h(Value::make_int(7));
        CHECK(h.is_int());
        CHECK(h.get().as_int48() == 7);
    }   // no crash = pass

    // Pointer: handle retains on construction, releases on destruction
    {
        auto* o = new DummyObj(1);
        CHECK(o->ref_count() == 1);
        {
            ValueHandle h(Value::make_pointer(o));
            CHECK(o->ref_count() == 2);
            {
                ValueHandle h2(h);             // copy → retain
                CHECK(o->ref_count() == 3);
            }                                  // h2 destroyed → release
            CHECK(o->ref_count() == 2);
        }                                      // h destroyed → release
        CHECK(o->ref_count() == 1);
        o->release();
    }

    // Move semantics: no extra RC change
    {
        auto* o = new DummyObj(2);
        CHECK(o->ref_count() == 1);
        ValueHandle h1(Value::make_pointer(o));
        CHECK(o->ref_count() == 2);
        ValueHandle h2(std::move(h1));    // move: h1 → null, h2 takes ownership
        CHECK(h1.is_null());
        CHECK(o->ref_count() == 2);       // no extra retain/release
        h2.reset();
        CHECK(o->ref_count() == 1);       // h2 released
        o->release();
    }

    // Assignment
    {
        auto* o1 = new DummyObj(10);
        auto* o2 = new DummyObj(20);
        ValueHandle h(Value::make_pointer(o1));
        CHECK(o1->ref_count() == 2);
        h = Value::make_pointer(o2);          // release o1, retain o2
        CHECK(o1->ref_count() == 1);
        CHECK(o2->ref_count() == 2);
        h.reset();
        CHECK(o2->ref_count() == 1);
        o1->release();
        o2->release();
    }


    // ── 10. Cross-type equality ───────────────────────────────────────────────
    SECTION("10. Cross-type equality (numeric coercion)");
    Value i5   = Value::make_int(5);
    Value f5   = Value::make_float(5.0);
    Value f5_5 = Value::make_float(5.5);

    CHECK(i5 == f5);        // int48(5) == float(5.0)
    CHECK(f5 == i5);        // symmetric
    CHECK(i5 != f5_5);
    CHECK(Value::make_int(0) == Value::make_float(0.0));
    CHECK(Value::make_int(-1) != Value::make_null());
    CHECK(Value::make_null()  != Value::make_bool(false));


    // ── 11. Comparison (ordering) ─────────────────────────────────────────────
    SECTION("11. Ordered comparison");
    CHECK(Value::make_int(1).compare(Value::make_int(2))   == -1);
    CHECK(Value::make_int(2).compare(Value::make_int(2))   ==  0);
    CHECK(Value::make_int(3).compare(Value::make_int(2))   ==  1);
    CHECK(Value::make_float(1.5).compare(Value::make_float(2.5)) == -1);
    CHECK(Value::make_int(3).compare(Value::make_float(2.9))     ==  1);


    // ── 12. No collision between types ───────────────────────────────────────
    SECTION("12. Type distinctness — no tag collision");
    Value types[] = {
        Value::make_null(),
        Value::make_bool(true),
        Value::make_bool(false),
        Value::make_int(0),
        Value::make_float(0.0),
    };
    // Null ≠ false ≠ 0 ≠ 0.0 (Pollux strict type equality)
    for (int i = 0; i < 5; i++) {
        for (int j = 0; j < 5; j++) {
            if (i == j) continue;
            // int(0) == float(0.0) is the only cross-type equality allowed
            bool allowed_cross = (i == 3 && j == 4) || (i == 4 && j == 3);
            if (!allowed_cross) {
                CHECK(types[i] != types[j]);
            }
        }
    }
    // The one numeric coercion we DO allow
    CHECK(Value::make_int(0) == Value::make_float(0.0));


    // ── 13. to_float coercion ─────────────────────────────────────────────────
    SECTION("13. to_float");
    CHECK(Value::make_int(42).to_float()     == 42.0);
    CHECK(Value::make_float(3.14).to_float() == 3.14);


    // ── 14. debug_str edge cases ─────────────────────────────────────────────
    SECTION("14. debug_str");
    CHECK_EQ(Value::make_int(0).debug_str(),    std::string("0"));
    CHECK_EQ(Value::make_int(-999).debug_str(), std::string("-999"));
    CHECK_EQ(Value::make_bool(true).debug_str(), std::string("true"));
    CHECK_EQ(Value::make_null().debug_str(),     std::string("null"));
    // Float that looks like int gets ".0" suffix
    std::string f1s = Value::make_float(1.0).debug_str();
    CHECK(f1s.find('.') != std::string::npos || f1s.find('e') != std::string::npos);


    // ── Summary ──────────────────────────────────────────────────────────────
    printf("\n══════════════════════════════════════════\n");
    printf(" SONUÇ: %d / %d test geçti", s_passed, s_total);
    if (s_passed == s_total) {
        printf("  ✓  TÜM TESTLER BAŞARILI\n");
    } else {
        printf("  ✗  %d BAŞARISIZ\n", s_total - s_passed);
    }
    printf("══════════════════════════════════════════\n");

    return (s_passed == s_total) ? 0 : 1;
}
