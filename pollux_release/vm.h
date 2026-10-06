#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// Pollux VM — vm.h
// ══════════════════════════════════════════════════════════════════════════════
#include "code_object.h"
#include "value.h"
#include "deserializer.h"
#include <fstream>
#include <filesystem>
#include <string>
#include <vector>
#include <unordered_map>
#include <stdexcept>
#include <cstdio>


// ── Runtime exceptions ────────────────────────────────────────────────────────

// PolluxError types defined in value.h

// ── PolluxRaise — carries a Pollux-level exception Value through the C++ stack
//
// Thrown by the RAISE opcode.  Each exec_frame() catches it, checks
// except_handlers, and either handles it (jumps to catch block) or appends
// its own frame to the traceback and rethrows.
struct PolluxRaise {
    Value exc;           // PolluxException* (ref_count managed by this struct)

    explicit PolluxRaise(Value v) : exc(v) {
        // Manually retain: PolluxRaise is a C++ exception, not a ValueHandle.
        // We release in the destructor.
        if (exc.is_pointer()) exc.as_pointer()->retain();
    }
    PolluxRaise(const PolluxRaise& o) : exc(o.exc) {
        if (exc.is_pointer()) exc.as_pointer()->retain();
    }
    ~PolluxRaise() {
        if (exc.is_pointer()) exc.as_pointer()->release();
    }
    PolluxRaise& operator=(const PolluxRaise&) = delete;
};


// ── ExceptHandler ────────────────────────────────────────────────────────────
//
// One entry pushed by SETUP_EXCEPT; popped by POP_EXCEPT or consumed by RAISE.
//
// catch_ip    : instruction index to jump to when exception is caught
// stack_depth : value_stack_ depth at the time of SETUP_EXCEPT
//               (RAISE truncates the stack back to this depth before jumping)

struct ExceptHandler {
    int catch_ip;
    int stack_depth;
};


// ── CallFrame ─────────────────────────────────────────────────────────────────
//
// One activation record on the call stack.
//
// closure:
//   nullptr  → plain CodeObject call (no upvalues)
//   non-null → this frame was entered via a Closure; upvalues live in closure->upvalues.
//              The Closure is NOT owned here — it's owned by the caller's locals
//              (ValueHandle) for the duration of the call.
//
// locals:
//   ValueHandles[0..n_params-1]  = arguments (set by call_function before exec)
//   ValueHandles[n_params..]     = additional let/mut locals (set by STORE_FAST)
//
// Ownership contract on the value stack:
//   Values on value_stack_ are NON-OWNING borrows.
//   RC changes happen only when Values land in locals/globals (ValueHandle).

struct CallFrame {
    CodeObject*              code;
    Closure*                 closure;        // nullptr = plain fn
    int                      ip;             // next instruction index
    int                      locals_base;    // offset into VM::locals_stack_ (stack VM)
    int                      reg_base;       // offset into VM::regs_  (register VM)
    int                      stack_base;     // value_stack_ depth at frame entry (stack VM)
    std::string_view         fn_name;        // for tracebacks (borrows from CodeObject::name)

    // ExceptHandler: vector yerine fixed array — heap allocation yok.
    // 8 iç içe try bloğu yeterli; aşılırsa dinamik fallback.
    static constexpr int HANDLER_INLINE = 8;
    std::array<ExceptHandler, HANDLER_INLINE> handlers_arr;
    std::vector<ExceptHandler>                handlers_overflow;  // nadiren kullanılır
    int                                       handlers_size = 0;
    std::size_t                               tail_iter_count_ = 0;  // SELF_TAIL_CALL counter

    // Uyum arayüzü: eski kod except_handlers kullanıyordu
    bool handlers_empty() const noexcept { return handlers_size == 0; }

    void push_handler(ExceptHandler h) {
        if (handlers_size < HANDLER_INLINE) {
            handlers_arr[static_cast<std::size_t>(handlers_size++)] = h;
        } else {
            handlers_overflow.push_back(h);
            ++handlers_size;
        }
    }

    ExceptHandler pop_handler() {
        --handlers_size;
        if (handlers_size >= HANDLER_INLINE) {
            ExceptHandler h = handlers_overflow.back();
            handlers_overflow.pop_back();
            return h;
        }
        return handlers_arr[static_cast<std::size_t>(handlers_size)];
    }

    CallFrame(CodeObject* co, Closure* cl, int l_base, int s_base, std::string_view name)
        : code(co)
        , closure(cl)
        , ip(0)
        , locals_base(l_base)
        , reg_base(0)        // set by setup_call in register VM
        , stack_base(s_base)
        , fn_name(name)
        , handlers_arr{}
        , handlers_size(0)
    {}
};


// ── VM ────────────────────────────────────────────────────────────────────────

class VM {
public:
    VM();
    ~VM();

    // Execute a top-level CodeObject (module body).
    // Throws PolluxRaise if an unhandled Pollux exception escapes.
    Value exec(CodeObject* code);
    Value exec_retain(CodeObject* code);  // retained — caller must release

    // Add a directory to the module search path (prepended — highest priority).
    void add_search_path(const std::string& dir) {
        search_paths_.insert(search_paths_.begin(), dir);
    }

    // Configurable recursion depth limit.
    // Default: 10000.  Set to 0 to disable (not recommended).
    void set_recursion_limit(std::size_t limit) noexcept { recursion_limit_ = limit; }
    std::size_t get_recursion_limit() const noexcept { return recursion_limit_; }

    // Max iterations for tail-call-optimized loops (SELF_TAIL_CALL).
    // Default: 1 billion.  Set to 0 to disable.
    void set_tail_call_limit(std::size_t limit) noexcept { tail_call_iter_limit_ = limit; }
    void set_trace(bool v)  noexcept { trace_exec_ = v; }
    void set_debug(bool v)  noexcept { debug_mode_ = v; }
    bool trace_exec() const noexcept { return trace_exec_; }
    bool debug_mode() const noexcept { return debug_mode_; }
    std::size_t instr_count() const noexcept { return instr_count_; }
    std::size_t get_tail_call_limit() const noexcept { return tail_call_iter_limit_; }

    // Read a variable by name — checks globals AND module-level register slots.
    // With OPT-1, module locals are stored in registers (call_stack_[0]), not globals_.
    Value get_global(const std::string& name) const {
        // First check globals_ (functions, imports, etc.)
        Value gv = get_global_by_name(name);
        if (!gv.is_null()) return gv;
        // OPT-1: check register snapshot (populated by exec() before frame cleanup)
        {
            auto rit = reg_snapshot_.find(name);
            if (rit != reg_snapshot_.end()) return rit->second.get();
        }
        return Value::make_null();
    }

    // Load a module by name and return a PolluxModule Value.
    // Cached: subsequent calls return the same object.
    // Throws PolluxError (ImportError) if module not found.
    Value import_module(const std::string& module_name);

    // Like exec(), but catches unhandled PolluxRaise and returns the
    // exception Value instead of rethrowing.  Useful for tests.
    Value exec_catch(CodeObject* code);

    // ── Register VM entry point ───────────────────────────────────────────────
    // Faz 5: is_register_vm == true olan CodeObject'leri çalıştırır.
    // Faz A'da sadece iskelet — assert(false) ile patlıyor.
    // Faz B'den itibaren gerçek implementasyon.
    Value exec_register(CodeObject* code);

    // ── Built-in stdlib modules ───────────────────────────────────────────────
    // Called from constructor. Registers math, io, random into module_cache_.
    // After this, `import math` etc. hit the cache immediately — no .pxc needed.
    void register_builtins();

    // ── Error formatting ──────────────────────────────────────────────────────

    // Provide the source .px file for display in error messages.
    // Called from pollux_vm_main before exec().  Reads lines into memory;
    // silently does nothing if the file is not found (e.g. eval / test).
    void set_source_file(const std::string& px_path);

    // Build a formatted error message for an unhandled C++ runtime exception.
    // Uses current_line_, call_stack_, and source_lines_ to produce:
    //
    //   TypeError: '+' operatörü 'int' ve 'bool' için geçerli değil
    //     --> test.px:12  fn hesapla
    //      |
    //   12 |   let x = 5 + true
    //      | ~~~~~~~~~~~~~~~~~~~
    //
    //   Traceback:
    //     fn hesapla  (test.px:12)
    //     fn main     (test.px:15)
    //
    std::string format_error(const std::string& exc_type,
                              const std::string& msg) const;

    // Accessor for vm_main.cpp
    int         current_line()        const noexcept { return current_line_; }
    std::string_view current_fn()          const noexcept { return current_fn_; }
    std::string source_file()         const noexcept { return source_file_; }

    // Test accessor (for get_global fallback)
    const std::unordered_map<std::string, int>& globals_index() const {
        return globals_idx_;
    }

private:
    // ── State ─────────────────────────────────────────────────────────────────
    std::vector<CallFrame>   call_stack_;
    std::size_t              recursion_limit_      = 2000;   // C++ stack safe limit (~2K frames)
    // Snapshot of module register slots after exec() (OPT-1 compat for get_global)
    std::unordered_map<std::string, ValueHandle> reg_snapshot_;
    std::size_t              tail_call_iter_limit_ = 1000000ULL;     // 1M tail-call iteration limit
    std::size_t              tail_call_iter_       = 0;               // global counter for TAIL_CALL
    std::size_t              alloc_count_          = 0;               // allocation counter for GC trigger
    bool                     trace_exec_           = false;           // --trace: print every instruction
    bool                     debug_mode_           = false;           // --debug: verbose errors
    std::size_t              instr_count_          = 0;               // --debug: toplam çalıştırılan instruction
    static constexpr std::size_t kGcInterval       = 10000;           // run GC every 10K allocs

    // Register VM: tek ValueHandle array — RC otomatik, tek cache satırı
    // Register pool: heap-allocated fixed array.
    // Avoids vector bounds checks/resize; heap allocation prevents stack overflow.
    static constexpr int kRegPoolSize = 65536;  // 65536 × 16 bytes = 1MB
    ValueHandle*         regs_pool_ = nullptr;  // allocated in constructor
    int                  regs_top_  = 0;

    int  regs_size()  const noexcept { return regs_top_; }
    void regs_resize(int n) noexcept {
        if (n < regs_top_) {
            for (int i = n; i < regs_top_; ++i)
                if (__builtin_expect(regs_pool_[i].is_pointer(), 0))
                    regs_pool_[i].reset();
            regs_top_ = n;
        } else {
            // Guard against pool overflow — should never happen with sane recursion limit
            if (__builtin_expect(n > kRegPoolSize, 0)) n = kRegPoolSize;
            regs_top_ = n;
        }
    }

    // Global variable storage — indexed for O(1) LOAD_GLOBAL/STORE_GLOBAL.
    // globals_idx_: name → integer index (built at compile-time via G() in rcompiler)
    // globals_vec_: index → value (vector, direct access by index)
    std::unordered_map<std::string, int>       globals_idx_;   // name → idx
    std::vector<ValueHandle>                   globals_vec_;   // idx → value

    // Compat shim: get/set by name (for builtins, imports, get_global API)
    template<typename F>
    void for_each_global(F&& cb) const {
        for (const auto& [name, idx] : globals_idx_)
            cb(name, globals_vec_[static_cast<std::size_t>(idx)].get());
    }
    void set_global_by_name(const std::string& name, Value v) {
        auto it = globals_idx_.find(name);
        if (it == globals_idx_.end()) {
            int idx = static_cast<int>(globals_vec_.size());
            globals_idx_[name] = idx;
            globals_vec_.emplace_back(v);
        } else {
            globals_vec_[static_cast<std::size_t>(it->second)] = v;
        }
    }
    int global_idx(const std::string& name) {
        auto it = globals_idx_.find(name);
        if (it != globals_idx_.end()) return it->second;
        int idx = static_cast<int>(globals_vec_.size());
        globals_idx_[name] = idx;
        globals_vec_.emplace_back(Value::make_null());
        return idx;
    }
    Value get_global_by_name(const std::string& name) const {
        auto it = globals_idx_.find(name);
        if (it == globals_idx_.end()) return Value::make_null();
        return globals_vec_[static_cast<std::size_t>(it->second)].get();
    }

    // ── Error location tracking ───────────────────────────────────────────────
    int              current_line_ = 0;
    std::string_view current_fn_;   // borrows from CallFrame::fn_name (which borrows from CodeObject::name)

    // ── Source display ────────────────────────────────────────────────────────
    std::string              source_file_;
    std::vector<std::string> source_lines_;

    // ── Module system ─────────────────────────────────────────────────────────
    std::unordered_map<std::string, ValueHandle> module_cache_;
    // Lazy stdlib: module name → builder function (called on first import)
    std::unordered_map<std::string, Value(*)()>  lazy_modules_;
    std::vector<std::string> search_paths_;

    // ── Dispatch ──────────────────────────────────────────────────────────────
    // Single iterative dispatch loop.  target_depth = call_stack_ size to stop at.

    // Prepare a call: validate callee, set up locals, push CallFrame.
    // Returns true  → new frame pushed, caller should `continue` the run loop.
    // Returns false → result already pushed (StructInstance construction).

    Value resolve_import(const ImportDesc* id);

    // ── Arithmetic helpers ────────────────────────────────────────────────────
    Value arith_add(Value a, Value b);
    Value arith_sub(Value a, Value b);
    Value arith_mul(Value a, Value b);
    Value arith_div(Value a, Value b);
    Value arith_mod(Value a, Value b);

    // ── Closure capture helpers ───────────────────────────────────────────────

    // ── Error helpers ─────────────────────────────────────────────────────────
    [[noreturn]] void type_error(const char* op,
                                  const char* got_a, const char* got_b = nullptr);
    std::string traceback() const;

    // Herhangi bir frame'de aktif SETUP_EXCEPT handler var mı?
    bool has_active_handler() const noexcept {
        for (const auto& f : call_stack_)
            if (!f.handlers_empty()) return true;
        return false;
    }
};
