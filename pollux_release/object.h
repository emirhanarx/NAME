#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// Pollux VM — object.h
//
// Heap-allocated Pollux objects (RefCounted subclasses).
//
// Hierarchy:
//   RefCounted
//     ├── BoxedInt          (value.h — int64 that didn't fit int48)
//     ├── PolluxString      (immutable UTF-8 string)
//     ├── PolluxList        (mutable dynamic array — stub)
//     ├── PolluxMap         (mutable hash map — stub)
//     ├── CodeObject        (code_object.h — compiled function body)
//     ├── Closure           (code_object.h — CodeObject + upvalue cells)
//     ├── StructDef         (struct definition — stub)
//     ├── StructInstance    (struct field values — stub)
//     └── PolluxModule      (module namespace — stub)
//
// Include order: value.h → object.h → code_object.h → vm.h
// ══════════════════════════════════════════════════════════════════════════════
#include "value.h"
#include <string>
#include <string_view>
#include <cstdio>
#include <stdexcept>


// ══════════════════════════════════════════════════════════════════════════════
// PolluxString — immutable UTF-8 string
//
// Design choices:
//   · Immutable after construction — safe to share across threads (spawn)
//   · Caches hash on first access (lazy, atomic write)
//   · Factory function makes_string() returns a Value directly
//
// Memory: std::string storage (SSO kicks in for short strings ≤ 15 bytes).
// TODO: when strings dominate allocation, consider inline-storage variant.
// ══════════════════════════════════════════════════════════════════════════════
class PolluxString final : public RefCounted {
public:
    // ── Construction ──────────────────────────────────────────────────────────

    explicit PolluxString(std::string s) noexcept
        : data_(std::move(s)), hash_(0), hash_valid_(false) {}

    explicit PolluxString(std::string_view sv)
        : data_(sv), hash_(0), hash_valid_(false) {}

    explicit PolluxString(const char* c_str)
        : data_(c_str), hash_(0), hash_valid_(false) {}

    Kind kind() const noexcept override { return Kind::String; }
    bool is_empty() const noexcept override { return data_.empty(); }

    // ── Access ────────────────────────────────────────────────────────────────

    const std::string& str()  const noexcept { return data_; }
    const char*        c_str() const noexcept { return data_.c_str(); }
    std::size_t        size()  const noexcept { return data_.size(); }
    bool               empty() const noexcept { return data_.empty(); }

    // ── Hash (FNV-1a, cached) ─────────────────────────────────────────────────
    //
    // Lazy: computed on first call, stored atomically.
    // 0 is a valid hash result but we use 0 as "uncomputed" sentinel:
    // if fnv1a happens to return 0 we store 1 (tolerate one hash collision).

    uint32_t hash() const noexcept {
        if (hash_valid_.load(std::memory_order_acquire)) {
            return hash_.load(std::memory_order_relaxed);
        }
        uint32_t h = fnv1a(data_.data(), data_.size());
        if (h == 0) h = 1;   // avoid sentinel
        hash_.store(h, std::memory_order_relaxed);
        hash_valid_.store(true, std::memory_order_release);
        return h;
    }

    // ── Comparison ────────────────────────────────────────────────────────────

    bool equals(const PolluxString& o) const noexcept {
        if (this == &o)               return true;
        if (size() != o.size())       return false;
        // Fast hash pre-check (if both computed)
        if (hash_valid_ && o.hash_valid_ && hash() != o.hash()) return false;
        return data_ == o.data_;
    }

    bool equals(std::string_view sv) const noexcept {
        return std::string_view(data_) == sv;
    }

    // RefCounted::value_equals override — called by Value::operator==.
    // Compares string content, not pointer identity.
    bool value_equals(const RefCounted* other) const noexcept override {
        if (other->kind() != Kind::String) return false;
        return equals(*static_cast<const PolluxString*>(other));
    }
    bool string_less_than(const RefCounted* other) const noexcept override {
        if (other->kind() != Kind::String) return false;
        return str() < static_cast<const PolluxString*>(other)->str();
    }

    // ── Concatenation — returns a new PolluxString (caller owns ref) ──────────

    static PolluxString* concat(const PolluxString& a, const PolluxString& b) {
        std::string result;
        result.reserve(a.size() + b.size());
        result.append(a.data_);
        result.append(b.data_);
        return new PolluxString(std::move(result));
    }

    // ── Factory — makes a Value (pointer) with ref_count = 1 ─────────────────

    static Value make(std::string s) {
        return Value::make_pointer(new PolluxString(std::move(s)));
    }
    static Value make(std::string_view sv) {
        return Value::make_pointer(new PolluxString(sv));
    }
    static Value make(const char* c_str) {
        return Value::make_pointer(new PolluxString(c_str));
    }

private:
    std::string               data_;
    mutable std::atomic<uint32_t> hash_;
    mutable std::atomic<bool>     hash_valid_;

    static uint32_t fnv1a(const char* p, std::size_t n) noexcept {
        uint32_t h = 2166136261u;
        for (std::size_t i = 0; i < n; ++i) {
            h ^= static_cast<uint8_t>(p[i]);
            h *= 16777619u;
        }
        return h;
    }
};


// ══════════════════════════════════════════════════════════════════════════════
// Stub classes — forward-declared so the rest of the type system compiles.
// Full implementations come in later phases.
// ══════════════════════════════════════════════════════════════════════════════

// ══════════════════════════════════════════════════════════════════════════════
// PolluxList — mutable dynamic array of Values
//
// Storage: std::vector<ValueHandle> — each element owns its ref.
// Thread safety: NOT thread-safe (same policy as Python list).
//   parallel_for receives separate iterables, so no shared-list mutation.
//
// Iterator state:
//   Iteration is done via PolluxListIterator (a separate heap object).
//   We keep an index cursor there, not here, so the same list can be
//   iterated from multiple frames simultaneously (e.g. nested for loops).
// ══════════════════════════════════════════════════════════════════════════════
class PolluxList final : public RefCounted {
public:
    Kind kind() const noexcept override { return Kind::List; }
    bool is_empty() const noexcept override { return items_.empty(); }
    void cc_trace_children(void(*v)(RefCounted*)) const noexcept override {
        for (const auto& it : items_)
            if (it.get().is_pointer()) v(it.get().as_pointer());
    }

    // ── Construction ──────────────────────────────────────────────────────────

    PolluxList() = default;

    // Reserve space upfront (used by BUILD_LIST — we know the count).
    explicit PolluxList(std::size_t reserve_n) {
        items_.reserve(reserve_n);
    }

    // ── Element access ────────────────────────────────────────────────────────

    std::size_t size() const noexcept { return items_.size(); }
    bool        empty() const noexcept { return items_.empty(); }

    // Raw (non-owning) access — safe to read inside the same frame.
    Value get(std::size_t idx) const {
        if (idx >= items_.size())
            throw std::out_of_range("list index out of range");
        return items_[idx].get();
    }

    void set(std::size_t idx, Value v) {
        if (idx >= items_.size())
            throw std::out_of_range("list index out of range");
        items_[idx] = v;   // ValueHandle retains
    }

    void push_back(Value v) {
        items_.emplace_back(v);   // ValueHandle ctor retains
    }

    Value pop_back() {
        if (items_.empty())
            throw std::underflow_error("pop from empty list");
        Value v = items_.back().get();
        // Release the handle before returning bare Value.
        // Caller must immediately own it (e.g. push onto stack, store in local).
        items_.pop_back();
        return v;
    }

    // ── Factory ───────────────────────────────────────────────────────────────

    static Value make_empty() {
        return Value::make_pointer(new PolluxList());
    }

    static Value make_with_capacity(std::size_t n) {
        return Value::make_pointer(new PolluxList(n));
    }

    // ── Iterator cursor ───────────────────────────────────────────────────────
    // Returned by GET_ITER. Stored on the stack as a heap pointer.
    // The iterator holds a retained ref to the list so it can't be collected
    // while iteration is in progress.

    struct Iterator final : public RefCounted {
        ValueHandle list_val;   // keeps list alive
        std::size_t index;

        explicit Iterator(Value lv) : list_val(lv), index(0) {}
        Kind kind() const noexcept override { return Kind::ListIter; }

        PolluxList* list() const noexcept {
            return list_val.get().as<PolluxList>();
        }

        bool has_next() const noexcept {
            return index < list()->size();
        }

        Value next() {
            return list()->get(index++);
        }
    };

    static Value make_iterator(Value list_val) {
        return Value::make_pointer(new Iterator(list_val));
    }

private:
    std::vector<ValueHandle> items_;
};

// ══════════════════════════════════════════════════════════════════════════════
// PolluxMap — mutable hash map (string key → Value)
//
// Storage: std::unordered_map<std::string, ValueHandle>
//
// Key design: Pollux's compiler always emits string literals as map keys.
//   Storing keys as std::string (not Value) avoids the ownership problem that
//   arises when using non-owning Value as an unordered_map key: a newly
//   created PolluxString passed as a key would have no owner and leak.
//   std::string keys are owned by the map directly — simple and correct.
//
//   Non-string keys (int, bool) are reserved for future work; attempting to
//   use them throws TypeError at the vm level.
//
// Thread safety: NOT thread-safe (same policy as Python dict).
//
// Iterator:
//   Yields key-value pairs as a 2-element PolluxList: [key_str, value].
//   This lets for-loop destructuring work: for pair in map { ... }
//   with pair[0] = key, pair[1] = value.
// ══════════════════════════════════════════════════════════════════════════════
#include <unordered_map>
#include <unordered_set>

// ── RangeIter ─────────────────────────────────────────────────────────────────
class RangeIter final : public RefCounted {
public:
    Kind kind() const noexcept override { return Kind::RangeIter; }
    int64_t cur_, end_, step_;
    bool inclusive_;
    RangeIter(int64_t s, int64_t e, int64_t st, bool inc)
        : cur_(s), end_(e), step_(st), inclusive_(inc) {}
    bool has_next() const noexcept {
        if (step_ > 0) return inclusive_ ? cur_ <= end_ : cur_ < end_;
        if (step_ < 0) return inclusive_ ? cur_ >= end_ : cur_ > end_;
        return false;
    }
    int64_t next() noexcept { int64_t v=cur_; cur_+=step_; return v; }
    static Value make(int64_t s, int64_t e, int64_t st, bool inc) {
        return Value::make_pointer(new RangeIter(s,e,st,inc));
    }
};

class PolluxMap final : public RefCounted {
public:
    Kind kind() const noexcept override { return Kind::Map; }
    bool is_empty() const noexcept override { return entries_.empty(); }
    void cc_trace_children(void(*v)(RefCounted*)) const noexcept override {
        for (const auto& kv : entries_)
            if (kv.second.get().is_pointer()) v(kv.second.get().as_pointer());
    }

    // ── Construction ──────────────────────────────────────────────────────────

    PolluxMap() = default;

    explicit PolluxMap(std::size_t reserve_n) {
        entries_.reserve(reserve_n);
    }

    // ── Element access ────────────────────────────────────────────────────────

    std::size_t size()  const noexcept { return entries_.size(); }
    bool        empty() const noexcept { return entries_.empty(); }

    // get(Value key): key must be a PolluxString.
    // Returns null Value if key not found — does NOT throw.
    Value get(Value key) const {
        return get_by_str(key_str(key));
    }

    // get(std::string_view): avoids allocating a PolluxString for lookup.
    Value get_by_str(std::string_view k) const {
        auto it = entries_.find(std::string(k));
        return it == entries_.end() ? Value::make_null() : it->second.get();
    }

    // set: overwrites if key exists, inserts otherwise.
    void set(Value key, Value val) {
        entries_[key_str(key)] = val;
    }
    void set_by_str(const std::string& k, Value val) {
        entries_[k] = val;   // ValueHandle assignment retains val
    }

    // del: returns true if key existed and was removed.
    bool del(Value key) {
        return entries_.erase(key_str(key)) > 0;
    }

    // has: O(1) existence check.
    bool has(Value key) const {
        return entries_.count(key_str(key)) > 0;
    }

    // ── Read-only entry view (for value_to_string and tests) ──────────────────

    const std::unordered_map<std::string, ValueHandle>& entries() const noexcept {
        return entries_;
    }

    // Iteration helpers — avoid exposing entries_ privately in vm.cpp
    template<typename F> void each_key(F&& f) const {
        for (const auto& [k, v] : entries_) f(k);
    }
    template<typename F> void each_val(F&& f) const {
        for (const auto& [k, v] : entries_) f(v.get());
    }
    template<typename F> void each_pair(F&& f) const {
        for (const auto& [k, v] : entries_) f(k, v.get());
    }
    // del by string key (no Value alloc)
    bool del(const std::string& k) { return entries_.erase(k) > 0; }
    void clear() { entries_.clear(); }

    // ── Factory ───────────────────────────────────────────────────────────────

    static Value make_empty() {
        return Value::make_pointer(new PolluxMap());
    }

    static Value make_with_capacity(std::size_t n) {
        return Value::make_pointer(new PolluxMap(n));
    }

    // ── Iterator ──────────────────────────────────────────────────────────────
    //
    // Each call to next() allocates a 2-element PolluxList: [key, value].
    //   pair[0] = PolluxString of the key
    //   pair[1] = the stored value (retained by the pair list)
    //
    // Iteration order: unordered (hash map order).
    //
    // RC note for the key PolluxString:
    //   PolluxString::make() creates a new object with ref_count=1.
    //   PolluxList::push_back() retains it (+1 → ref=2).
    //   We explicitly release the "creator's ref" (-1 → ref=1) so the list
    //   is the sole owner — consistent with the system-wide ownership contract
    //   where only ValueHandles own refs (Value is always non-owning).

    struct Iterator final : public RefCounted {
        using MapIt = std::unordered_map<std::string, ValueHandle>::const_iterator;
        ValueHandle map_val;   // keeps map alive during iteration
        MapIt       cur;
        MapIt       end_;

        explicit Iterator(Value mv) : map_val(mv) {
            auto* m = map_val.get().as<PolluxMap>();
            cur  = m->entries_.begin();
            end_ = m->entries_.end();
        }

        Kind kind() const noexcept override { return Kind::MapIter; }

        bool has_next() const noexcept { return cur != end_; }

        // Returns the next key as a PolluxString.
        // Python semantics: for k in map → k = key string.
        // Access value with map[k].
        Value next() {
            Value key_val = PolluxString::make(cur->first);
            ++cur;
            return key_val;   // ref=1, caller/stack owns
        }
    };

    static Value make_iterator(Value map_val) {
        return Value::make_pointer(new Iterator(map_val));
    }

    // Extract key string from a Value — throws TypeError for non-string keys.
    // (public — vm.cpp'de KeyError mesajı oluştururken de kullanılıyor)
    static std::string key_str(Value key) {
        if (key.is_pointer() &&
            key.as_pointer()->kind() == RefCounted::Kind::String) {
            return key.as<PolluxString>()->str();
        }
        // Önceden bool/int/float anahtarları sessizce string'e çevriliyordu
        // (ör. {1: "a", true: "b"} → {"1":"a","true":"b"}). Bu, listenin
        // sınır-dışı erişimde exception fırlatmasıyla tutarsızdı ve
        // sürpriz/kayıp anahtar çakışmalarına yol açabiliyordu (ör. `1` ve
        // `"1"` aynı slot'u paylaşırdı). Artık sadece string anahtarlar
        // kabul ediliyor — TODO.md'de belgelenen niyet buydu.
        throw TypeError(
            std::string("map key must be a string, got '") +
            (key.is_null() ? "null" : key.type_name()) + "'");
    }

private:
    std::unordered_map<std::string, ValueHandle> entries_;
};

// ══════════════════════════════════════════════════════════════════════════════
// StructDef — struct type definition (analogous to a class descriptor)
//
// Immutable after construction: fields and field_index are set once.
// Methods are mutable (added after construction, before any instances exist).
//
// Ownership:
//   StructDef is heap-allocated (RefCounted).
//   methods map stores ValueHandles (each owns a ref to a CodeObject).
//   StructInstance holds a ValueHandle to its StructDef, so the def stays
//   alive as long as any instance is alive.
// ══════════════════════════════════════════════════════════════════════════════
#include <vector>

class StructDef final : public RefCounted {
public:
    // ── Identity ──────────────────────────────────────────────────────────────
    std::string              name;         // struct type name (e.g. "Point")
    std::vector<std::string> fields;       // field names in declaration order

    // Fast field-name → slot-index lookup.  Built once in the constructor.
    std::unordered_map<std::string, int> field_index;

    // Method table: method_name → CodeObject* (first param = self).
    std::unordered_map<std::string, ValueHandle> methods;

    // ── Construction ──────────────────────────────────────────────────────────

    StructDef(std::string n, std::vector<std::string> fs)
        : name(std::move(n)), fields(std::move(fs))
    {
        for (int i = 0; i < static_cast<int>(fields.size()); ++i)
            field_index[fields[i]] = i;
    }

    Kind kind() const noexcept override { return Kind::Struct; }

    // ── Queries ───────────────────────────────────────────────────────────────

    int get_field_idx(const std::string& field_name) const noexcept {
        auto it = field_index.find(field_name);
        return it != field_index.end() ? it->second : -1;
    }

    bool has_method(const std::string& method_name) const noexcept {
        return methods.count(method_name) > 0;
    }

    // Returns make_null() if not found — caller decides whether to throw.
    Value get_method(const std::string& method_name) const noexcept {
        auto it = methods.find(method_name);
        return it != methods.end() ? it->second.get() : Value::make_null();
    }

    // ── Mutation (method registration — done before any instances exist) ──────

    void add_method(const std::string& method_name, Value co_val) {
        methods[method_name] = co_val;   // ValueHandle retains co_val
    }

    // ── Factory ───────────────────────────────────────────────────────────────

    static Value make(std::string n, std::vector<std::string> fs) {
        return Value::make_pointer(new StructDef(std::move(n), std::move(fs)));
    }
};


// ══════════════════════════════════════════════════════════════════════════════
// StructInstance — a live struct value (one set of field values)
//
// Layout: fields are stored in a contiguous vector<ValueHandle>, indexed by
// the same slot numbers as StructDef::field_index.  Direct index access is
// O(1); name-based access goes through def()->get_field_idx().
//
// Mutability: Pollux structs are mutable — STORE_ATTR updates fields in place.
//
// Ownership:
//   def_val     : ValueHandle → keeps StructDef alive for the instance's life.
//   fields[i]   : ValueHandle → owns a ref to each field value.
//   The VM value stack holds non-owning Value refs to StructInstances, so RC
//   changes happen only when values land in locals/globals (ValueHandle).
// ══════════════════════════════════════════════════════════════════════════════
class StructInstance final : public RefCounted {
public:
    ValueHandle              def_val;  // owns one ref to the StructDef
    std::vector<ValueHandle> fields;   // fields[slot] — owns refs

    // ── Construction ──────────────────────────────────────────────────────────
    //
    // def_v   : Value holding a StructDef* (ref_count NOT bumped here — the
    //           caller's existing ref is transferred into def_val).
    // args    : field values in declaration order (one per field).
    // n_args  : must equal def()->fields.size() (checked by call_function).

    StructInstance(Value def_v, Value* args, int n_args)
        : def_val(def_v)
        , fields(static_cast<std::size_t>(n_args))
    {
        for (int i = 0; i < n_args; ++i)
            fields[i] = args[i];   // ValueHandle retains each arg
    }

    Kind kind() const noexcept override { return Kind::StructInstance; }
    void cc_trace_children(void(*v)(RefCounted*)) const noexcept override {
        if (def_val.get().is_pointer()) v(def_val.get().as_pointer());
        for (const auto& f : fields)
            if (f.get().is_pointer()) v(f.get().as_pointer());
    }

    // ── Convenience accessors ─────────────────────────────────────────────────

    StructDef* def() const noexcept {
        return def_val.get().as<StructDef>();
    }

    // get_field: returns non-owning Value; throws AttributeError on bad name.
    Value get_field(const std::string& field_name) const;   // → vm.cpp (needs AttributeError)
    void  set_field(const std::string& field_name, Value v); // → vm.cpp

    // Direct slot access (index already validated by def).
    Value get_slot(int idx)          const noexcept { return fields[idx].get(); }
    void  set_slot(int idx, Value v)       noexcept { fields[idx] = v; }

    // ── Factory ───────────────────────────────────────────────────────────────

    static Value make(Value def_v, Value* args, int n_args) {
        return Value::make_pointer(new StructInstance(def_v, args, n_args));
    }
};


// ══════════════════════════════════════════════════════════════════════════════
// PolluxModule — imported module's exported namespace
//
// After a module's CodeObject is executed in an isolated VM, every name that
// was stored in that VM's globals becomes an export.  The caller wraps them
// all in a PolluxModule and caches it.
//
// Access pattern:
//   import mymath       → PolluxModule* in globals["mymath"]
//   mymath.PI           → LOAD_ATTR "PI"  → get("PI")
//   mymath.square(x)    → CALL_METHOD "square" n=1
//   from mymath import square  → get("square") directly into globals
//
// Ownership: exports map holds ValueHandles (owns refs to all export values).
// ══════════════════════════════════════════════════════════════════════════════
class PolluxModule final : public RefCounted {
public:
    std::string mod_name;  // e.g. "mymath"

    explicit PolluxModule(std::string name) : mod_name(std::move(name)) {}

    Kind kind() const noexcept override { return Kind::Module; }

    // ── Exports ───────────────────────────────────────────────────────────────

    void set_export(const std::string& name, Value v) {
        exports_[name] = v;   // ValueHandle retains
    }

    // Returns make_null() if not found — caller throws AttributeError if needed.
    Value get_export(const std::string& name) const noexcept {
        auto it = exports_.find(name);
        return it != exports_.end() ? it->second.get() : Value::make_null();
    }

    bool has_export(const std::string& name) const noexcept {
        return exports_.count(name) > 0;
    }

    const std::unordered_map<std::string, ValueHandle>& exports() const noexcept {
        return exports_;
    }

    // ── Factory ───────────────────────────────────────────────────────────────

    static Value make(std::string name) {
        return Value::make_pointer(new PolluxModule(std::move(name)));
    }

private:
    std::unordered_map<std::string, ValueHandle> exports_;
};


// ══════════════════════════════════════════════════════════════════════════════
// ImportDesc — compile-time import descriptor, stored in constants[]
//
// When the Python compiler sees `import math` or `from math import sqrt` it
// emits LOAD_CONST with a tuple constant.  The C++ deserializer detects these
// tuples and creates an ImportDesc instead of a PolluxList.
//
// At runtime, LOAD_CONST checks for ImportDesc and dispatches to VM::import_module.
//
// kind == 'import':       module_name="math", symbol=""   → push whole module
// kind == 'from_import':  module_name="math", symbol="sqrt" → push one export
// ══════════════════════════════════════════════════════════════════════════════
class ImportDesc final : public RefCounted {
public:
    bool        is_from;      // false = `import X`, true = `from X import Y`
    std::string module_name;  // "math"
    std::string symbol;       // "" (import) or "sqrt" (from_import)
    std::string alias;        // optional alias from `import math as m`

    ImportDesc(bool from, std::string mod, std::string sym, std::string al = "")
        : is_from(from)
        , module_name(std::move(mod))
        , symbol(std::move(sym))
        , alias(std::move(al))
    {}

    Kind kind() const noexcept override { return Kind::ImportDesc; }

    static Value make(bool from, std::string mod,
                      std::string sym = "", std::string al = "") {
        return Value::make_pointer(
            new ImportDesc(from, std::move(mod), std::move(sym), std::move(al)));
    }
};



// ══════════════════════════════════════════════════════════════════════════════
// NativeFn — built-in C++ function callable from Pollux
//
// Wraps a std::function<Value(Value*, int)>.
// ══════════════════════════════════════════════════════════════════════════════
#include <functional>
#include <sstream>

class NativeFn final : public RefCounted {
public:
    // Three calling modes — no virtual dispatch, no heap per-call:
    using RawFn   = Value(*)(Value*, int);          // capture-free stdlib
    using BoundFn = Value(*)(Value, Value*, int);   // bound method (obj captured as Value)
    using Fn      = std::function<Value(Value*, int)>; // legacy fallback

    std::string name;

    enum class Mode : uint8_t { Raw, Bound } mode_;
    union {
        RawFn   raw_fn_;
        BoundFn bound_fn_;
    };
    Value cap_;  // captured receiver for Bound mode (retained)

    // Raw constructor
    NativeFn(std::string nm, RawFn f)
        : name(std::move(nm)), mode_(Mode::Raw), raw_fn_(f), cap_(Value::make_null()) {}

    // Bound constructor
    NativeFn(std::string nm, BoundFn f, Value cap)
        : name(std::move(nm)), mode_(Mode::Bound), bound_fn_(f), cap_(cap) {
        if (cap_.is_pointer()) cap_.as_pointer()->retain();
    }

    ~NativeFn() noexcept {
        if (mode_ == Mode::Bound && cap_.is_pointer()) cap_.as_pointer()->release();
    }

    Kind kind() const noexcept override { return Kind::NativeFn; }

    __attribute__((always_inline))
    Value call(Value* args, int n) const {
        if (__builtin_expect(mode_ == Mode::Raw, 1)) return raw_fn_(args, n);
        return bound_fn_(cap_, args, n);
    }

    // Factory: capture-free (stdlib)
    static Value make(std::string nm, RawFn f) {
        return Value::make_pointer(new NativeFn(std::move(nm), f));
    }

    // Factory: bound method (LOAD_ATTR)
    static Value make_bound(std::string nm, BoundFn f, Value cap) {
        return Value::make_pointer(new NativeFn(std::move(nm), f, cap));
    }
};

// ══════════════════════════════════════════════════════════════════════════════
// PolluxException — first-class exception object (RAISE / SETUP_EXCEPT)
//
// Pollux exceptions are heap-allocated Values like any other object.
// They are created by the RAISE opcode (or directly by the VM for built-in
// errors) and caught by SETUP_EXCEPT / POP_EXCEPT.
//
// Fields:
//   type_name : string  — exception class name ("TypeError", "ValueError", …)
//   message   : string  — human-readable description
//   traceback : vector<string>  — one entry per unwound frame ("fn @ line N")
//                                 appended during stack unwind
//
// Ownership: fully ref-counted like every other heap object.
// ══════════════════════════════════════════════════════════════════════════════
class PolluxException final : public RefCounted {
public:
    std::string              exc_type;   // e.g. "TypeError", "MyError"
    std::string              message;
    std::vector<std::string> traceback;  // filled during unwind

    PolluxException(std::string t, std::string m)
        : exc_type(std::move(t)), message(std::move(m)) {}

    Kind kind() const noexcept override { return Kind::Exception; }

    // Append a traceback entry during stack unwind.
    // Called with fn name and line number from each frame as the exception bubbles up.
    void add_frame(const std::string& fn_name, int line) {
        std::string entry = "  fn ";
        std::string name = fn_name.empty() ? "<module>" : fn_name;
        // Pad to 20 chars for alignment
        if (name.size() < 20) name.resize(20, ' ');
        entry += name;
        if (line > 0) {
            entry += "  (line " + std::to_string(line) + ")";
        }
        traceback.push_back(std::move(entry));
    }

    // Factory — returns a Value (pointer) with ref_count = 1.
    static Value make(std::string type_str, std::string msg) {
        return Value::make_pointer(
            new PolluxException(std::move(type_str), std::move(msg)));
    }

    // Format for stderr output.
    // Produces:
    //   Traceback (son çağrı en altta):
    //     fn main                 (satır 15)
    //     fn hesapla              (satır 12)
    //   TypeError: mesaj
    std::string format() const {
        std::string out;
        if (!traceback.empty()) {
            out += "Traceback (most recent call last):\n";
            // traceback is built innermost-first during unwind; reverse for display.
            for (auto it = traceback.rbegin(); it != traceback.rend(); ++it)
                out += *it + "\n";
        }
        out += exc_type + ": " + message;
        return out;
    }
};


// ══════════════════════════════════════════════════════════════════════════════
// Helper: pretty-print a Value (used by PRINT opcode and debug_str)
// Delegates to PolluxString for strings, Value::debug_str for everything else.
// ══════════════════════════════════════════════════════════════════════════════
// Forward declaration for recursive helper
static std::string value_to_string_impl(Value v, int depth, std::unordered_set<const void*>& visited);

inline std::string value_to_string(Value v) {
    std::unordered_set<const void*> visited;
    return value_to_string_impl(v, 0, visited);
}

static std::string value_to_string_impl(Value v, int depth, std::unordered_set<const void*>& visited) {
    if (depth > 64) return "...";
    if (!v.is_pointer()) return v.debug_str();

    auto* p = v.as_pointer();

    // Cycle detection for container types
    if (p->kind() == RefCounted::Kind::List ||
        p->kind() == RefCounted::Kind::Map  ||
        p->kind() == RefCounted::Kind::StructInstance) {
        if (!visited.insert(p).second) return "[...]";  // already visited
    }

    switch (p->kind()) {

        case RefCounted::Kind::String:
            return v.as<PolluxString>()->str();

        case RefCounted::Kind::List: {
            auto* lst = v.as<PolluxList>();
            std::string out = "[";
            for (std::size_t i = 0; i < lst->size(); ++i) {
                if (i > 0) out += ", ";
                out += value_to_string_impl(lst->get(i), depth + 1, visited);
            }
            out += "]";
            visited.erase(p);
            return out;
        }

        case RefCounted::Kind::Map: {
            auto* map = v.as<PolluxMap>();
            std::string out = "{";
            bool first = true;
            for (const auto& [k, vh] : map->entries()) {
                if (!first) out += ", ";
                out += '"';
                out += k;
                out += "\": ";
                out += value_to_string_impl(vh.get(), depth + 1, visited);
                first = false;
            }
            out += "}";
            visited.erase(p);
            return out;
        }

        case RefCounted::Kind::Struct: {
            auto* sdef = v.as<StructDef>();
            std::string out = "struct ";
            out += sdef->name;
            out += " { ";
            for (std::size_t i = 0; i < sdef->fields.size(); ++i) {
                if (i > 0) out += ", ";
                out += sdef->fields[i];
            }
            out += " }";
            return out;
        }

        case RefCounted::Kind::StructInstance: {
            auto* inst = v.as<StructInstance>();
            std::string out = inst->def()->name;
            out += "(";
            for (std::size_t i = 0; i < inst->fields.size(); ++i) {
                if (i > 0) out += ", ";
                out += inst->def()->fields[i];
                out += "=";
                out += value_to_string_impl(inst->fields[i].get(), depth + 1, visited);
            }
            out += ")";
            visited.erase(p);
            return out;
        }

        case RefCounted::Kind::Exception: {
            auto* exc = v.as<PolluxException>();
            return exc->format();
        }

        case RefCounted::Kind::Module: {
            auto* mod = v.as<PolluxModule>();
            std::string out = "<module '";
            out += mod->mod_name;
            out += "'>";
            return out;
        }

        case RefCounted::Kind::ImportDesc: {
            auto* id = v.as<ImportDesc>();
            std::string out = id->is_from
                ? "from_import(" + id->module_name + ", " + id->symbol + ")"
                : "import(" + id->module_name + ")";
            return out;
        }

        default:
            return v.debug_str();
    }
}
