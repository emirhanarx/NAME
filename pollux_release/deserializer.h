#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// deserializer.h — Pollux .pxc binary format → CodeObject
//
// Reads the exact format produced by serializer.py (v3.5).
//
// File layout:
//   4 bytes  magic  'PXBC'
//   1 byte   major version (3)
//   1 byte   minor version (5)
//   2 bytes  flags (reserved, 0)
//   rest     CodeObject tree
//
// CodeObject layout:
//   str       name
//   u16       n_params;  n_params × str
//   u16       n_freevars; n_freevars × str
//   u8        is_module
//   u16       n_locals
//   u16       n_varnames; n_varnames × str
//   u32       n_consts;  n_consts × const
//   u32       n_instrs;  n_instrs × instr
//
// Const tags:
//   0  null
//   1  bool      u8(0/1)
//   2  int       i64 big-endian
//   3  float     f64 big-endian
//   4  str       u32 length + UTF-8 bytes
//   5  list      u32 n + n consts
//   6  code      nested CodeObject
//   7  struct    str name, u16 n_fields, fields, u16 n_methods, methods
//   8  tuple     u32 n + n consts  ← import descriptors land here
//
// Instruction arg tags:
//   0  none
//   1  int       i64
//   2  str       u32+bytes
//   3  (str,int) method call / iter_push
//   4  (str,str) store_name
//   5  (int,str) store_fast
//   6  list[str] make_closure freevars
//   7  (int,list) parallel_for
// ══════════════════════════════════════════════════════════════════════════════

#include "code_object.h"
#include "object.h"
#include <string>
#include <vector>
#include <stdexcept>
#include <cstdint>
#include <cstring>

// ── DeserializeError ─────────────────────────────────────────────────────────

struct DeserializeError : std::runtime_error {
    explicit DeserializeError(const std::string& msg)
        : std::runtime_error("DeserializeError: " + msg) {}
};


// ── Reader — forward-only cursor over raw bytes ───────────────────────────────

class PxcReader {
public:
    PxcReader(const uint8_t* data, size_t size)
        : data_(data), size_(size), pos_(0) {}

    // ── Primitive reads ───────────────────────────────────────────────────────

    uint8_t u8() {
        need(1);
        return data_[pos_++];
    }

    uint16_t u16() {
        need(2);
        uint16_t v = (static_cast<uint16_t>(data_[pos_]) << 8)
                   |  static_cast<uint16_t>(data_[pos_+1]);
        pos_ += 2;
        return v;
    }

    uint32_t u32() {
        need(4);
        uint32_t v = (static_cast<uint32_t>(data_[pos_+0]) << 24)
                   | (static_cast<uint32_t>(data_[pos_+1]) << 16)
                   | (static_cast<uint32_t>(data_[pos_+2]) <<  8)
                   |  static_cast<uint32_t>(data_[pos_+3]);
        pos_ += 4;
        return v;
    }

    int64_t i64() {
        need(8);
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i)
            v = (v << 8) | data_[pos_++];
        // Reinterpret as signed
        int64_t sv;
        std::memcpy(&sv, &v, 8);
        return sv;
    }

    double f64() {
        need(8);
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i)
            v = (v << 8) | data_[pos_++];
        double d;
        std::memcpy(&d, &v, 8);
        return d;
    }

    std::string str() {
        uint32_t n = u32();
        need(n);
        std::string s(reinterpret_cast<const char*>(data_ + pos_), n);
        pos_ += n;
        return s;
    }

    size_t pos() const noexcept { return pos_; }
    void   seek(size_t p)       { pos_ = p; }

private:
    const uint8_t* data_;
    size_t         size_;
    size_t         pos_;

    void need(size_t n) const {
        if (pos_ + n > size_)
            throw DeserializeError(
                "unexpected end of file at offset " + std::to_string(pos_));
    }
};




// ══════════════════════════════════════════════════════════════════════════════
// Register VM Deserializer (v5.4)
// Okur: pxc_serialize_rvm() ile yazılmış 'PXRC' formatını.
// ══════════════════════════════════════════════════════════════════════════════

static Value read_const_rvm(PxcReader& r);
static CodeObject* read_code_rvm(PxcReader& r);

static Value read_const_rvm(PxcReader& r) {
    uint8_t tag = r.u8();
    switch (tag) {
    case 0: return Value::make_null();
    case 1: return Value::make_bool(r.u8() != 0);
    case 2: return Value::make_int(r.i64());
    case 3: return Value::make_float(r.f64());
    case 4: { std::string s = r.str(); return PolluxString::make(s); }
    case 6: {
        CodeObject* co = read_code_rvm(r);
        return Value::make_pointer(co);   // caller owns via constants
    }
    default:
        throw DeserializeError("bilinmeyen const tag: " + std::to_string(tag));
    }
}

static CodeObject* read_code_rvm(PxcReader& r) {
    auto* co = new CodeObject("", true);  // is_register_vm = true
    co->is_register_vm = true;

    // name
    co->name = r.str();

    // params
    uint16_t n_params = r.u16();
    co->params.resize(n_params);
    for (auto& p : co->params) p = r.str();

    // freevars
    uint16_t n_fv = r.u16();
    co->freevars.resize(n_fv);
    for (auto& fv : co->freevars) fv = r.str();

    // is_module
    co->is_module = r.u8() != 0;

    // n_locals, n_regs
    co->n_locals = r.u16();
    co->n_regs   = r.u16();

    // varnames → slot_map yeniden oluştur
    uint16_t n_vn = r.u16();
    co->varnames.resize(n_vn);
    for (uint16_t i = 0; i < n_vn; i++) {
        co->varnames[i] = r.str();
        co->slot_map[co->varnames[i]] = static_cast<int>(i);
    }

    // string_pool
    uint16_t n_sp = r.u16();
    co->string_pool.resize(n_sp);
    for (auto& s : co->string_pool) {
        s = r.str();
        co->string_pool_idx[s] = static_cast<int>(&s - co->string_pool.data());
    }

    // constants
    uint32_t n_consts = r.u32();
    co->constants.resize(n_consts);
    for (auto& vh : co->constants) {
        Value v = read_const_rvm(r);
        vh = v;
        // Nested CodeObject'lerin RC'si constants üzerinden tutulur
    }

    // rinstructions
    uint32_t n_ins = r.u32();
    co->rinstructions.resize(n_ins);
    for (auto& ins : co->rinstructions) ins = r.u32();

    // rlines
    uint32_t n_ln = r.u32();
    co->rlines.resize(n_ln);
    for (auto& ln : co->rlines) ln = r.u16();

    return co;
}

// Deserialize 'PXRC' register VM bytecode file.
inline CodeObject* pxc_deserialize_rvm(const uint8_t* data, std::size_t size) {
    if (size < 8) throw DeserializeError("file too short");
    if (data[0]!='P'||data[1]!='X'||data[2]!='R'||data[3]!='C')
        throw DeserializeError("invalid PXRC magic");
    if (data[4] != 5)
        throw DeserializeError("desteklenmeyen major versiyon: " + std::to_string(data[4]));
    PxcReader r(data, size);
    r.seek(8);  // header'ı atla
    return read_code_rvm(r);
}

inline CodeObject* pxc_deserialize_rvm(const std::vector<uint8_t>& bytes) {
    return pxc_deserialize_rvm(bytes.data(), bytes.size());
}
