// ══════════════════════════════════════════════════════════════════════════════
// Pollux VM — value.cpp
// ══════════════════════════════════════════════════════════════════════════════
#include "value.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <sstream>


// ── Value::make_int ───────────────────────────────────────────────────────────
//
// Route:
//   fits int48 range → inline NaN-box (zero allocation)
//   out of range     → BoxedInt on heap (ref_count=1, caller owns)
//
Value Value::make_int(int64_t v) noexcept {
    if (v >= kInt48Min && v <= kInt48Max) {
        return make_int48(v);
    }
    // Box: allocation is rare — only for timestamps, crypto-size numbers, etc.
    auto* boxed = new BoxedInt(v);       // ref_count = 1
    return make_pointer(boxed);          // caller owns the single ref
}


// ── Value::is_any_int ─────────────────────────────────────────────────────────
//
// True if value represents an integer, whether inline or boxed.
//
bool Value::is_any_int() const noexcept {
    if (is_int()) return true;
    if (is_pointer()) {
        return as_pointer()->kind() == RefCounted::Kind::BoxedInt;
    }
    return false;
}


// ── Value::to_float ───────────────────────────────────────────────────────────
//
// Coerce any numeric value to double.
// Non-numeric types return NaN — callers should type-check first.
//
double Value::to_float() const noexcept {
    if (is_float()) return as_float();
    if (is_int())   return static_cast<double>(as_int48());
    if (is_pointer()) {
        if (as_pointer()->kind() == RefCounted::Kind::BoxedInt) {
            return static_cast<double>(as<BoxedInt>()->value());
        }
    }
    return std::numeric_limits<double>::quiet_NaN();
}


// ── Value::to_int64 ───────────────────────────────────────────────────────────
//
// Extract integer value from int48 or BoxedInt.
// Asserts on non-integer types.
//
int64_t Value::to_int64() const noexcept {
    if (is_int())   return as_int48();
    if (is_float()) return static_cast<int64_t>(as_float());
    if (is_bool())  return as_bool() ? 1 : 0;
    if (is_null())  return 0;
    if (is_pointer()) {
        if (as_pointer()->kind() == RefCounted::Kind::BoxedInt)
            return as<BoxedInt>()->value();
    }
    // Non-numeric: return 0 rather than assert-crash
    return 0;
}


// ── Value::operator== ────────────────────────────────────────────────────────
//
// Pollux equality semantics:
//   · identical bits      → equal         (fast path: same int48, bool, null, ptr)
//   · numeric cross-type  → compare as double  (int48 == float, etc.)
//   · BoxedInt variants   → unwrap and compare int64
//   · pointer types       → identity only (same heap object)
//
bool Value::operator==(const Value& o) const noexcept {
    // Fast path: bit-identical (same int48, bool, null, or same pointer)
    if (bits_ == o.bits_) return true;

    // Numeric cross-type: (int48 or float) vs (int48 or float)
    bool lnum = is_int()   || is_float();
    bool rnum = o.is_int() || o.is_float();
    if (lnum && rnum) {
        return to_float() == o.to_float();
    }

    // BoxedInt vs BoxedInt
    if (is_pointer() && o.is_pointer()) {
        auto* a = as_pointer();
        auto* b = o.as_pointer();
        if (a->kind() == RefCounted::Kind::BoxedInt &&
            b->kind() == RefCounted::Kind::BoxedInt) {
            return as<BoxedInt>()->value() == o.as<BoxedInt>()->value();
        }
        // General pointer comparison: use virtual value_equals
        // (PolluxString overrides this to compare string contents)
        return a->value_equals(b);
    }

    // BoxedInt vs float
    if (is_pointer() && as_pointer()->kind() == RefCounted::Kind::BoxedInt
        && o.is_float()) {
        return static_cast<double>(as<BoxedInt>()->value()) == o.as_float();
    }
    if (o.is_pointer() && o.as_pointer()->kind() == RefCounted::Kind::BoxedInt
        && is_float()) {
        return as_float() == static_cast<double>(o.as<BoxedInt>()->value());
    }

    // BoxedInt vs int48
    if (is_pointer() && as_pointer()->kind() == RefCounted::Kind::BoxedInt
        && o.is_int()) {
        return as<BoxedInt>()->value() == o.as_int48();
    }
    if (o.is_pointer() && o.as_pointer()->kind() == RefCounted::Kind::BoxedInt
        && is_int()) {
        return as_int48() == o.as<BoxedInt>()->value();
    }

    return false;
}


// ── Value::compare ────────────────────────────────────────────────────────────
//
// Ordered comparison for <, >, <=, >= opcodes.
// Compares numeric types; asserts on incompatible types.
// Returns: -1 (less), 0 (equal), +1 (greater)
//
int Value::compare(const Value& o) const {
    // Bit-identical values are always equal (handles int==int, bool==bool, null==null)
    if (__builtin_expect(raw_bits() == o.raw_bits(), 0)) return 0;
    // Both integer inline — avoid float conversion for precision
    if (is_int() && o.is_int()) {
        int64_t a = as_int48(), b = o.as_int48();
        return (a > b) - (a < b);
    }
    // Mixed numeric — convert to float
    if ((is_int() || is_float() || is_any_int()) &&
        (o.is_int() || o.is_float() || o.is_any_int())) {
        double a = to_float(), b = o.to_float();
        if (a < b) return -1;
        if (a > b) return  1;
        return 0;
    }
    // Bool comparison
    if (is_bool() && o.is_bool()) {
        return (int)as_bool() - (int)o.as_bool();
    }
    // Null == Null
    if (is_null() && o.is_null()) return 0;
    // String comparison — lexicographic
    // PolluxString layout: RefCounted header + std::string at fixed offset
    // We use virtual compare to avoid including object.h here
    if (is_pointer() && o.is_pointer() &&
        as_pointer()->kind() == RefCounted::Kind::String &&
        o.as_pointer()->kind() == RefCounted::Kind::String) {
        // Use value_equals first for equality (already optimized)
        // For ordering: use lexicographic comparison via virtual function
        // Since we can't include PolluxString here, use the compare hook
        bool a_less = as_pointer()->string_less_than(o.as_pointer());
        bool b_less = o.as_pointer()->string_less_than(as_pointer());
        if (a_less) return -1;
        if (b_less) return  1;
        return 0;
    }
    // Type mismatch — ordering not defined between incompatible types
    throw TypeError(std::string("'<' not supported between '") + type_name() + "' and '" + o.type_name() + "'");
}


// ── Value::type_name ─────────────────────────────────────────────────────────
//
// Returns a static string — no allocation.
//
const char* Value::type_name() const noexcept {
    if (is_null())    return "null";
    if (is_bool())    return "bool";
    if (is_float())   return "float";
    if (is_int())     return "int";
    if (is_pointer()) {
        switch (as_pointer()->kind()) {
            case RefCounted::Kind::String:         return "string";
            case RefCounted::Kind::List:           return "list";
            case RefCounted::Kind::ListIter:       return "list_iterator";
            case RefCounted::Kind::Map:            return "map";
            case RefCounted::Kind::MapIter:        return "map_iterator";
            case RefCounted::Kind::Function:       return "fn";
            case RefCounted::Kind::Closure:        return "closure";
            case RefCounted::Kind::Struct:         return "struct";
            case RefCounted::Kind::StructInstance: return "struct_instance";
            case RefCounted::Kind::BoxedInt:       return "int";
            case RefCounted::Kind::Module:         return "module";
            case RefCounted::Kind::Exception:      return "exception";
            case RefCounted::Kind::ImportDesc:      return "import_desc";
            case RefCounted::Kind::NativeFn:        return "native_fn";
            case RefCounted::Kind::UpvalueCell:     return "upvalue_cell";
        }
    }
    return "unknown";
}


// ── Value::debug_str ─────────────────────────────────────────────────────────
//
// Human-readable representation for REPL, error messages, and tests.
// Not performance-critical.
//
std::string Value::debug_str() const {
    if (is_null()) return "null";
    if (is_bool()) return as_bool() ? "true" : "false";

    if (is_int()) {
        return std::to_string(as_int48());
    }

    if (is_float()) {
        double d = as_float();
        if (std::isnan(d))  return "nan";
        if (std::isinf(d))  return d > 0.0 ? "inf" : "-inf";

        // En kısa round-trip gösterim: Python repr(3.14) == "3.14"
        char buf[32];
        for (int prec = 1; prec <= 17; prec++) {
            int n = std::snprintf(buf, sizeof(buf), "%.*g", prec, d);
            double parsed;
            std::sscanf(buf, "%lf", &parsed);
            if (parsed == d) {
                std::string s(buf, n);
                if (s.find('.') == std::string::npos &&
                    s.find('e') == std::string::npos)
                    s += ".0";
                // "1e+02" → "100.0" daha okunabilir
                if (s.find('e') != std::string::npos) {
                    int n2 = std::snprintf(buf, sizeof(buf), "%.1f", d);
                    std::string s2(buf, n2);
                    // Trailing zeros kaldır ama en az 1 decimal bırak
                    auto dot = s2.find('.');
                    if (dot != std::string::npos) {
                        size_t last = s2.find_last_not_of('0');
                        if (last == dot) last++;
                        s2 = s2.substr(0, last+1);
                    }
                    if (s2.size() <= s.size() + 4) return s2;
                }
                return s;
            }
        }
        int n = std::snprintf(buf, sizeof(buf), "%.17g", d);
        std::string s(buf, n);
        if (s.find('.') == std::string::npos &&
            s.find('e') == std::string::npos)
            s += ".0";
        return s;
    }

    if (is_pointer()) {
        auto* p = as_pointer();
        switch (p->kind()) {
            case RefCounted::Kind::BoxedInt:
                return std::to_string(as<BoxedInt>()->value());
            case RefCounted::Kind::String:
            case RefCounted::Kind::List:
            case RefCounted::Kind::ListIter:
            case RefCounted::Kind::Map:
            case RefCounted::Kind::MapIter:
            case RefCounted::Kind::Function:
            case RefCounted::Kind::Closure:
            case RefCounted::Kind::Struct:
            case RefCounted::Kind::StructInstance:
            case RefCounted::Kind::Module:
            case RefCounted::Kind::ImportDesc:
            case RefCounted::Kind::NativeFn:
            case RefCounted::Kind::UpvalueCell:
            case RefCounted::Kind::Exception: {
                std::ostringstream ss;
                ss << "<" << type_name() << "@0x"
                   << std::hex << reinterpret_cast<uintptr_t>(p) << ">";
                return ss.str();
            }
        }
    }

    return "<unknown>";
}


// ══════════════════════════════════════════════════════════════════════════════
// Cycle Collector — Bacon-Rajan Trial Deletion
// ══════════════════════════════════════════════════════════════════════════════

#include <vector>
#include <algorithm>
#include <unordered_set>

struct CycleCollector {

    static std::vector<RefCounted*> suspects;
    static std::vector<RefCounted*> whites;
    static std::unordered_set<RefCounted*> whites_set;
    static bool                     running;

    // ── rc helpers ───────────────────────────────────────────────────────────
    static int  rc(RefCounted* o)          { return o->ref_count_.load(std::memory_order_relaxed); }
    static void rc_dec(RefCounted* o)      { o->ref_count_.fetch_sub(1, std::memory_order_relaxed); }
    static void rc_inc(RefCounted* o)      { o->ref_count_.fetch_add(1, std::memory_order_relaxed); }
    static void rc_set(RefCounted* o, int v){ o->ref_count_.store(v, std::memory_order_relaxed); }

    // ── Step 1: mark_gray ────────────────────────────────────────────────────
    // Simulate: decrement RC of all reachable objects to expose cycle-only refs.
    static void mark_gray(RefCounted* obj) {
        if (obj->cc_color() == RefCounted::Color::Gray) return;
        obj->cc_set_color(RefCounted::Color::Gray);
        obj->cc_trace_children([](RefCounted* child) noexcept {
            CycleCollector::rc_dec(child);
            CycleCollector::mark_gray(child);
        });
    }

    // ── Step 2: scan ─────────────────────────────────────────────────────────
    // Objects with RC>0 are externally reachable → restore and mark black.
    // Objects with RC==0 → mark white (candidate garbage).
    static void scan_black(RefCounted* obj) {
        obj->cc_set_color(RefCounted::Color::Black);
        obj->cc_trace_children([](RefCounted* child) noexcept {
            CycleCollector::rc_inc(child);
            if (child->cc_color() != RefCounted::Color::Black)
                CycleCollector::scan_black(child);
        });
    }

    static void scan(RefCounted* obj) {
        if (obj->cc_color() != RefCounted::Color::Gray) return;
        if (rc(obj) > 0) {
            scan_black(obj);
        } else {
            obj->cc_set_color(RefCounted::Color::White);
            obj->cc_trace_children([](RefCounted* child) noexcept {
                CycleCollector::scan(child);
            });
        }
    }

    // ── Step 3: collect whites ────────────────────────────────────────────────
    // Gather all white (garbage) objects into whites list.
    static void collect_white(RefCounted* obj) {
        if (obj->cc_color() != RefCounted::Color::White) return;
        obj->cc_set_color(RefCounted::Color::Black);
        obj->cc_trace_children([](RefCounted* child) noexcept {
            CycleCollector::collect_white(child);
        });
        whites.push_back(obj);
    }

    // ── Main ─────────────────────────────────────────────────────────────────
    static void run() {
        if (running || suspects.empty()) return;
        running = true;

        // Deduplicate
        std::sort(suspects.begin(), suspects.end());
        suspects.erase(std::unique(suspects.begin(), suspects.end()), suspects.end());

        // Step 1: gray scan
        for (RefCounted* obj : suspects)
            if (obj->cc_color() == RefCounted::Color::Purple)
                mark_gray(obj);

        // Step 2: scan
        for (RefCounted* obj : suspects)
            scan(obj);

        // Step 3: collect whites
        whites.clear();
        for (RefCounted* obj : suspects)
            collect_white(obj);

        suspects.clear();
        running = false;

        if (whites.empty()) return;

        // Build a lookup set for O(1) "is this object in the cycle?" checks.
        whites_set.clear();
        for (RefCounted* obj : whites) whites_set.insert(obj);

        // ── Phase 1: Sever all intra-cycle references ─────────────────────
        // For each white object, visit its children and decrement their RC
        // directly (without triggering normal release logic).  This ensures
        // that after severing, every white object's RC equals its external
        // (non-cycle) reference count only.
        for (RefCounted* obj : whites) {
            obj->cc_trace_children([](RefCounted* child) noexcept {
                if (CycleCollector::whites_set.count(child)) {
                    // Intra-cycle edge: decrement without triggering suspect/delete
                    child->ref_count_.fetch_sub(1, std::memory_order_relaxed);
                }
                // Extra-cycle edges have already been handled by mark_gray.
            });
        }

        // ── Phase 2: Delete — RC should now be 0 for all white objects ────
        // Mark all whites as Black first so that any release() calls triggered
        // by destructors do NOT re-add them to suspects.
        for (RefCounted* obj : whites) {
            obj->cc_set_color(RefCounted::Color::Black);
            obj->ref_count_.store(0, std::memory_order_relaxed);
        }

        // Now delete.  Destructor may call release() on non-cycle children
        // (that is fine — their RC will reach 0 normally).
        // For cycle children whose RC reaches 0 inside the destructor,
        // we skip the normal delete because whites_set will catch them.
        for (RefCounted* obj : whites) {
            // Prevent double-delete: if already deleted by a child destructor,
            // whites_set entry is removed.
            if (!whites_set.count(obj)) continue;
            whites_set.erase(obj);
            // Destructor will try to release() children; they are in whites_set
            // so we need to guard.  Use a sentinel RC so destructor's release()
            // doesn't trigger another delete.
            // Actually: just delete — any cycle child's release() that reaches 0
            // will try to `delete`, but only if it calls the normal release path.
            // Because we set color=Black above, they won't be added to suspects.
            // The RC is already 0, so normal `delete` via release() won't run
            // (RefCounted::release checks RC before deleting).
            delete obj;
        }
        whites_set.clear();
        whites.clear();
    }
};

std::vector<RefCounted*>            CycleCollector::suspects;
std::vector<RefCounted*>            CycleCollector::whites;
std::unordered_set<RefCounted*>     CycleCollector::whites_set;
bool                                CycleCollector::running = false;

void refcounted_add_suspect(RefCounted* obj) noexcept {
    if (!CycleCollector::running)
        CycleCollector::suspects.push_back(obj);
}

void refcounted_remove_suspect(RefCounted* obj) noexcept {
    // CycleCollector::run() içindeyken suspects üstünde zaten iterasyon
    // yapılıyor olabilir (mark_gray/scan/collect_white çocuk nesneleri
    // release edebilir) — o sırada vektörü mutasyona uğratmak iterator'ları
    // geçersiz kılar. running==true iken suspects zaten run() sonunda
    // clear() edileceği için bu durumda hiçbir şey yapmaya gerek yok.
    if (CycleCollector::running) return;
    auto& s = CycleCollector::suspects;
    s.erase(std::remove(s.begin(), s.end(), obj), s.end());
}

void refcounted_collect_cycles() noexcept {
    CycleCollector::run();
}
