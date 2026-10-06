#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// Pollux VM — value.h
// NaN-boxed 64-bit value representation
//
// IEEE 754 double-precision layout (64 bits):
//   bit 63      : sign
//   bits 62–52  : exponent (11 bits)
//   bits 51–0   : mantissa (52 bits)
//
// NaN condition: exponent = 0x7FF (all ones) AND mantissa ≠ 0
// Quiet NaN   : bit51 = 1
//
// ── Pollux tagging scheme ───────────────────────────────────────────────────
//
//   Normal float  → stored as-is (NaNs canonicalized to kCanonicalNaN)
//   Tagged value  → bits63–50 = 0x7FFC (bit63=0, bits62–52=0x7FF, bit51=1, bit50=1)
//
//   Tagged layout:
//     [63] = 0
//     [62–52] = 0x7FF          ← NaN exponent
//     [51]    = 1              ← quiet NaN marker
//     [50]    = 1              ← Pollux ownership tag (distinguishes us from hw NaN)
//     [49–48] = type (2 bits)  ← 00=null  01=bool  10=int  11=pointer
//     [47–0]  = payload (48 bits)
//
//   Type encodings:
//     00  null     payload = 0
//     01  bool     payload = 0 (false) | 1 (true)
//     10  int      payload = int48, sign-extended  (int64 out of range → BoxedInt)
//     11  pointer  payload = lower 48 bits of aligned heap pointer
//
//   Float disambiguation: is_tagged() checks bits63–50 == 0x7FFC.
//   All canonical floats (including our canonical NaN) have bit50=0,
//   so they never collide with tagged values.
//
// ══════════════════════════════════════════════════════════════════════════════

#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>


// Forward declarations
class RefCounted;
class BoxedInt;
// ── Runtime exception types (used in value/object/vm layers) ────────────────
#include <stdexcept>
struct PolluxError : std::runtime_error {
    explicit PolluxError(const std::string& msg) : std::runtime_error(msg) {}
};
struct TypeError         : PolluxError { using PolluxError::PolluxError; };
struct ValueError        : PolluxError { using PolluxError::PolluxError; };
struct NameError         : PolluxError { using PolluxError::PolluxError; };
struct ZeroDivisionError : PolluxError { using PolluxError::PolluxError; };
struct ArityError        : PolluxError { using PolluxError::PolluxError; };
struct AttributeError    : PolluxError { using PolluxError::PolluxError; };
struct KeyError           : PolluxError { using PolluxError::PolluxError; };
// ────────────────────────────────────────────────────────────────────────────

class Value;
class ValueHandle;


// ══════════════════════════════════════════════════════════════════════════════
// RefCounted — base class for all heap-allocated Pollux objects
//
// Ownership rules:
//   · ref_count starts at 1 on construction (caller owns one ref)
//   · retain()  : +1 (borrow → own)
//   · release() : -1 (own → done); deletes self when count reaches 0
//   · VM exec loop uses raw Value + manual retain/release on push/pop
//   · Higher-level code (Namespace, locals) uses ValueHandle (RAII)
//
// Thread safety:
//   ref_count_ is std::atomic<int> — safe for spawn/parallel features.
//   Object data itself is NOT protected; caller is responsible for
//   data-race-free access (immutable after construction wherever possible).
// ══════════════════════════════════════════════════════════════════════════════
// ── Cycle Collector (Bacon-Rajan Trial Deletion) ───────────────────────────
// Suspects: objects whose RC decreased but didn't hit zero.
// These may be cycle roots.  collect_cycles() runs trial deletion to find
// and free unreachable cycles.
extern void refcounted_collect_cycles() noexcept;
extern void refcounted_add_suspect(RefCounted* obj) noexcept;
// Bir nesne normal yoldan (refcount 0'a düşerek) silinirken, daha önce
// "Purple" (cycle-suspect) işaretlenip global suspects listesine eklenmişse
// bu fonksiyon onu oradan çıkarır. Aksi halde suspects, artık delete edilmiş
// bir nesneye dangling pointer tutmaya devam eder — sonraki
// refcounted_collect_cycles() çağrısı bu pointer'ı dereference edip
// use-after-free/segfault'a yol açar. (Bulundu: flaky test_struct/
// test_module/test_list_iter çökmeleri, GDB ile izole edildi.)
extern void refcounted_remove_suspect(RefCounted* obj) noexcept;

class RefCounted {
public:
    // Cycle collector color (3 bits in cc_color_)
    enum class Color : uint8_t {
        Black  = 0,  // in use or free
        Gray   = 1,  // possible member of cycle (being scanned)
        White  = 2,  // member of garbage cycle (trial delete)
        Purple = 3,  // candidate root (RC dropped but not freed)
    };

    // Object kind — used by VM for fast type dispatch without dynamic_cast
    enum class Kind : uint8_t {
        String,
        List,
        ListIter,        // PolluxList::Iterator  (distinct from List!)
        Map,
        MapIter,         // PolluxMap::Iterator   (distinct from Map!)
        Function,        // compiled CodeObject wrapper
        Closure,         // function + captured upvalues
        Struct,          // struct definition (fields + methods)
        StructInstance,  // struct instance (field values)
        BoxedInt,        // int64 that didn't fit in int48
        Module,          // imported module namespace
        Exception,       // PolluxException (type + message + traceback)
        ImportDesc,      // import descriptor tuple: ('import'/'from_import', mod, sym)
        NativeFn,        // built-in native C++ function
        UpvalueCell,     // mutable heap cell for shared closure state
        RangeIter,       // lazy integer range iterator (start..end step N)
    };

    // Content-based equality — called by Value::operator== for pointer types.
    // Default: pointer identity.  PolluxString overrides to compare contents.
    virtual bool value_equals(const RefCounted* other) const noexcept {
        return this == other;
    }

    // Lexicographic less-than for strings. Default: false (non-strings).
    // PolluxString overrides to compare string contents.
    virtual bool string_less_than(const RefCounted* /*other*/) const noexcept {
        return false;
    }

    virtual Kind kind() const noexcept = 0;
    // Empty check for truthy() semantics — overridden by String, List, Map
    virtual bool is_empty() const noexcept { return false; }
    virtual ~RefCounted() = default;

    void retain() noexcept {
        ref_count_.fetch_add(1, std::memory_order_relaxed);
    }

    void release() noexcept {
        auto prev = ref_count_.fetch_sub(1, std::memory_order_acq_rel);
        if (prev == 1) {
            // RC hit zero: definitely garbage, free immediately.
            //
            // ÖNEMLİ: Eğer bu nesne daha önce Purple işaretlenip global
            // CycleCollector::suspects listesine eklendiyse, önce oradan
            // çıkarmalıyız. Aksi halde suspects, az sonra delete edilecek bu
            // nesneye dangling pointer tutmaya devam eder — bir sonraki
            // refcounted_collect_cycles() çağrısı (HERHANGİ bir VM
            // instance'ından, çünkü suspects process-global) bu pointer'ı
            // dereference edip use-after-free/segfault'a yol açar.
            if (cc_color_ == Color::Purple) refcounted_remove_suspect(this);
            cc_color_ = Color::Black;
            delete this;
        } else if (prev <= 0) {
            // RC was already 0 (set by CycleCollector before delete).
            // Don't double-delete.  CycleCollector handles this object.
            return;
        } else {
            // RC decreased but not zero: potential cycle root
            if (may_have_children() && cc_color_ != Color::Purple) {
                cc_color_ = Color::Purple;
                refcounted_add_suspect(this);
            }
        }
    }

    int ref_count() const noexcept {
        return ref_count_.load(std::memory_order_relaxed);
    }

    // Cycle collector accessors
    Color    cc_color()  const noexcept { return cc_color_; }
    void     cc_set_color(Color c) noexcept { cc_color_ = c; }

    // Only containers can form cycles (strings/ints/etc. can't hold references)
    bool may_have_children() const noexcept {
        Kind k = kind();
        return k == Kind::List || k == Kind::Map || k == Kind::StructInstance
            || k == Kind::Closure || k == Kind::UpvalueCell;
    }

    // Cycle collector traversal: call visitor(child) for each child Value.
    // Implemented in value.cpp via virtual dispatch on object.h types.
    virtual void cc_trace_children(void(*/*visitor*/)(RefCounted*)) const noexcept {}

protected:
    RefCounted() noexcept : ref_count_(1), cc_color_(Color::Black) {}

    // Heap-only: no copy, no move
    RefCounted(const RefCounted&)            = delete;
    RefCounted& operator=(const RefCounted&) = delete;
    RefCounted(RefCounted&&)                 = delete;
    RefCounted& operator=(RefCounted&&)      = delete;

    // Cycle collector needs direct access to ref_count_
    friend void refcounted_add_suspect(RefCounted*) noexcept;
    friend void refcounted_collect_cycles() noexcept;
    friend struct CycleCollector;

private:
    std::atomic<int> ref_count_;
    Color            cc_color_ = Color::Black;
};


// ══════════════════════════════════════════════════════════════════════════════
// BoxedInt — int64 that doesn't fit in the int48 inline range
//
// Created transparently by Value::from_int() when |v| > 2^47-1.
// The caller receives a pointer Value with ref_count=1.
// ══════════════════════════════════════════════════════════════════════════════
class BoxedInt final : public RefCounted {
public:
    explicit BoxedInt(int64_t v) noexcept : value_(v) {}

    Kind     kind()  const noexcept override { return Kind::BoxedInt; }
    int64_t  value() const noexcept          { return value_; }

private:
    const int64_t value_;
};


// ══════════════════════════════════════════════════════════════════════════════
// Value — NaN-boxed 64-bit value (non-owning, trivially copyable)
//
// · Exactly 8 bytes, no vtable, no destructor
// · Safe to copy bit-for-bit (memcpy, registers, stack frames)
// · Does NOT manage reference counts — that is the caller's job
//   (use ValueHandle for automatic RC management)
// ══════════════════════════════════════════════════════════════════════════════
class Value {
public:
    // ── Bit-level constants ──────────────────────────────────────────────────

    // bits62–52 all ones + bit51=1: quiet NaN prefix
    static constexpr uint64_t kQNaN       = 0x7FF8000000000000ULL;
    // bit50: Pollux ownership marker
    static constexpr uint64_t kPolluxBit  = 0x0004000000000000ULL;
    // Base prefix shared by all tagged values (bit63=0)
    static constexpr uint64_t kTagBase    = kQNaN | kPolluxBit; // 0x7FFC000000000000

    // Full mask for the tagged prefix check (includes bit63 to reject neg NaN)
    static constexpr uint64_t kTaggedMask = 0xFFFC000000000000ULL;

    // Type tag bits [49–48]
    static constexpr uint64_t kTypeMask   = 0x0003000000000000ULL;
    static constexpr uint64_t kTagNull    = 0x0000000000000000ULL;
    static constexpr uint64_t kTagBool    = 0x0001000000000000ULL;
    static constexpr uint64_t kTagInt     = 0x0002000000000000ULL;
    static constexpr uint64_t kTagPtr     = 0x0003000000000000ULL;

    // Payload bits [47–0]
    static constexpr uint64_t kPayloadMask = 0x0000FFFFFFFFFFFFULL;

    // int48 inline range
    static constexpr int64_t kInt48Min = -(1LL << 47);          // -140,737,488,355,328
    static constexpr int64_t kInt48Max =  (1LL << 47) - 1;      //  140,737,488,355,327

    // Canonical float NaN (bit50=0 → never tagged, safe to return from arithmetic)
    static constexpr uint64_t kCanonicalNaN = kQNaN;             // 0x7FF8000000000000

    // ── Factory functions ────────────────────────────────────────────────────

    static Value make_null() noexcept {
        return from_bits(kTagBase | kTagNull);
    }

    static Value make_bool(bool b) noexcept {
        return from_bits(kTagBase | kTagBool | (b ? 1ULL : 0ULL));
    }

    // Store int48 inline (no bounds check — caller must ensure range)
    static Value make_int48(int64_t v) noexcept {
        assert(v >= kInt48Min && v <= kInt48Max);
        // Two's complement lower 48 bits
        return from_bits(kTagBase | kTagInt | (static_cast<uint64_t>(v) & kPayloadMask));
    }

    // Smart int constructor: inline if fits, BoxedInt on heap otherwise.
    // Returns a Value with ref_count=1 if boxing occurred.
    static Value make_int(int64_t v) noexcept;   // → value.cpp

    // Canonicalizes NaN (any hardware NaN → kCanonicalNaN, bit50=0)
    static Value make_float(double d) noexcept {
        uint64_t bits;
        std::memcpy(&bits, &d, sizeof(bits));
        // NaN condition: exp=0x7FF and mantissa≠0 → bit51 set (quiet) or unset (signal)
        // We check bit51 (kQNaN mask tests bits62–51, where exponent=0x7FF forces bit51)
        // Simpler: if exponent bits62–52 are all 1 AND mantissa ≠ 0 → NaN
        if ((bits & 0x7FF0000000000000ULL) == 0x7FF0000000000000ULL &&
            (bits & 0x000FFFFFFFFFFFFFULL) != 0) {
            return from_bits(kCanonicalNaN);
        }
        return from_bits(bits);
    }

    // Wrap a heap pointer (must be 8-byte aligned, ≤ 48-bit address)
    static Value make_pointer(RefCounted* p) noexcept {
        assert(p != nullptr);
        auto addr = reinterpret_cast<uintptr_t>(p);
        assert((addr & 0x7ULL) == 0 && "Pointer must be 8-byte aligned");
        assert((addr >> 48) == 0    && "Pointer must fit in 48 bits");
        return from_bits(kTagBase | kTagPtr | (static_cast<uint64_t>(addr) & kPayloadMask));
    }

    // ── Type queries ─────────────────────────────────────────────────────────

    bool is_tagged()  const noexcept {
        // Check bits63–50 == 0x7FFC (bit63=0 guards against negative NaN bleed)
        return (bits_ & kTaggedMask) == kTagBase;
    }

    bool is_float()   const noexcept { return !is_tagged(); }
    bool is_null()    const noexcept { return is_tagged() && type_bits() == kTagNull; }
    bool is_bool()    const noexcept { return is_tagged() && type_bits() == kTagBool; }
    bool is_int()     const noexcept { return is_tagged() && type_bits() == kTagInt;  }
    bool is_pointer() const noexcept { return is_tagged() && type_bits() == kTagPtr;  }

    // Convenience: "integer" = inline int48 OR boxed int64
    bool is_any_int() const noexcept;   // → value.cpp

    // ── Value extraction (asserts on wrong type) ─────────────────────────────

    double as_float() const noexcept {
        assert(is_float());
        double d;
        std::memcpy(&d, &bits_, sizeof(d));
        return d;
    }

    bool as_bool() const noexcept {
        assert(is_bool());
        return (bits_ & kPayloadMask) != 0;
    }

    // Returns sign-extended int48. For boxed int, use as<BoxedInt>()->value().
    int64_t as_int48() const noexcept {
        assert(is_int());
        uint64_t raw = bits_ & kPayloadMask;
        // Sign-extend from bit47
        constexpr uint64_t kSignBit = 1ULL << 47;
        if (raw & kSignBit) {
            return static_cast<int64_t>(raw | ~kPayloadMask);
        }
        return static_cast<int64_t>(raw);
    }

    RefCounted* as_pointer() const noexcept {
        assert(is_pointer());
        return reinterpret_cast<RefCounted*>(
            static_cast<uintptr_t>(bits_ & kPayloadMask));
    }

    // Typed pointer cast (static_cast — no runtime check, use after kind())
    template<typename T>
    T* as() const noexcept {
        return static_cast<T*>(as_pointer());
    }

    // ── Numeric coercion ─────────────────────────────────────────────────────

    // Returns numeric value as double (int48, BoxedInt, float → double)
    double to_float() const noexcept;   // → value.cpp

    // Returns integer value (int48 or BoxedInt only — no float conversion)
    int64_t to_int64() const noexcept;  // → value.cpp

    // ── Pollux semantics ─────────────────────────────────────────────────────

    bool truthy() const noexcept {
        if (is_null())    return false;
        if (is_bool())    return as_bool();
        if (is_int())     return as_int48() != 0;
        if (is_float())   return as_float() != 0.0 && !std::isnan(as_float());
        if (!is_pointer()) return false;
        // Empty string / list / map are falsy (Python semantics)
        return !as_pointer()->is_empty();
    }

    bool operator==(const Value& o) const noexcept;  // → value.cpp
    bool operator!=(const Value& o) const noexcept { return !(*this == o); }

    // ── Comparison (for ordered operations <, >, etc.) ────────────────────────
    // Returns: -1, 0, +1. Undefined for non-comparable types (returns 0 and asserts).
    int compare(const Value& o) const;               // → value.cpp; throws TypeError on incompatible types

    // ── Raw access ───────────────────────────────────────────────────────────

    uint64_t raw_bits() const noexcept { return bits_; }

    static Value from_bits(uint64_t bits) noexcept {
        Value v;
        v.bits_ = bits;
        return v;
    }

    // ── Debug / display ──────────────────────────────────────────────────────

    const char*  type_name()  const noexcept;   // → value.cpp
    std::string  debug_str()  const;            // → value.cpp

private:
    uint64_t bits_;

    uint64_t type_bits() const noexcept {
        return bits_ & kTypeMask;
    }
};

// Compile-time size guarantee
static_assert(sizeof(Value) == 8,
    "Value must be exactly 8 bytes for NaN-boxing to work");
static_assert(std::is_trivially_copyable<Value>::value,
    "Value must be trivially copyable");


// ══════════════════════════════════════════════════════════════════════════════
// ValueHandle — RAII owning reference to a Value
//
// Use wherever a variable "owns" a Value across scope boundaries:
//   · Namespace / environment entries
//   · Struct instance fields
//   · Closure upvalue cells
//
// DON'T use on the hot exec-loop stack — pay RC only at push/pop boundaries
// (the VM's StackFrame manages that manually for performance).
// ══════════════════════════════════════════════════════════════════════════════
class ValueHandle {
public:
    ValueHandle() noexcept : val_(Value::make_null()) {}

    explicit ValueHandle(Value v) noexcept : val_(v) {
        do_retain();
    }

    ~ValueHandle() noexcept { do_release(); }

    // Copy: share ownership (retain new)
    ValueHandle(const ValueHandle& o) noexcept : val_(o.val_) {
        do_retain();
    }
    ValueHandle& operator=(const ValueHandle& o) noexcept {
        if (this != &o) {
            do_release();
            val_ = o.val_;
            do_retain();
        }
        return *this;
    }

    // Move: transfer ownership (no RC change, null out source)
    ValueHandle(ValueHandle&& o) noexcept : val_(o.val_) {
        o.val_ = Value::make_null();
    }
    ValueHandle& operator=(ValueHandle&& o) noexcept {
        if (this != &o) {
            do_release();
            val_ = o.val_;
            o.val_ = Value::make_null();
        }
        return *this;
    }

    // Assign a raw Value (claims ownership of one incoming ref)
    __attribute__((always_inline))
    ValueHandle& operator=(Value v) noexcept {
        if (__builtin_expect(val_.raw_bits() == v.raw_bits(), 0))
            return *this;  // identical value, no-op (catches int==int fast path)
        // Fast path: both non-pointer — no RC needed
        if (__builtin_expect(!val_.is_pointer() && !v.is_pointer(), 1)) {
            val_ = v;
            return *this;
        }
        // Slow path: at least one side is a pointer
        do_release();
        val_ = v;
        do_retain();
        return *this;
    }

    // Primitive (non-pointer) değerler için sıfır-overhead yazma.
    // Mevcut değer pointer ise önce release yap, sonra yaz.
    // Garantili primitive sonuç için: val_ overwrite, retain yok.
    __attribute__((always_inline))
    void set_prim(Value v) noexcept {
        // v is guaranteed non-pointer — no retain needed.
        // Old value may be a pointer — release if so.
        if (__builtin_expect(val_.is_pointer(), 0))
            val_.as_pointer()->release();
        val_ = v;
    }

    // set_prim_fast: zero-overhead primitive write.
    //
    // INVARIANT (enforced in debug, trusted in release):
    //   old value in this register MUST be non-pointer.
    //   Caller guarantees: arithmetic/comparison dest registers never hold heap objects.
    //   Valid uses: ADD/SUB/MUL/DIV/MOD/LT/LTE/GT/GTE/EQ/NEQ/NEG/NOT result registers.
    //   INVALID: any register that may have previously held a string, list, map, or object.
    //
    // v must also be non-pointer (guaranteed by Value::make_int/float/bool/null).
    __attribute__((always_inline))
    void set_prim_fast(Value v) noexcept {
#ifndef NDEBUG
        // Debug: enforce invariant — old value must not be a heap pointer
        assert(!val_.is_pointer() &&
               "set_prim_fast: invariant violated — register held a pointer");
        assert(!v.is_pointer() &&
               "set_prim_fast: v must be primitive (int/float/bool/null)");
#endif
        val_ = v;
    }

    // Implicit conversion back to raw Value (no RC change)
    Value          get()      const noexcept { return val_; }
    operator Value()          const noexcept { return val_; }

    // Forwarded type queries
    bool is_null()    const noexcept { return val_.is_null(); }
    bool is_bool()    const noexcept { return val_.is_bool(); }
    bool is_int()     const noexcept { return val_.is_int(); }
    bool is_float()   const noexcept { return val_.is_float(); }
    bool is_pointer() const noexcept { return val_.is_pointer(); }

    // Reset to null, releasing current ref
    void reset() noexcept {
        do_release();
        val_ = Value::make_null();
    }

private:
    Value val_;

    void do_retain()  noexcept { if (val_.is_pointer()) val_.as_pointer()->retain();  }
    void do_release() noexcept { if (val_.is_pointer()) val_.as_pointer()->release(); }
};
