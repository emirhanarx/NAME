#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// Pollux v4.9 — compiler.h
//
// bytecode.py'nin C++ portu.  AST → CodeObject (mevcut VM formatı).
// ══════════════════════════════════════════════════════════════════════════════
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <stdexcept>
#include <variant>
#include <functional>
#include <memory>
#include "value.h"
#include "opcode.h"
#include "code_object.h"
#include "object.h"
#include "lexer.h"
#include "ast.h"
#include "parser.h"


// ── Derleme hatası ────────────────────────────────────────────────────────────

struct CompileError : std::runtime_error {
    int line;
    CompileError(const std::string& msg, int ln = 0)
        : std::runtime_error(msg), line(ln) {}
};


// ══════════════════════════════════════════════════════════════════════════════
// Compiler
// ══════════════════════════════════════════════════════════════════════════════

class Compiler {
public:
    // Ana giriş noktası.  Dönen CodeObject* caller tarafından release() edilmeli.
    static CodeObject* compile(const Program& program) {
        Compiler c;
        return c.compile_program(program);
    }

    // Kaynak string'den direkt compile (lex + parse + compile)
    static CodeObject* compile_source(const std::string& source) {
        Lexer lex(source);
        auto tokens = lex.tokenize();
        Parser parser(std::move(tokens));
        Program prog = parser.parse();
        return compile(prog);
    }

private:
    // Mevcut derlenen CodeObject
    CodeObject* co_ = nullptr;

    // Closure scope yığını: her fonksiyon girişinde push, çıkışta pop.
    // Her eleman: name → flag ("let","mut","const","param","for_var")
    std::vector<std::unordered_map<std::string, std::string>> scope_stack_;

    // ── Yardımcılar ──────────────────────────────────────────────────────────

    bool is_local(const std::string& name) const noexcept {
        return !co_->is_module && co_->get_slot(name) >= 0;
    }

    bool is_freevar(const std::string& name) const noexcept {
        for (const auto& fv : co_->freevars)
            if (fv == name) return true;
        return false;
    }

    // int argümanı string_pool'a intern ederek LOAD_NAME / LOAD_ATTR için kullan
    void emit_load(const std::string& name, int line = 0) {
        if (is_freevar(name)) {
            // LOAD_DEREF: upvalue index (freevars[i])
            int idx = 0;
            for (const auto& fv : co_->freevars) {
                if (fv == name) break;
                ++idx;
            }
            co_->emit(Op::LOAD_DEREF, idx, static_cast<uint16_t>(line));
        } else if (is_local(name)) {
            co_->emit(Op::LOAD_FAST, co_->get_slot(name),
                      static_cast<uint16_t>(line));
        } else {
            co_->emit(Op::LOAD_NAME, co_->intern(name),
                      static_cast<uint16_t>(line));
        }
    }

    void emit_store(const std::string& name, int line = 0) {
        if (is_freevar(name)) {
            int idx = 0;
            for (const auto& fv : co_->freevars) {
                if (fv == name) break;
                ++idx;
            }
            co_->emit(Op::STORE_DEREF, idx, static_cast<uint16_t>(line));
        } else if (is_local(name)) {
            co_->emit(Op::STORE_FAST, co_->get_slot(name),
                      static_cast<uint16_t>(line));
        } else {
            co_->emit(Op::STORE_NAME, co_->intern(name),
                      static_cast<uint16_t>(line));
        }
    }

    // ── Pass 0: yerel değişkenleri topla ─────────────────────────────────────

    std::vector<std::string> collect_locals(const std::vector<Param>& params,
                                             const StmtList& body) {
        std::vector<std::string> seen;
        auto add = [&](const std::string& n) {
            for (const auto& s : seen) if (s == n) return;
            seen.push_back(n);
        };
        for (const auto& p : params) add(p.name);

        std::function<void(const StmtList&)> walk = [&](const StmtList& stmts) {
            for (const auto& sp : stmts) {
                std::visit([&](const auto& n) {
                    using T = std::decay_t<decltype(n)>;
                    if constexpr (std::is_same_v<T, LetStmt>)   add(n.name);
                    if constexpr (std::is_same_v<T, ForStmt>)   { add(n.var); walk(n.body); }
                    if constexpr (std::is_same_v<T, IfStmt>)    { walk(n.body); walk(n.else_body); }
                    if constexpr (std::is_same_v<T, WhileStmt>) walk(n.body);
                    if constexpr (std::is_same_v<T, TryCatch>)  {
                        walk(n.try_body); add(n.err_var); walk(n.catch_body);
                    }
                    if constexpr (std::is_same_v<T, MatchStmt>) {
                        for (const auto& arm : n.arms) walk(arm.body);
                    }
                    if constexpr (std::is_same_v<T, FnDecl>)    add(n.name);
                }, sp->v);
            }
        };
        walk(body);
        return seen;
    }

    // ── Pass 0b: serbest değişkenleri bul ────────────────────────────────────

    std::vector<std::string> collect_freevars(const std::vector<Param>& params,
                                               const StmtList& body,
                                               const std::vector<std::string>& locals) {
        if (scope_stack_.empty()) return {};

        std::unordered_set<std::string> local_set(locals.begin(), locals.end());
        std::unordered_set<std::string> outer_names;
        for (const auto& scope : scope_stack_)
            for (const auto& [k, _] : scope) outer_names.insert(k);

        std::vector<std::string> freevars;

        std::function<void(const ExprNode&)> scan_expr = [&](const ExprNode& e) {
            std::visit([&](const auto& n) {
                using T = std::decay_t<decltype(n)>;
                if constexpr (std::is_same_v<T, Ident>) {
                    const auto& nm = n.name;
                    if (!local_set.count(nm) && outer_names.count(nm)) {
                        bool already = false;
                        for (const auto& fv : freevars) if (fv == nm) { already = true; break; }
                        if (!already) freevars.push_back(nm);
                    }
                }
                if constexpr (std::is_same_v<T, BinOp>)
                    { scan_expr(*n.left); scan_expr(*n.right); }
                if constexpr (std::is_same_v<T, UnaryOp>)   scan_expr(*n.operand);
                if constexpr (std::is_same_v<T, FnCall>)    {
                    scan_expr(*n.callee);
                    for (const auto& a : n.args) scan_expr(*a);
                }
                if constexpr (std::is_same_v<T, MethodCallExpr>) {
                    scan_expr(*n.obj);
                    for (const auto& a : n.args) scan_expr(*a);
                }
                if constexpr (std::is_same_v<T, IndexExpr>)
                    { scan_expr(*n.obj); scan_expr(*n.idx); }
                if constexpr (std::is_same_v<T, AttrExpr>)  scan_expr(*n.obj);
                if constexpr (std::is_same_v<T, ListLit>)
                    for (const auto& el : n.elements) scan_expr(*el);
                if constexpr (std::is_same_v<T, MapLit>)
                    for (const auto& [k,v] : n.pairs) { scan_expr(*k); scan_expr(*v); }
                if constexpr (std::is_same_v<T, LambdaExpr>) scan_expr(*n.body);
                if constexpr (std::is_same_v<T, PipeExpr>)
                    { scan_expr(*n.left); scan_expr(*n.right); }
                if constexpr (std::is_same_v<T, AwaitExpr>) scan_expr(*n.value);
            }, e.v);
        };

        std::function<void(const StmtList&)> scan_stmts = [&](const StmtList& stmts) {
            for (const auto& sp : stmts) {
                std::visit([&](const auto& n) {
                    using T = std::decay_t<decltype(n)>;
                    if constexpr (std::is_same_v<T, LetStmt>)    scan_expr(*n.value);
                    if constexpr (std::is_same_v<T, AssignStmt>) { scan_expr(*n.target); scan_expr(*n.value); }
                    if constexpr (std::is_same_v<T, PrintStmt>)  scan_expr(*n.value);
                    if constexpr (std::is_same_v<T, ReturnStmt>) { if(n.value) scan_expr(*n.value); }
                    if constexpr (std::is_same_v<T, ExprStmt>)   scan_expr(*n.expr);
                    if constexpr (std::is_same_v<T, RaiseStmt>)  scan_expr(*n.value);
                    if constexpr (std::is_same_v<T, IfStmt>)
                        { scan_expr(*n.condition); scan_stmts(n.body); scan_stmts(n.else_body); }
                    if constexpr (std::is_same_v<T, WhileStmt>)
                        { scan_expr(*n.condition); scan_stmts(n.body); }
                    if constexpr (std::is_same_v<T, ForStmt>)
                        { scan_expr(*n.iterable); scan_stmts(n.body); }
                    if constexpr (std::is_same_v<T, TryCatch>)
                        { scan_stmts(n.try_body); scan_stmts(n.catch_body); }
                    if constexpr (std::is_same_v<T, MatchStmt>)
                        { for (const auto& arm : n.arms) scan_stmts(arm.body); }
                }, sp->v);
            }
        };
        scan_stmts(body);
        return freevars;
    }

    // ── Fonksiyon derleyici ───────────────────────────────────────────────────

    CodeObject* compile_fn(const std::string& name,
                            const std::vector<Param>& params,
                            const StmtList& body) {
        CodeObject* saved = co_;

        auto locals   = collect_locals(params, body);
        auto freevars = collect_freevars(params, body, locals);

        auto* fn_co = new CodeObject(name, /*is_module=*/false);
        fn_co->n_locals = static_cast<int>(locals.size());
        fn_co->varnames.resize(locals.size());
        for (std::size_t i = 0; i < locals.size(); i++) {
            fn_co->varnames[i]       = locals[i];
            fn_co->slot_map[locals[i]] = static_cast<int>(i);
        }
        for (const auto& p : params)
            fn_co->params.push_back(p.name);
        fn_co->freevars = freevars;

        // Kapsam yığınına ekle
        std::unordered_map<std::string, std::string> flags;
        for (const auto& p : params) flags[p.name] = "param";
        // (basit: tüm let/mut kontrolü TypeChecker'da zaten yapıldı)
        scope_stack_.push_back(std::move(flags));

        co_ = fn_co;
        for (const auto& sp : body) compile_stmt(*sp);
        fn_co->emit(Op::RETURN_NONE, -1, 0);

        scope_stack_.pop_back();
        co_ = saved;
        return fn_co;
    }

    // ── Program derleyici ─────────────────────────────────────────────────────

    CodeObject* compile_program(const Program& program) {
        auto* root = new CodeObject("<module>", /*is_module=*/true);
        co_ = root;

        // Pass 0: struct tanımları
        for (const auto& sp : program.declarations) {
            if (auto* sd = std::get_if<StructDecl>(&sp->v)) {
                compile_struct_decl(*sd);
            }
        }

        // Pass 1: fn tanımları
        for (const auto& sp : program.declarations) {
            if (auto* fn = std::get_if<FnDecl>(&sp->v)) {
                compile_fn_to_global(*fn);
            }
        }

        // Struct metodları
        // (Python'da struct methods ayrı compile edilir; burada FnDecl olarak
        //  gelirler, struct_name.method_name isimli CodeObject üretilir)
        for (const auto& sp : program.declarations) {
            if (auto* smd = std::get_if<StructMethodDecl>(&sp->v)) {
                compile_struct_method(*smd);
            }
        }

        // Gövde
        for (const auto& sp : program.declarations) {
            bool skip = std::visit([](const auto& n) -> bool {
                using T = std::decay_t<decltype(n)>;
                return std::is_same_v<T, FnDecl> ||
                       std::is_same_v<T, StructDecl> ||
                       std::is_same_v<T, StructMethodDecl>;
            }, sp->v);
            if (!skip) compile_stmt(*sp);
        }

        root->emit(Op::RETURN_NONE, -1, 0);
        return root;
    }

    void compile_struct_decl(const StructDecl& sd) {
        // struct tanımı → StructDef constant olarak LOAD_CONST + STORE_NAME
        // StructDef nesnesini constant pool'a Value olarak koy
        auto* sdef = new StructDef(sd.name, sd.fields);
        int ci = co_->add_const(Value::make_pointer(sdef));
        // sdef ref_count = 1, constants ValueHandle +1 → ref=2, release sdef own ref
        sdef->release();
        co_->emit(Op::LOAD_CONST, ci, static_cast<uint16_t>(sd.line));
        co_->emit(Op::STORE_NAME, co_->intern(sd.name), static_cast<uint16_t>(sd.line));
    }

    void compile_fn_to_global(const FnDecl& fn) {
        CodeObject* fn_co = compile_fn(fn.name, fn.params, fn.body);
        int ci = co_->add_const(Value::make_pointer(fn_co));
        fn_co->release();  // constants now owns it
        co_->emit(Op::LOAD_CONST, ci, static_cast<uint16_t>(fn.line));
        if (!fn_co->freevars.empty()) {
            co_->emit(Op::MAKE_CLOSURE, -1, static_cast<uint16_t>(fn.line));
        } else {
            co_->emit(Op::MAKE_FN, ci, static_cast<uint16_t>(fn.line));
        }
        co_->emit(Op::STORE_NAME, co_->intern(fn.name), static_cast<uint16_t>(fn.line));
    }

    void compile_struct_method(const StructMethodDecl& smd) {
        // Metodu bağımsız bir CodeObject olarak derle,
        // StructDef'in methodlar haritasına ekle
        // (Python'da struct constant'ı metodla zenginleştiriliyor;
        //  C++ VM'de StructDef zaten method_map'e sahip)
        CodeObject* mco = compile_fn(
            smd.struct_name + "." + smd.method_name,
            smd.params, smd.body);

        // StructDef'i globals'tan bul ve metodu ekle — runtime'da yapılmalı
        // Bunun için bytecode emit ediyoruz: LOAD_NAME struct + LOAD_CONST method_co
        // + STORE_ATTR method_name (VM STORE_ATTR struct metodunu handle etmeli)
        // Ancak mevcut VM struct metodları constructor'da alıyor.
        // Geçici çözüm: metodu global isimle register et (struct_name.method_name)
        int ci = co_->add_const(Value::make_pointer(mco));
        mco->release();
        co_->emit(Op::LOAD_CONST, ci,
                  static_cast<uint16_t>(smd.line));
        if (!mco->freevars.empty()) {
            co_->emit(Op::MAKE_CLOSURE, -1, static_cast<uint16_t>(smd.line));
        } else {
            co_->emit(Op::MAKE_FN, ci, static_cast<uint16_t>(smd.line));
        }
        std::string full_name = smd.struct_name + "." + smd.method_name;
        co_->emit(Op::STORE_NAME, co_->intern(full_name),
                  static_cast<uint16_t>(smd.line));
    }

    // ── Statement compiler ────────────────────────────────────────────────────

    void compile_stmt(const StmtNode& node) {
        std::visit([&](const auto& n) { emit_stmt(n); }, node.v);
    }

    template<typename T>
    void emit_stmt(const T&) {
        throw CompileError("Bilinmeyen statement türü");
    }

    void emit_stmt(const LetStmt& n) {
        compile_expr(*n.value, n.line);
        emit_store(n.name, n.line);
    }

    void emit_stmt(const AssignStmt& n) {
        if (auto* id = std::get_if<Ident>(&n.target->v)) {
            // Compound assign: x += val → load x, val, ADD, store x
            if (n.op != "=") {
                emit_load(id->name, n.line);
                compile_expr(*n.value, n.line);
                static const std::unordered_map<std::string, Op> comp = {
                    {"+=",Op::ADD},{"-=",Op::SUB},{"*=",Op::MUL},{"/=",Op::DIV}
                };
                auto it = comp.find(n.op);
                if (it != comp.end())
                    co_->emit(it->second, -1, static_cast<uint16_t>(n.line));
            } else {
                compile_expr(*n.value, n.line);
            }
            emit_store(id->name, n.line);
        } else if (auto* ie = std::get_if<IndexExpr>(&n.target->v)) {
            // VM beklentisi: pop → val, key, obj (TOS en üstte val)
            // Yani stack'e: obj (alta), idx (ortaya), val (üste)
            compile_expr(*ie->obj, n.line);
            compile_expr(*ie->idx, n.line);
            compile_expr(*n.value, n.line);
            co_->emit(Op::STORE_INDEX, -1, static_cast<uint16_t>(n.line));
        } else if (auto* ae = std::get_if<AttrExpr>(&n.target->v)) {
            // obj.attr = val
            compile_expr(*n.value, n.line);
            compile_expr(*ae->obj, n.line);
            co_->emit(Op::STORE_ATTR, co_->intern(ae->name),
                      static_cast<uint16_t>(n.line));
        } else {
            compile_expr(*n.value, n.line);
        }
    }

    void emit_stmt(const PrintStmt& n) {
        compile_expr(*n.value, n.line);
        co_->emit(Op::PRINT, -1, static_cast<uint16_t>(n.line));
    }

    void emit_stmt(const ReturnStmt& n) {
        if (n.value) {
            compile_expr(*n.value, n.line);
            co_->emit(Op::RETURN, -1, static_cast<uint16_t>(n.line));
        } else {
            co_->emit(Op::RETURN_NONE, -1, static_cast<uint16_t>(n.line));
        }
    }

    void emit_stmt(const ExprStmt& n) {
        compile_expr(*n.expr, n.line);
        co_->emit(Op::POP, -1, static_cast<uint16_t>(n.line));
    }

    void emit_stmt(const IfStmt& n) {
        compile_expr(*n.condition, n.line);
        int jf = static_cast<int>(co_->instructions.size());
        co_->emit(Op::JUMP_IF_FALSE, -1, static_cast<uint16_t>(n.line));
        co_->emit(Op::POP, -1, static_cast<uint16_t>(n.line));
        for (const auto& s : n.body) compile_stmt(*s);
        if (!n.else_body.empty()) {
            int jmp = static_cast<int>(co_->instructions.size());
            co_->emit(Op::JUMP, -1, static_cast<uint16_t>(n.line));
            co_->instructions[static_cast<std::size_t>(jf)].arg =
                static_cast<int32_t>(co_->instructions.size());
            co_->emit(Op::POP, -1, static_cast<uint16_t>(n.line));
            for (const auto& s : n.else_body) compile_stmt(*s);
            co_->instructions[static_cast<std::size_t>(jmp)].arg =
                static_cast<int32_t>(co_->instructions.size());
        } else {
            int jmp = static_cast<int>(co_->instructions.size());
            co_->emit(Op::JUMP, -1, static_cast<uint16_t>(n.line));
            co_->instructions[static_cast<std::size_t>(jf)].arg =
                static_cast<int32_t>(co_->instructions.size());
            co_->emit(Op::POP, -1, static_cast<uint16_t>(n.line));
            co_->instructions[static_cast<std::size_t>(jmp)].arg =
                static_cast<int32_t>(co_->instructions.size());
        }
    }

    void emit_stmt(const WhileStmt& n) {
        int loop_start = static_cast<int>(co_->instructions.size());
        compile_expr(*n.condition, n.line);
        int jf = static_cast<int>(co_->instructions.size());
        co_->emit(Op::JUMP_IF_FALSE, -1, static_cast<uint16_t>(n.line));
        co_->emit(Op::POP, -1, static_cast<uint16_t>(n.line));
        for (const auto& s : n.body) compile_stmt(*s);
        co_->emit(Op::JUMP, loop_start, static_cast<uint16_t>(n.line));
        co_->instructions[static_cast<std::size_t>(jf)].arg =
            static_cast<int32_t>(co_->instructions.size());
        co_->emit(Op::POP, -1, static_cast<uint16_t>(n.line));
    }

    void emit_stmt(const ForStmt& n) {
        compile_expr(*n.iterable, n.line);
        co_->emit(Op::GET_ITER, -1, static_cast<uint16_t>(n.line));
        int loop_start = static_cast<int>(co_->instructions.size());
        int jf = static_cast<int>(co_->instructions.size());
        co_->emit(Op::FOR_ITER, -1, static_cast<uint16_t>(n.line));
        // ITER_PUSH: slot index (locals) or string_pool (globals)
        if (is_local(n.var)) {
            co_->emit(Op::ITER_PUSH, co_->get_slot(n.var),
                      static_cast<uint16_t>(n.line));
        } else {
            // Module scope: arg = -(string_pool_idx + 1) → negatif sentinel
            int idx = co_->intern(n.var);
            co_->emit(Op::ITER_PUSH, ~idx,
                      static_cast<uint16_t>(n.line));
        }
        for (const auto& s : n.body) compile_stmt(*s);
        co_->emit(Op::JUMP, loop_start, static_cast<uint16_t>(n.line));
        co_->instructions[static_cast<std::size_t>(jf)].arg =
            static_cast<int32_t>(co_->instructions.size());
    }

    void emit_stmt(const MatchStmt& n) {
        compile_expr(*n.value, n.line);
        std::vector<int> end_jumps;
        for (const auto& arm : n.arms) {
            if (!arm.pattern) {
                // wildcard
                co_->emit(Op::POP, -1, static_cast<uint16_t>(n.line));
                for (const auto& s : arm.body) compile_stmt(*s);
                end_jumps.push_back(static_cast<int>(co_->instructions.size()));
                co_->emit(Op::JUMP, -1, static_cast<uint16_t>(n.line));
                break;
            }
            co_->emit(Op::DUP, -1, static_cast<uint16_t>(n.line));
            compile_expr(*arm.pattern, n.line);
            co_->emit(Op::EQ, -1, static_cast<uint16_t>(n.line));
            int jf = static_cast<int>(co_->instructions.size());
            co_->emit(Op::JUMP_IF_FALSE, -1, static_cast<uint16_t>(n.line));
            co_->emit(Op::POP, -1, 0);
            co_->emit(Op::POP, -1, 0);
            for (const auto& s : arm.body) compile_stmt(*s);
            end_jumps.push_back(static_cast<int>(co_->instructions.size()));
            co_->emit(Op::JUMP, -1, static_cast<uint16_t>(n.line));
            co_->instructions[static_cast<std::size_t>(jf)].arg =
                static_cast<int32_t>(co_->instructions.size());
            co_->emit(Op::POP, -1, 0);
        }
        int end = static_cast<int>(co_->instructions.size());
        for (int j : end_jumps)
            co_->instructions[static_cast<std::size_t>(j)].arg =
                static_cast<int32_t>(end);
    }

    void emit_stmt(const TryCatch& n) {
        int setup = static_cast<int>(co_->instructions.size());
        co_->emit(Op::SETUP_EXCEPT, -1, static_cast<uint16_t>(n.line));
        for (const auto& s : n.try_body) compile_stmt(*s);
        co_->emit(Op::POP_EXCEPT, -1, static_cast<uint16_t>(n.line));
        int skip = static_cast<int>(co_->instructions.size());
        co_->emit(Op::JUMP, -1, static_cast<uint16_t>(n.line));
        co_->instructions[static_cast<std::size_t>(setup)].arg =
            static_cast<int32_t>(co_->instructions.size());
        emit_store(n.err_var, n.line);
        for (const auto& s : n.catch_body) compile_stmt(*s);
        co_->instructions[static_cast<std::size_t>(skip)].arg =
            static_cast<int32_t>(co_->instructions.size());
    }

    void emit_stmt(const RaiseStmt& n) {
        compile_expr(*n.value, n.line);
        co_->emit(Op::RAISE, -1, static_cast<uint16_t>(n.line));
    }

    void emit_stmt(const ImportStmt& n) {
        // ImportDesc constant → LOAD_CONST → STORE_NAME
        auto* id = new ImportDesc(false, n.module, "",
                                   n.alias ? *n.alias : "");
        int ci = co_->add_const(Value::make_pointer(id));
        id->release();
        co_->emit(Op::LOAD_CONST, ci, static_cast<uint16_t>(n.line));
        std::string target = n.alias ? *n.alias : n.module;
        // take last component for dotted modules
        auto dot = target.rfind('.');
        if (dot != std::string::npos) target = target.substr(dot + 1);
        co_->emit(Op::STORE_NAME, co_->intern(target),
                  static_cast<uint16_t>(n.line));
    }

    void emit_stmt(const FromImportStmt& n) {
        for (const auto& [sym, alias] : n.names) {
            auto* id = new ImportDesc(true, n.module, sym,
                                       alias ? *alias : "");
            int ci = co_->add_const(Value::make_pointer(id));
            id->release();
            co_->emit(Op::LOAD_CONST, ci, static_cast<uint16_t>(n.line));
            co_->emit(Op::STORE_NAME, co_->intern(alias ? *alias : sym),
                      static_cast<uint16_t>(n.line));
        }
    }

    void emit_stmt(const FnDecl& n) {
        // Nested function declaration inside a function body
        CodeObject* fn_co = compile_fn(n.name, n.params, n.body);
        int ci = co_->add_const(Value::make_pointer(fn_co));
        fn_co->release();
        co_->emit(Op::LOAD_CONST, ci, static_cast<uint16_t>(n.line));
        if (!fn_co->freevars.empty()) {
            co_->emit(Op::MAKE_CLOSURE, -1, static_cast<uint16_t>(n.line));
        } else {
            co_->emit(Op::MAKE_FN, ci, static_cast<uint16_t>(n.line));
        }
        emit_store(n.name, n.line);
    }

    void emit_stmt(const StructDecl&)       { /* global pass'de halloldu */ }
    void emit_stmt(const StructMethodDecl&) { /* global pass'de halloldu */ }

    void emit_stmt(const SpawnStmt& n) {
        // spawn fn(args) → args push, fn push, SPAWN n_args
        if (auto* fc = std::get_if<FnCall>(&n.call->v)) {
            for (const auto& a : fc->args) compile_expr(*a, n.line);
            compile_expr(*fc->callee, n.line);
            co_->emit(Op::SPAWN, static_cast<int>(fc->args.size()),
                      static_cast<uint16_t>(n.line));
        } else {
            compile_expr(*n.call, n.line);
            co_->emit(Op::SPAWN, 0, static_cast<uint16_t>(n.line));
        }
    }

    // ── Expression compiler ───────────────────────────────────────────────────

    void compile_expr(const ExprNode& node, int line = 0) {
        std::visit([&](const auto& n) { emit_expr(n, line); }, node.v);
    }

    template<typename T>
    void emit_expr(const T&, int) {
        throw CompileError("Bilinmeyen ifade türü");
    }

    void emit_expr(const NumberLit& n, int line) {
        Value v = n.is_int ? Value::make_int(n.ival) : Value::make_float(n.value);
        co_->emit(Op::LOAD_CONST, co_->add_const(v),
                  static_cast<uint16_t>(line ? line : n.line));
    }

    void emit_expr(const StrLit& n, int line) {
        int ci = co_->add_const(PolluxString::make(n.value));
        co_->emit(Op::LOAD_CONST, ci,
                  static_cast<uint16_t>(line ? line : n.line));
    }

    void emit_expr(const FStrLit& n, int line) {
        int count = 0;
        for (const auto& part : n.parts) {
            if (part.kind == AstFStrPart::Kind::Lit) {
                int ci = co_->add_const(PolluxString::make(part.text));
                co_->emit(Op::LOAD_CONST, ci, static_cast<uint16_t>(n.line));
            } else {
                // f-string expr parçasını lex+parse+compile et
                try {
                    Lexer inner_lex(part.text);
                    auto inner_toks = inner_lex.tokenize();
                    Parser inner_parser(std::move(inner_toks));
                    auto inner_prog = inner_parser.parse();
                    if (!inner_prog.declarations.empty()) {
                        if (auto* es = std::get_if<ExprStmt>(&inner_prog.declarations[0]->v))
                            compile_expr(*es->expr, n.line);
                        else
                            co_->emit(Op::LOAD_CONST,
                                      co_->add_const(PolluxString::make("{" + part.text + "}")),
                                      static_cast<uint16_t>(n.line));
                    }
                } catch (...) {
                    co_->emit(Op::LOAD_CONST,
                              co_->add_const(PolluxString::make("{" + part.text + "}")),
                              static_cast<uint16_t>(n.line));
                }
            }
            ++count;
        }
        co_->emit(Op::FORMAT_STR, count, static_cast<uint16_t>(n.line));
    }

    void emit_expr(const BoolLit& n, int line) {
        co_->emit(Op::LOAD_CONST, co_->add_const(Value::make_bool(n.value)),
                  static_cast<uint16_t>(line ? line : n.line));
    }

    void emit_expr(const NullLit& n, int line) {
        co_->emit(Op::LOAD_CONST, co_->add_const(Value::make_null()),
                  static_cast<uint16_t>(line ? line : n.line));
    }

    void emit_expr(const ListLit& n, int line) {
        for (const auto& el : n.elements) compile_expr(*el, 0);
        co_->emit(Op::BUILD_LIST, static_cast<int>(n.elements.size()),
                  static_cast<uint16_t>(line ? line : n.line));
    }

    void emit_expr(const MapLit& n, int line) {
        for (const auto& [k, v] : n.pairs) {
            compile_expr(*k, 0); compile_expr(*v, 0);
        }
        co_->emit(Op::BUILD_MAP, static_cast<int>(n.pairs.size()),
                  static_cast<uint16_t>(line ? line : n.line));
    }

    void emit_expr(const Ident& n, int line) {
        emit_load(n.name, line ? line : n.line);
    }

    void emit_expr(const BinOp& n, int line) {
        static const std::unordered_map<std::string, Op> op_map = {
            {"+",Op::ADD},{"-",Op::SUB},{"*",Op::MUL},{"/",Op::DIV},{"%",Op::MOD},
            {"==",Op::EQ},{"!=",Op::NEQ},{"<",Op::LT},{">",Op::GT},
            {"<=",Op::LTE},{">=",Op::GTE},
            {"&",Op::BAND},{"|",Op::BOR},{"^",Op::BXOR},
            {"<<",Op::BLSH},{">>",Op::BRSH},
        };
        int ln = line ? line : n.line;
        if (n.op == "and") {
            compile_expr(*n.left, ln);
            int j = static_cast<int>(co_->instructions.size());
            co_->emit(Op::JUMP_IF_FALSE, -1, static_cast<uint16_t>(ln));
            co_->emit(Op::POP, -1, static_cast<uint16_t>(ln));
            compile_expr(*n.right, ln);
            co_->instructions[static_cast<std::size_t>(j)].arg =
                static_cast<int32_t>(co_->instructions.size());
            return;
        }
        if (n.op == "or") {
            compile_expr(*n.left, ln);
            int j = static_cast<int>(co_->instructions.size());
            co_->emit(Op::JUMP_IF_TRUE, -1, static_cast<uint16_t>(ln));
            co_->emit(Op::POP, -1, static_cast<uint16_t>(ln));
            compile_expr(*n.right, ln);
            co_->instructions[static_cast<std::size_t>(j)].arg =
                static_cast<int32_t>(co_->instructions.size());
            return;
        }
        compile_expr(*n.left, ln);
        compile_expr(*n.right, ln);
        auto it = op_map.find(n.op);
        if (it != op_map.end())
            co_->emit(it->second, -1, static_cast<uint16_t>(ln));
    }

    void emit_expr(const UnaryOp& n, int line) {
        compile_expr(*n.operand, 0);
        static const std::unordered_map<std::string, Op> u_map = {
            {"-",Op::NEG},{"not",Op::NOT},{"~",Op::BINV}
        };
        auto it = u_map.find(n.op);
        if (it != u_map.end())
            co_->emit(it->second, -1, static_cast<uint16_t>(line ? line : n.line));
    }

    void emit_expr(const FnCall& n, int line) {
        // Stack: args..., callee (TOS) → CALL n_args
        for (const auto& a : n.args) compile_expr(*a, 0);
        compile_expr(*n.callee, 0);
        co_->emit(Op::CALL, static_cast<int>(n.args.size()),
                  static_cast<uint16_t>(line ? line : n.line));
    }

    void emit_expr(const MethodCallExpr& n, int line) {
        // Stack: obj, args..., [CALL_METHOD (n_args<<16 | name_idx)]
        compile_expr(*n.obj, 0);
        for (const auto& a : n.args) compile_expr(*a, 0);
        int name_idx = co_->intern(n.method);
        int packed   = (static_cast<int>(n.args.size()) << 16) | name_idx;
        co_->emit(Op::CALL_METHOD, packed,
                  static_cast<uint16_t>(line ? line : n.line));
    }

    void emit_expr(const IndexExpr& n, int line) {
        compile_expr(*n.obj, 0);
        compile_expr(*n.idx, 0);
        co_->emit(Op::LOAD_INDEX, -1,
                  static_cast<uint16_t>(line ? line : n.line));
    }

    void emit_expr(const AttrExpr& n, int line) {
        compile_expr(*n.obj, 0);
        co_->emit(Op::LOAD_ATTR, co_->intern(n.name),
                  static_cast<uint16_t>(line ? line : n.line));
    }

    void emit_expr(const RangeExpr& n, int line) {
        compile_expr(*n.start, 0);
        compile_expr(*n.end, 0);
        if (n.step) {
            compile_expr(*n.step, 0);
        } else {
            co_->emit(Op::LOAD_CONST, co_->add_const(Value::make_int(1)), 0);
        }
        co_->emit(Op::BUILD_RANGE, n.inclusive ? 1 : 0,
                  static_cast<uint16_t>(line ? line : n.line));
    }

    void emit_expr(const LambdaExpr& n, int line) {
        // Lambda body'yi ayrı bir CodeObject olarak derle.
        // Body expression'ı zaten elimizde — nested compile_fn yerine
        // doğrudan mini bir fn_co oluşturuyoruz.
        CodeObject* saved = co_;

        std::vector<std::string> local_names;
        for (const auto& p : n.params) {
            bool dup = false;
            for (const auto& l : local_names) if (l == p) { dup = true; break; }
            if (!dup) local_names.push_back(p);
        }

        auto* lco = new CodeObject("<lambda>", /*is_module=*/false);
        lco->n_locals = static_cast<int>(local_names.size());
        lco->varnames.resize(local_names.size());
        for (std::size_t i = 0; i < local_names.size(); i++) {
            lco->varnames[i]           = local_names[i];
            lco->slot_map[local_names[i]] = static_cast<int>(i);
        }
        for (const auto& p : n.params) lco->params.push_back(p);

        co_ = lco;
        compile_expr(*n.body, n.line);  // body expression
        lco->emit(Op::RETURN, -1, static_cast<uint16_t>(n.line));
        co_ = saved;

        int ci = co_->add_const(Value::make_pointer(lco));
        lco->release();
        co_->emit(Op::LOAD_CONST, ci, static_cast<uint16_t>(line ? line : n.line));
        if (!lco->freevars.empty()) {
            co_->emit(Op::MAKE_CLOSURE, -1,
                      static_cast<uint16_t>(line ? line : n.line));
        } else {
            co_->emit(Op::MAKE_FN, ci,
                      static_cast<uint16_t>(line ? line : n.line));
        }
    }

    void emit_expr(const PipeExpr& n, int line) {
        // left |> right  →  right(left)
        compile_expr(*n.left, 0);
        compile_expr(*n.right, 0);
        co_->emit(Op::CALL, 1, static_cast<uint16_t>(line ? line : n.line));
    }

    void emit_expr(const AwaitExpr& n, int line) {
        compile_expr(*n.value, 0);
        co_->emit(Op::AWAIT, -1, static_cast<uint16_t>(line ? line : n.line));
    }
};
