// ══════════════════════════════════════════════════════════════════════════════
// Pollux VM — opcode.cpp
// ══════════════════════════════════════════════════════════════════════════════
#include "opcode.h"

const char* op_name(Op op) noexcept {
    switch (op) {
        case Op::LOAD_FAST:    return "LOAD_FAST";
        case Op::STORE_FAST:   return "STORE_FAST";
        case Op::LOAD_NAME:    return "LOAD_NAME";
        case Op::STORE_NAME:   return "STORE_NAME";
        case Op::LOAD_CONST:   return "LOAD_CONST";
        case Op::LOAD_ATTR:    return "LOAD_ATTR";
        case Op::STORE_ATTR:   return "STORE_ATTR";
        case Op::LOAD_INDEX:   return "LOAD_INDEX";
        case Op::STORE_INDEX:  return "STORE_INDEX";
        case Op::POP:          return "POP";
        case Op::DUP:          return "DUP";
        case Op::ROT2:         return "ROT2";
        case Op::ADD:          return "ADD";
        case Op::SUB:          return "SUB";
        case Op::MUL:          return "MUL";
        case Op::DIV:          return "DIV";
        case Op::MOD:          return "MOD";
        case Op::NEG:          return "NEG";
        case Op::BAND:         return "BAND";
        case Op::BOR:          return "BOR";
        case Op::BXOR:         return "BXOR";
        case Op::BLSH:         return "BLSH";
        case Op::BRSH:         return "BRSH";
        case Op::BINV:         return "BINV";
        case Op::EQ:           return "EQ";
        case Op::NEQ:          return "NEQ";
        case Op::LT:           return "LT";
        case Op::GT:           return "GT";
        case Op::LTE:          return "LTE";
        case Op::GTE:          return "GTE";
        case Op::NOT:          return "NOT";
        case Op::AND:          return "AND";
        case Op::OR:           return "OR";
        case Op::JUMP:         return "JUMP";
        case Op::JUMP_IF_FALSE: return "JUMP_IF_FALSE";
        case Op::JUMP_IF_TRUE: return "JUMP_IF_TRUE";
        case Op::MAKE_FN:      return "MAKE_FN";
        case Op::MAKE_CLOSURE: return "MAKE_CLOSURE";
        case Op::LOAD_DEREF:   return "LOAD_DEREF";
        case Op::STORE_DEREF:  return "STORE_DEREF";
        case Op::CALL:         return "CALL";
        case Op::CALL_METHOD:  return "CALL_METHOD";
        case Op::RETURN:       return "RETURN";
        case Op::RETURN_NONE:  return "RETURN_NONE";
        case Op::PARALLEL_FOR: return "PARALLEL_FOR";
        case Op::SPAWN:        return "SPAWN";
        case Op::AWAIT:        return "AWAIT";
        case Op::BUILD_LIST:   return "BUILD_LIST";
        case Op::BUILD_MAP:    return "BUILD_MAP";
        case Op::BUILD_RANGE:  return "BUILD_RANGE";
        case Op::GET_ITER:     return "GET_ITER";
        case Op::FOR_ITER:     return "FOR_ITER";
        case Op::ITER_PUSH:    return "ITER_PUSH";
        case Op::PRINT:        return "PRINT";
        case Op::FORMAT_STR:   return "FORMAT_STR";
        case Op::SETUP_EXCEPT: return "SETUP_EXCEPT";
        case Op::POP_EXCEPT:   return "POP_EXCEPT";
        case Op::RAISE:        return "RAISE";
        case Op::MAKE_CONST:   return "MAKE_CONST";
        case Op::NOP:          return "NOP";
        default:               return "<unknown_op>";
    }
}
