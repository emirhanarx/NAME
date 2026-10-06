#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// Pollux v4.9 — serializer.h
//
// CodeObject → .pxc binary formatı.
// deserializer.h ile birebir ters işlem — aynı byte düzeni.
//
// File layout:
//   4 bytes  magic  'PXBC'
//   1 byte   major version (4)
//   1 byte   minor version (9)
//   2 bytes  flags (0)
//   rest     CodeObject tree
// ══════════════════════════════════════════════════════════════════════════════
#include "code_object.h"
#include "object.h"
#include "opcode.h"
#include <vector>
#include <string>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>


// ── Writer ────────────────────────────────────────────────────────────────────

class PxcWriter {
public:
    std::vector<uint8_t> buf;

    void u8(uint8_t v) { buf.push_back(v); }

    void u16(uint16_t v) {
        buf.push_back(static_cast<uint8_t>(v >> 8));
        buf.push_back(static_cast<uint8_t>(v));
    }

    void u32(uint32_t v) {
        buf.push_back(static_cast<uint8_t>(v >> 24));
        buf.push_back(static_cast<uint8_t>(v >> 16));
        buf.push_back(static_cast<uint8_t>(v >>  8));
        buf.push_back(static_cast<uint8_t>(v));
    }

    void i64(int64_t v) {
        uint64_t uv; std::memcpy(&uv, &v, 8);
        for (int i = 56; i >= 0; i -= 8)
            buf.push_back(static_cast<uint8_t>(uv >> i));
    }

    void f64(double v) {
        uint64_t uv; std::memcpy(&uv, &v, 8);
        for (int i = 56; i >= 0; i -= 8)
            buf.push_back(static_cast<uint8_t>(uv >> i));
    }

    void str(const std::string& s) {
        u32(static_cast<uint32_t>(s.size()));
        buf.insert(buf.end(), s.begin(), s.end());
    }
};




// ══════════════════════════════════════════════════════════════════════════════
// Register VM Serializer (v5.4)
//
// File layout (magic 'PXRC', version 5.4):
//   4 bytes  magic  'PXRC'   (Register CodeObject)
//   1 byte   major version (5)
//   1 byte   minor version (0)
//   2 bytes  flags (0)
//   rest     CodeObject tree (register format)
//
// CodeObject layout:
//   str      name
//   u16      n_params; n_params × str
//   u16      n_freevars; n_freevars × str
//   u8       is_module
//   u16      n_locals
//   u16      n_regs
//   u16      n_string_pool; n × str
//   u32      n_consts; n × const  (same tag system, nested CodeObjects recursive)
//   u32      n_rinstructions; n × u32  (packed 32-bit instructions)
//   u32      n_rlines; n × u16
// ══════════════════════════════════════════════════════════════════════════════

static void write_code_rvm(PxcWriter& w, const CodeObject* co);

static void write_const_rvm(PxcWriter& w, const Value& v) {
    if (v.is_null())  { w.u8(0); return; }
    if (v.is_bool())  { w.u8(1); w.u8(v.as_bool() ? 1 : 0); return; }
    if (v.is_int())   { w.u8(2); w.i64(v.as_int48()); return; }
    if (v.is_float()) { w.u8(3); w.f64(v.as_float()); return; }
    if (v.is_pointer()) {
        auto* p = v.as_pointer();
        if (p->kind() == RefCounted::Kind::String) {
            w.u8(4);
            w.str(v.as<PolluxString>()->str());
            return;
        }
        if (p->kind() == RefCounted::Kind::Function) {
            w.u8(6);
            write_code_rvm(w, v.as<CodeObject>());
            return;
        }
    }
    // Bilinmeyen türler null olarak yaz
    w.u8(0);
}

static void write_code_rvm(PxcWriter& w, const CodeObject* co) {
    // name
    w.str(co->name);

    // params
    w.u16(static_cast<uint16_t>(co->params.size()));
    for (const auto& p : co->params) w.str(p);

    // freevars
    w.u16(static_cast<uint16_t>(co->freevars.size()));
    for (const auto& fv : co->freevars) w.str(fv);

    // is_module
    w.u8(co->is_module ? 1 : 0);

    // n_locals
    w.u16(static_cast<uint16_t>(co->n_locals));

    // n_regs
    w.u16(static_cast<uint16_t>(co->n_regs));

    // varnames (slot_map reconstruct için)
    w.u16(static_cast<uint16_t>(co->varnames.size()));
    for (const auto& s : co->varnames) w.str(s);

    // string_pool
    w.u16(static_cast<uint16_t>(co->string_pool.size()));
    for (const auto& s : co->string_pool) w.str(s);

    // constants
    w.u32(static_cast<uint32_t>(co->constants.size()));
    for (const auto& vh : co->constants)
        write_const_rvm(w, vh.get());

    // rinstructions (packed u32 each)
    w.u32(static_cast<uint32_t>(co->rinstructions.size()));
    for (uint32_t ins : co->rinstructions) w.u32(ins);

    // rlines
    w.u32(static_cast<uint32_t>(co->rlines.size()));
    for (uint16_t ln : co->rlines) w.u16(ln);
}

// Serialize register VM CodeObject tree to .pxc bytes.
inline std::vector<uint8_t> pxc_serialize_rvm(const CodeObject* co) {
    PxcWriter w;
    // Header
    w.buf.push_back('P'); w.buf.push_back('X');
    w.buf.push_back('R'); w.buf.push_back('C');
    w.u8(5);   // major
    w.u8(0);   // minor
    w.u16(0);  // flags
    write_code_rvm(w, co);
    return std::move(w.buf);
}
