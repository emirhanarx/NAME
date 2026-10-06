#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// Pollux VM — opcode.h
//
// Canonical op enum — mirrors Python bytecode.py::Op exactly.
// Values are wire-stable: the .pxc serializer encodes ops as uint8_t.
// Never renumber existing ops; add only at the end.
// ══════════════════════════════════════════════════════════════════════════════
#include <cstdint>

enum class Op : uint8_t {
    // ── Variable access ───────────────────────────────────────────────────────
    LOAD_FAST    =  1,   // arg: int  — local slot index
    STORE_FAST   =  2,   // arg: int  — local slot index
    LOAD_NAME    =  3,   // arg: str  — global / enclosing name
    STORE_NAME   =  4,   // arg: str  — global / enclosing name (+ flag)
    LOAD_CONST   =  5,   // arg: int  — constants[] index
    LOAD_ATTR    =  6,   // arg: str  — attribute / field name
    STORE_ATTR   =  7,   // arg: str
    LOAD_INDEX   =  8,   // no arg    — pops [obj, key]
    STORE_INDEX  =  9,   // no arg    — pops [obj, key, val]

    // ── Stack manipulation ────────────────────────────────────────────────────
    POP          = 10,   // discard TOS
    DUP          = 11,   // duplicate TOS
    ROT2         = 12,   // swap TOS and TOS-1

    // ── Arithmetic ────────────────────────────────────────────────────────────
    ADD          = 13,
    SUB          = 14,
    MUL          = 15,
    DIV          = 16,
    MOD          = 17,
    NEG          = 18,   // unary minus

    // ── Bitwise ───────────────────────────────────────────────────────────────
    BAND         = 19,   // &
    BOR          = 20,   // |
    BXOR         = 21,   // ^
    BLSH         = 22,   // <<
    BRSH         = 23,   // >>
    BINV         = 24,   // ~  (unary)

    // ── Comparison ────────────────────────────────────────────────────────────
    EQ           = 25,
    NEQ          = 26,
    LT           = 27,
    GT           = 28,
    LTE          = 29,
    GTE          = 30,

    // ── Logical ───────────────────────────────────────────────────────────────
    NOT          = 31,   // unary boolean not
    AND          = 32,   // short-circuit (jump-based in Python, here inline)
    OR           = 33,

    // ── Control flow ─────────────────────────────────────────────────────────
    JUMP         = 34,   // arg: int  — absolute instruction index
    JUMP_IF_FALSE= 35,   // arg: int
    JUMP_IF_TRUE = 36,   // arg: int

    // ── Functions ─────────────────────────────────────────────────────────────
    MAKE_FN      = 37,   // arg: int  — constants[] index of CodeObject
    MAKE_CLOSURE = 38,   // arg: list — freevar names to capture
    LOAD_DEREF   = 39,   // arg: str  — upvalue (closure cell)
    STORE_DEREF  = 40,   // arg: str
    CALL         = 41,   // arg: int  — argument count
    CALL_METHOD  = 42,   // arg: (str name, int n_args)
    RETURN       = 43,   // return TOS
    RETURN_NONE  = 44,   // push null, then return

    // ── Concurrency ───────────────────────────────────────────────────────────
    PARALLEL_FOR = 45,
    SPAWN        = 46,
    AWAIT        = 47,

    // ── Collections ───────────────────────────────────────────────────────────
    BUILD_LIST   = 48,   // arg: int  — pop N items, build list
    BUILD_MAP    = 49,   // arg: int  — pop 2N items (key/val pairs)
    BUILD_RANGE  = 50,   // pops start, stop, step

    // ── Iteration ─────────────────────────────────────────────────────────────
    GET_ITER     = 51,   // wrap TOS in iterator
    FOR_ITER     = 52,   // arg: int  — jump target on exhaustion
    ITER_PUSH    = 53,   // push iterator item into local/name

    // ── I/O ───────────────────────────────────────────────────────────────────
    PRINT        = 54,   // pop + print TOS

    // ── Strings ───────────────────────────────────────────────────────────────
    FORMAT_STR   = 55,   // arg: int  — N parts on stack → f-string

    // ── Exceptions ────────────────────────────────────────────────────────────
    SETUP_EXCEPT = 56,   // arg: int  — catch block IP
    POP_EXCEPT   = 57,
    RAISE        = 58,   // pop TOS, throw

    // ── Misc ──────────────────────────────────────────────────────────────────
    MAKE_CONST   = 59,   // freeze a value (const semantics)
    NOP          = 60,
};

// Human-readable name for debugging / disassembly
const char* op_name(Op op) noexcept;
