#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// Pollux VM — code_object.h
//
// Instruction encoding and CodeObject (compiled function body).
//
// ── Instruction format ───────────────────────────────────────────────────────
//
//   struct Instruction { Op op; int32_t arg; uint16_t line; }
//
//   arg semantics depend on op:
//     LOAD_CONST n   → constants[n]
//     LOAD_FAST  n   → locals[n]
//     STORE_FAST n   → locals[n] (mutability flag checked at compile time)
//     LOAD_NAME  n   → string_pool[n]  (name lookup in env chain)
//     STORE_NAME n   → string_pool[n]
//     LOAD_ATTR  n   → string_pool[n]
//     STORE_ATTR n   → string_pool[n]
//     CALL       n   → n positional args on stack
//     BUILD_LIST n   → pop n items
//     FORMAT_STR n   → pop n string parts
//     JUMP       n   → absolute IP
//     JUMP_IF_*  n   → absolute IP
//     FOR_ITER   n   → jump to n when exhausted
//     SETUP_EXCEPT n → catch-block IP
//     MAKE_FN    n   → constants[n] is a CodeObject*
//     all others     → arg = -1 (unused)
//
//   String arguments (LOAD_NAME, LOAD_ATTR, …) are stored as indices into
//   CodeObject::string_pool — avoids repeated std::string copies in hot loop.
//
// ── Bytecode vector vs struct vector ─────────────────────────────────────────
//
//   We use vector<Instruction> (structured) now for clarity.
//   A future "pack" pass can flatten to uint8_t* if profiling warrants it.
//   Both representations are cache-line friendly for typical functions
//   (< 256 instructions — fits easily in L1).
//
// ══════════════════════════════════════════════════════════════════════════════
#include "value.h"
#include "opcode.h"
#include "rop.h"
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>
#include <cstdint>


// ── Instruction ───────────────────────────────────────────────────────────────

struct Instruction {
    Op       op;
    int32_t  arg;   // -1 = no arg
    uint16_t line;  // source line (for error messages)

    Instruction(Op o, int32_t a = -1, uint16_t ln = 0) noexcept
        : op(o), arg(a), line(ln) {}
};


// ── CodeObject ────────────────────────────────────────────────────────────────
//
// Represents one compiled function (or the top-level module body).
// Heap-allocated and ref-counted — stored in constants[] of the parent
// CodeObject or in Closure objects.
//
// Ownership rules:
//   · constants[]: ValueHandles — own their refs
//   · string_pool: plain strings (no RC)

class CodeObject final : public RefCounted {
public:
    // ── Identity ──────────────────────────────────────────────────────────────
    std::string  name;         // "<module>", "my_fn", "lambda@line42", …
    bool         is_module;    // top-level module body?

    // ── VM mode flag ──────────────────────────────────────────────────────────
    // Always true for v5.4+ — register VM only
    bool         is_register_vm    = false;  // must be set true before exec()
    bool         has_pointer_regs  = false;  // if true, frame cleanup scans for pointers

    // ── Parameters / locals ───────────────────────────────────────────────────
    std::vector<std::string> params;    // parameter names (in order)
    int                      n_locals;  // total local slots (params + let/mut)
    std::vector<std::string> varnames;  // varnames[slot] = name (for debug)
    std::unordered_map<std::string, int> slot_map; // name → slot index

    // ── Closures ──────────────────────────────────────────────────────────────
    std::vector<std::string> freevars;  // captured variable names (upvalues)

    // ── Constant pool ─────────────────────────────────────────────────────────
    // LOAD_CONST n pushes constants[n].
    // Scalars (null, bool, int, float) stored directly as Values.
    // Nested CodeObjects stored as pointer Values (ref_count owned here).
    std::vector<ValueHandle> constants;

    // ── String pool ───────────────────────────────────────────────────────────
    // All name-strings (variable names, attr names) are deduplicated here.
    std::vector<std::string>             string_pool;
    std::unordered_map<std::string, int> string_pool_idx;

    // ── Instructions (register VM) ────────────────────────────────────────────
    // Kullanılır iff is_register_vm == true.
    // Her eleman 32-bit packed instruction (bkz. rop.h).
    // rlines[i] = instruction i'nin kaynak satır numarası.
    std::vector<uint32_t> rinstructions;
    std::vector<uint16_t> rlines;

    // ── Inline cache (CALL site) ──────────────────────────────────────────────
    // Her CALL instruction için monomorphic inline cache.
    // call_ic_[i]  : son başarılı çağrının callee ptr'ı (RefCounted*).
    // call_ico_[i] : ilgili CodeObject* (Closure ise .code(), Function ise kendisi).
    // call_icl_[i] : Closure* veya nullptr.
    // IC hit: callee.as_pointer() == call_ic_[i] → kind() YOK, doğrudan call_ico_[i].
    mutable std::vector<RefCounted*>  call_ic_;
    mutable std::vector<void*>        call_ico_ext_; // unused (was call_ico_)
    mutable std::vector<int16_t>      call_ic_nparams_; // cached n_params
    mutable std::vector<int16_t>      call_ic_nregs_;   // cached n_regs
    mutable std::vector<int32_t>      global_ic_;  // LOAD_GLOBAL IC: ip→global_vec_ index
    mutable std::vector<CodeObject*>  call_ico_;
    mutable std::vector<void*>         call_icl_;  // Closure* — void* (forward decl için)

    // ── n_regs: Register VM'de kullanılan toplam register sayısı ─────────────
    // n_locals <= n_regs <= 256
    // Compiler bu değeri hesaplar: n_locals + max_temps
    int n_regs = 0;

    // ── Constructor ───────────────────────────────────────────────────────────
    explicit CodeObject(std::string nm, bool module = false)
        : name(std::move(nm)), is_module(module), n_locals(0) {}

    Kind kind() const noexcept override { return Kind::Function; }
    void cc_trace_children(void(*v)(RefCounted*)) const noexcept override {
        for (const auto& c : constants)
            if (c.get().is_pointer()) v(c.get().as_pointer());
    }

    // ── Helpers ───────────────────────────────────────────────────────────────

    // Add a constant, return its index (deduplication for scalars only).
    int add_const(Value v) {
        constants.emplace_back(v);
        return static_cast<int>(constants.size()) - 1;
    }

    // Intern a name string, return its string_pool index.
    int intern(const std::string& name_str) {
        auto it = string_pool_idx.find(name_str);
        if (it != string_pool_idx.end()) return it->second;
        int idx = static_cast<int>(string_pool.size());
        string_pool.push_back(name_str);
        string_pool_idx[name_str] = idx;
        return idx;
    }

    // Emit an instruction.

    // Allocate a local slot for a named variable.
    int alloc_local(const std::string& var_name) {
        int slot = n_locals++;
        if (static_cast<int>(varnames.size()) <= slot) {
            varnames.resize(slot + 1);
        }
        varnames[slot] = var_name;
        slot_map[var_name] = slot;
        return slot;
    }

    int get_slot(const std::string& var_name) const {
        auto it = slot_map.find(var_name);
        return (it != slot_map.end()) ? it->second : -1;
    }

    // Simple disassembly dump (for debug / test output)
    void disassemble(int indent = 0) const;
};


// ── UpvalueCell ───────────────────────────────────────────────────────────────
//
// Paylaşımlı mutable upvalue için heap hücresi.
// Aynı scope'daki tüm closure'lar bir değişkeni capture ediyorsa,
// hepsi aynı UpvalueCell'e pointer tutar.
// Bu sayede inc() ve get() aynı 'n' değişkenini paylaşır.
//
//   counter frame:  n_cell = UpvalueCell{ value = 10 }
//   inc closure:    upvalues[0] = ValueHandle → n_cell
//   get closure:    upvalues[0] = ValueHandle → n_cell  (aynı hücre!)
//
//   inc() runs:  n_cell->value = 11
//   get() reads: n_cell->value = 11  ✓

class UpvalueCell final : public RefCounted {
public:
    ValueHandle value;

    explicit UpvalueCell(Value v) : value(v) {}

    Kind kind() const noexcept override { return Kind::UpvalueCell; }
    void cc_trace_children(void(*v)(RefCounted*)) const noexcept override {
        if (value.is_pointer()) v(value.get().as_pointer());
    }

    static Value make(Value v) {
        return Value::make_pointer(new UpvalueCell(v));
    }
};

// ── Closure ──────────────────────────────────────────────────────────────────
//
// A CodeObject bound to a set of captured upvalue cells.
// Each upvalue is a ValueHandle (owning ref to a heap Value).
//
// TODO Faz 2: shared mutable cells (for `mut` upvalues — but Pollux blocks
// mutable capture, so initially all upvalues are immutable copies).

class Closure final : public RefCounted {
public:
    ValueHandle           code_val;    // must be CodeObject pointer
    std::vector<ValueHandle> upvalues; // one per freevar

    explicit Closure(Value code_v) : code_val(code_v) {}

    Kind kind() const noexcept override { return Kind::Closure; }
    void cc_trace_children(void(*v)(RefCounted*)) const noexcept override {
        for (const auto& uv : upvalues)
            if (uv.get().is_pointer()) v(uv.get().as_pointer());
    }

    CodeObject* code() const noexcept {
        return code_val.get().as<CodeObject>();
    }
};
