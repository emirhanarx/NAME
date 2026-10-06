#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// Pollux Register VM — rop.h  (Register Opcodes)
//
// Faz 5: Stack VM'den Register VM'e geçiş.
//
// Instruction Format:
//   32-bit sabit genişlik.  İki encoding:
//
//   ABC  format  (3 register):
//   ┌──────────┬──────────┬──────────┬──────────┐
//   │  op(8)   │  rA(8)   │  rB(8)   │  rC(8)   │
//   └──────────┴──────────┴──────────┴──────────┘
//   Kullanım: ADD rA, rB, rC  →  regs[rA] = regs[rB] + regs[rC]
//
//   ABx  format  (1 register + 16-bit index):
//   ┌──────────┬──────────┬────────────────────────┐
//   │  op(8)   │  rA(8)   │        Bx(16)          │
//   └──────────┴──────────┴────────────────────────┘
//   Kullanım: LOAD_K rA, Kx  →  regs[rA] = constants[Kx]
//
//   AsBx format (1 register + 16-bit signed offset):
//   Bx alanı [0, 65535] → signed offset = Bx - 32767
//   Kullanım: JUMP_IF_FALSE rA, offset  →  if !regs[rA]: ip += offset
//
// Register conventions:
//   · Registers 0..n_params-1   = function arguments (on entry)
//   · Registers 0..n_locals-1   = all local variables (incl. params)
//   · Registers n_locals..255   = temporaries (compiler-allocated)
//   · Register  255             = reserved (null sentinel / discard)
//
// Sabit sınırlar:
//   MAX_REGS = 256  (register index 8 bit)
//   MAX_CONSTS = 65536  (Bx 16 bit)
// ══════════════════════════════════════════════════════════════════════════════
#include <cstdint>
#include <cstring>

// ── Limits ────────────────────────────────────────────────────────────────────

static constexpr int RVM_MAX_REGS   = 256;
static constexpr int RVM_MAX_CONSTS = 65536;
static constexpr int RVM_REG_NULL   = 255;  // discard / no-op dest

// ── Register Opcode enum ──────────────────────────────────────────────────────

enum class ROp : uint8_t {
    // ── Yükleme / Saklama ────────────────────────────────────────────────────
    LOAD_K      =  1,   // ABx:  rA = constants[Bx]
    LOAD_BOOL   =  2,   // ABC:  rA = (rB != 0);  if rC: ip++
    LOAD_NULL   =  3,   // A:    rA = null
    MOVE        =  4,   // AB:   rA = rB

    // ── Globals ──────────────────────────────────────────────────────────────
    LOAD_GLOBAL =  5,   // ABx:  rA = globals[string_pool[Bx]]
    STORE_GLOBAL=  6,   // ABx:  globals[string_pool[Bx]] = rA

    // ── Upvalues (closure) ───────────────────────────────────────────────────
    LOAD_UPVAL  =  7,   // AB:   rA = upvalues[rB]
    STORE_UPVAL =  8,   // AB:   upvalues[rB] = rA  (yasak — hata fırlatır)

    // ── Aritmetik ────────────────────────────────────────────────────────────
    ADD         =  9,   // ABC:  rA = rB + rC
    SUB         = 10,   // ABC:  rA = rB - rC
    MUL         = 11,   // ABC:  rA = rB * rC
    DIV         = 12,   // ABC:  rA = rB / rC
    MOD         = 13,   // ABC:  rA = rB % rC
    IDIV        = 78,   // ABC:  rA = rB // rC (integer floor division)
    NEG         = 14,   // AB:   rA = -rB

    // ── Bitwise ──────────────────────────────────────────────────────────────
    BAND        = 15,   // ABC:  rA = rB & rC
    BOR         = 16,   // ABC:  rA = rB | rC
    BXOR        = 17,   // ABC:  rA = rB ^ rC
    BLSH        = 18,   // ABC:  rA = rB << rC
    BRSH        = 19,   // ABC:  rA = rB >> rC
    BINV        = 20,   // AB:   rA = ~rB

    // ── Karşılaştırma ─────────────────────────────────────────────────────────
    // Sonuç doğrudan rA'ya yazılır (bool Value).
    EQ          = 21,   // ABC:  rA = (rB == rC)
    NEQ         = 22,   // ABC:  rA = (rB != rC)
    LT          = 23,   // ABC:  rA = (rB <  rC)
    GT          = 24,   // ABC:  rA = (rB >  rC)
    LTE         = 25,   // ABC:  rA = (rB <= rC)
    GTE         = 26,   // ABC:  rA = (rB >= rC)
    NOT         = 27,   // AB:   rA = !rB

    // ── Kontrol akışı ─────────────────────────────────────────────────────────
    JUMP        = 28,   // AsBx: ip += sBx  (rA unused, set to 0)
    JUMP_IF_TRUE= 29,   // AsBx: if  rA: ip += sBx
    JUMP_IF_FALSE=30,   // AsBx: if !rA: ip += sBx
    //   Not: JUMP_IF_* IP'yi instruction SONRASINA göre offset'ler.
    //   sBx = 0 → bir sonraki instruction (no-op jump).
    //   sBx = -1 → bu instruction (sonsuz döngü için).
    //   Lua 5 modeli: offset = hedef_ip - (current_ip + 1)

    // ── Fonksiyon çağrısı ──────────────────────────────────────────────────────
    // CALL  rA, rB, rC:
    //   · rA = callee (function/closure/struct)
    //   · rB = base register of argument list
    //   · rC = n_args
    //   · Dönüş değeri rA'ya yazılır.
    //
    // Argüman convention:
    //   regs[rB+0] = arg0
    //   regs[rB+1] = arg1
    //   ...
    //   regs[rB+rC-1] = argN-1
    CALL        = 31,   // ABC: rA = rA(regs[rB..rB+rC-1])

    RETURN      = 32,   // AB:  return regs[rA]  (rB unused)
    RETURN_NULL = 33,   // —:   return null

    // ── Koleksiyonlar ─────────────────────────────────────────────────────────
    // BUILD_LIST rA, rB, rC:  rA = [regs[rB], regs[rB+1], ..., regs[rB+rC-1]]
    BUILD_LIST  = 34,   // ABC
    // BUILD_MAP  rA, rB, rC:  rA = {regs[rB]=regs[rB+1], ...}  (rC = n_pairs)
    BUILD_MAP   = 35,   // ABC

    // ── İndeksleme ────────────────────────────────────────────────────────────
    LOAD_INDEX  = 36,   // ABC:  rA = rB[rC]
    STORE_INDEX = 37,   // ABC:  rA[rB] = rC

    // ── Alan erişimi ──────────────────────────────────────────────────────────
    LOAD_ATTR   = 38,   // ABx:  rA = rB.string_pool[Bx]
    STORE_ATTR  = 39,   // ABx:  rA.string_pool[Bx] = rB  (rA=obj, Bx=attr, rB=val)
    //   Not: STORE_ATTR encoding: rA=obj_reg, (Bx>>8)=attr_idx_lo + rB=val_reg
    //   Gerçek encoding: op(8) rA(8) attr_pool_hi(4) attr_pool_lo(4) rVal(8) — karmaşık.
    //   Basit çözüm: attr index ABx'te, value register ayrı bir instruction'la.
    //   Şimdilik: rA=val_reg, rB=obj_reg, Bx=attr_pool_idx  (ABx format değil ABC+pool)
    //   Bu sonra netleştirilecek.

    // ── Closure / Fonksiyon ───────────────────────────────────────────────────
    MAKE_FN     = 40,   // ABx:  rA = CodeObject(constants[Bx])  (no upvalues)
    MAKE_CLOSURE= 41,   // ABx:  rA = Closure(constants[Bx], captured regs)
    //   MAKE_CLOSURE'dan sonra n_upvalues adet CAPTURE instruction gelir:
    //   CAPTURE rA, rUpval  →  closure.upvalues[i] = regs[rUpval]

    // ── İterasyon ─────────────────────────────────────────────────────────────
    // for_iter pattern:
    //   MAKE_ITER rA, rB       →  rA = iter(rB)
    //   ITER_NEXT rA, rB, sBx  →  if iter_done(rA): ip+=sBx else rB = next(rA)
    MAKE_ITER   = 42,   // AB:   rA = iter(rB)
    ITER_NEXT   = 43,
    MAKE_RANGE  = 77,   // ABC:  rA = RangeIter(regs[rB]=start, regs[rC&0x7F]=end, regs[rC&0x7F+1]=step, rC>>7=inclusive)   // AsBx: rA=iter; if exhausted: ip+=sBx else rA.var=next

    // ── İstisna yönetimi ──────────────────────────────────────────────────────
    SETUP_EXCEPT= 44,   // ABx:  push handler; catch_ip = current_ip + sBx
    POP_EXCEPT  = 45,   // —:    pop handler
    RAISE       = 46,   // A:    raise regs[rA]

    // ── G/Ç ───────────────────────────────────────────────────────────────────
    PRINT       = 47,   // A:    print regs[rA]

    // ── String ────────────────────────────────────────────────────────────────
    FORMAT_STR  = 48,   // ABC:  rA = f-string(regs[rB..rB+rC-1])

    // ── Misc ──────────────────────────────────────────────────────────────────
    NOP         = 49,

    // ── Immediate-constant operations (peephole: LOAD_K + OP → single opcode) ──
    // Format ABC: rA = regs[rB] OP int_val(constants[rC])
    // rC = constant pool index (0-255). Works for small constant pools (typical).
    ADD_K  = 60,   // rA = regs[rB] + const[rC]  (int fast-path)
    SUB_K  = 61,   // rA = regs[rB] - const[rC]
    LT_K   = 62,   // rA = (regs[rB] < const[rC])
    LTE_K  = 63,   // rA = (regs[rB] <= const[rC])

    // Import
    IMPORT      = 50,   // ABx:  rA = import(string_pool[Bx])
    IMPORT_FROM = 51,   // ABx:  rA = imported_module.string_pool[Bx]

    // ── Closure capture ────────────────────────────────────────────────────────
    // MAKE_CLOSURE'dan sonra her freevar için emit edilir.
    // CAPTURE rA, rB, rC:
    //   · rA = closure register
    //   · rB = source register (parent frame'deki değer)
    //   · rC = upvalue index
    CAPTURE     = 52,

    // ── UpvalueCell opcode'ları ────────────────────────────────────────────────
    // Mutable paylaşımlı closure state için.
    //
    // MAKE_CELL  rA, rB    →  rA = new UpvalueCell(regs[rB])
    //   Kaçan (escaped) lokal değişken için hücre oluştur.
    //   Hem dış fn'in frame'inde hem de closure'da aynı hücreye erişilir.
    //
    // CELL_GET   rA, rB    →  rA = regs[rB].as<UpvalueCell>()->value
    //   Dış fn içinde kaçan değişkeni oku.
    //
    // CELL_SET   rA, rB    →  regs[rA].as<UpvalueCell>()->value = regs[rB]
    //   Dış fn içinde kaçan değişkene yaz.
    //   (rA = cell register, rB = new value register)
    MAKE_CELL   = 53,   // AB: rA = UpvalueCell(rB)
    CELL_GET    = 54,   // AB: rA = rB.cell.value
    CELL_SET    = 55,   // AB: rA.cell.value = rB

    // ── Tail call optimizasyonu ────────────────────────────────────────────────
    // TAIL_CALL rA, rB, rC:
    //   · rA = callee (CodeObject / Closure / NativeFn)
    //   · rB = arg base register
    //   · rC = n_args
    //
    //   NativeFn: direkt çağır, RETURN gibi davran.
    //   CodeObject/Closure: mevcut frame'i yeniden kullan.
    //     · Argümanları r0..n_params-1'e kopyala
    //     · frame.code, frame.closure güncelle (farklı fn ise)
    //     · frame.ip = 0  (başa dön)
    //     · Yeni frame push edilmez → call stack büyümez
    TAIL_CALL   = 56,

    // ── Self-recursive tail call ───────────────────────────────────────────────
    // Kendi kendine özyinelemeli tail call için optimize edilmiş opcode.
    // Derleyici, tail call hedefinin mevcut fonksiyonun kendisi olduğunu
    // tespit ettiğinde TAIL_CALL yerine SELF_TAIL_CALL üretir.
    //
    // SELF_TAIL_CALL rB, rC:
    //   · rB = arg base register
    //   · rC = n_args
    //   · LOAD_GLOBAL yok, tip kontrolü yok, frame güncelleme yok
    //   · Sadece: r0..n_params-1 ← regs[rB..rB+rC-1]; ip = 0
    //
    // Kazanım: LOAD_GLOBAL (hash lookup) + callee type dispatch yok → ~2x hızlı
    SELF_TAIL_CALL = 57,

    // CALL_ATTR: direct method dispatch — no NativeFn heap allocation
    // Two-instruction pair:
    //   CALL_ATTR      ABC: rA=dest, rB=obj, rC=attr_pool_idx
    //   CALL_ATTR_ARGS ABC: rA=n_args, rB=arg_base, rC=unused
    CALL_ATTR      = 58,
    CALL_ATTR_ARGS = 59,
};

// Son opcode değeri (bounds check için)
static constexpr uint8_t ROP_MAX = 57;

// ── 32-bit Instruction encoding helpers ──────────────────────────────────────

// Pack/unpack ABC format
inline uint32_t rins_ABC(ROp op, uint8_t rA, uint8_t rB, uint8_t rC) noexcept {
    return (static_cast<uint32_t>(op) << 24)
         | (static_cast<uint32_t>(rA) << 16)
         | (static_cast<uint32_t>(rB) <<  8)
         | (static_cast<uint32_t>(rC));
}

// Pack ABx format (Bx unsigned 16-bit)
inline uint32_t rins_ABx(ROp op, uint8_t rA, uint16_t Bx) noexcept {
    return (static_cast<uint32_t>(op) << 24)
         | (static_cast<uint32_t>(rA) << 16)
         | (static_cast<uint32_t>(Bx));
}

// Pack AsBx format (sBx signed offset, stored as Bx = sBx + 32767)
inline uint32_t rins_AsBx(ROp op, uint8_t rA, int sBx) noexcept {
    uint16_t Bx = static_cast<uint16_t>(sBx + 32767);
    return rins_ABx(op, rA, Bx);
}

// Unpack helpers
inline ROp    rins_op  (uint32_t i) noexcept { return static_cast<ROp>((i >> 24) & 0xFF); }
inline uint8_t rins_rA (uint32_t i) noexcept { return static_cast<uint8_t>((i >> 16) & 0xFF); }
inline uint8_t rins_rB (uint32_t i) noexcept { return static_cast<uint8_t>((i >>  8) & 0xFF); }
inline uint8_t rins_rC (uint32_t i) noexcept { return static_cast<uint8_t>(i & 0xFF); }
inline uint16_t rins_Bx(uint32_t i) noexcept { return static_cast<uint16_t>(i & 0xFFFF); }
inline int    rins_sBx (uint32_t i) noexcept { return static_cast<int>(rins_Bx(i)) - 32767; }

// ── Register Instruction storage in CodeObject ────────────────────────────────
// CodeObject::rinstructions — new field (added in code_object.h)
// CodeObject::rlines        — parallel line number array

// ── Disassembler helper ───────────────────────────────────────────────────────

inline const char* rop_name(ROp op) noexcept {
    switch (op) {
    case ROp::LOAD_K:       return "LOAD_K";
    case ROp::LOAD_BOOL:    return "LOAD_BOOL";
    case ROp::LOAD_NULL:    return "LOAD_NULL";
    case ROp::MOVE:         return "MOVE";
    case ROp::LOAD_GLOBAL:  return "LOAD_GLOBAL";
    case ROp::STORE_GLOBAL: return "STORE_GLOBAL";
    case ROp::LOAD_UPVAL:   return "LOAD_UPVAL";
    case ROp::STORE_UPVAL:  return "STORE_UPVAL";
    case ROp::ADD:          return "ADD";
    case ROp::SUB:          return "SUB";
    case ROp::MUL:          return "MUL";
    case ROp::DIV:          return "DIV";
    case ROp::MOD:          return "MOD";
    case ROp::IDIV:         return "IDIV";
    case ROp::NEG:          return "NEG";
    case ROp::BAND:         return "BAND";
    case ROp::BOR:          return "BOR";
    case ROp::BXOR:         return "BXOR";
    case ROp::BLSH:         return "BLSH";
    case ROp::BRSH:         return "BRSH";
    case ROp::BINV:         return "BINV";
    case ROp::EQ:           return "EQ";
    case ROp::NEQ:          return "NEQ";
    case ROp::LT:           return "LT";
    case ROp::GT:           return "GT";
    case ROp::LTE:          return "LTE";
    case ROp::GTE:          return "GTE";
    case ROp::NOT:          return "NOT";
    case ROp::JUMP:         return "JUMP";
    case ROp::JUMP_IF_TRUE: return "JUMP_IF_TRUE";
    case ROp::JUMP_IF_FALSE:return "JUMP_IF_FALSE";
    case ROp::CALL:         return "CALL";
    case ROp::RETURN:       return "RETURN";
    case ROp::RETURN_NULL:  return "RETURN_NULL";
    case ROp::BUILD_LIST:   return "BUILD_LIST";
    case ROp::BUILD_MAP:    return "BUILD_MAP";
    case ROp::LOAD_INDEX:   return "LOAD_INDEX";
    case ROp::STORE_INDEX:  return "STORE_INDEX";
    case ROp::LOAD_ATTR:    return "LOAD_ATTR";
    case ROp::STORE_ATTR:   return "STORE_ATTR";
    case ROp::MAKE_FN:      return "MAKE_FN";
    case ROp::MAKE_CLOSURE: return "MAKE_CLOSURE";
    case ROp::MAKE_ITER:    return "MAKE_ITER";
    case ROp::MAKE_RANGE:   return "MAKE_RANGE";
    case ROp::ITER_NEXT:    return "ITER_NEXT";
    case ROp::SETUP_EXCEPT: return "SETUP_EXCEPT";
    case ROp::POP_EXCEPT:   return "POP_EXCEPT";
    case ROp::RAISE:        return "RAISE";
    case ROp::PRINT:        return "PRINT";
    case ROp::FORMAT_STR:   return "FORMAT_STR";
    case ROp::NOP:          return "NOP";
    case ROp::IMPORT:       return "IMPORT";
    case ROp::IMPORT_FROM:  return "IMPORT_FROM";
    case ROp::CAPTURE:      return "CAPTURE";
    case ROp::MAKE_CELL:    return "MAKE_CELL";
    case ROp::CELL_GET:     return "CELL_GET";
    case ROp::CELL_SET:     return "CELL_SET";
    case ROp::TAIL_CALL:       return "TAIL_CALL";
    case ROp::SELF_TAIL_CALL:  return "SELF_TAIL_CALL";
    case ROp::ADD_K:           return "ADD_K";
    case ROp::SUB_K:           return "SUB_K";
    case ROp::LT_K:            return "LT_K";
    case ROp::LTE_K:           return "LTE_K";
    // Dead opcodes (removed but kept for enum stability)
    case ROp::CALL_ATTR:       return "CALL_ATTR";
    case ROp::CALL_ATTR_ARGS:  return "CALL_ATTR_ARGS";
    }
    return "?";
}
