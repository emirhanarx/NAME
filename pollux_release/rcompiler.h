#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// Pollux v5.4 — rcompiler.h
//
// AST → Register VM bytecode (rop.h formatı).
//
// Mimari:
//   · Değişkenler: slot_map'ten kalıcı register alır (r0..n_locals-1)
//   · Geçici ifadeler: n_locals'tan başlayan temp register'lar
//   · Her emit_expr(node, env) → int (hedef register numarası döner)
//   · Stack VM'den fark: push/pop yok, her işlem register'a yazar
//
// Register allocation:
//   · Sequential (Lua 5 stili): next_temp_ sayacı, expr sonrası geri döner
//   · alloc_temp() → next_temp_++
//   · free_temp(r) → if r >= n_locals: next_temp_--
//
// Mevcut compiler.h (stack VM) korunur — dual mode sayesinde.
// ══════════════════════════════════════════════════════════════════════════════
#include "code_object.h"
#include "rop.h"
#include "ast.h"
#include "lexer.h"
#include "parser.h"
#include "object.h"
#include "value.h"
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <functional>
#include <unordered_set>
#include <functional>
#include <stdexcept>

struct RCompileError : std::runtime_error {
    int line;
    RCompileError(const std::string& msg, int ln = 0)
        : std::runtime_error(msg), line(ln) {}
};

// ── Register Compiler ─────────────────────────────────────────────────────────

class RCompiler {
public:
    // Ana giriş — Program'dan register CodeObject üretir
    static CodeObject* compile(const Program& program) {
        RCompiler c;
        return c.compile_program(program);
    }

    static CodeObject* compile_source(const std::string& src) {
        try {
            auto toks = Lexer(src).tokenize();
            auto prog  = Parser(std::move(toks)).parse();
            return compile(prog);
        } catch (const RCompileError& e) {
            throw;  // already well-formed
        } catch (const LexerError& e) {
            throw RCompileError(e.what());
        } catch (const ParseError& e) {
            throw RCompileError(e.what());
        } catch (const std::bad_variant_access& e) {
            throw RCompileError("internal compiler error: unexpected AST node type");
        } catch (const std::out_of_range& e) {
            throw RCompileError(std::string("internal compiler error: ") + e.what());
        } catch (const std::exception& e) {
            throw RCompileError(std::string("internal compiler error: ") + e.what());
        }
    }

private:
    CodeObject* co_      = nullptr;  // mevcut derlenen CodeObject
    int         n_locals_ = 0;       // kalıcı register sayısı (değişkenler)
    int         next_temp_ = 0;      // sonraki geçici register
    int         peak_temp_ = 0;      // en yüksek kullanılan register + 1 (n_regs için)

    // Closure freevar analizi
    std::vector<std::string>              enclosing_locals_;
    std::vector<std::string>              freevars_;
    std::unordered_map<std::string, int>  freevar_map_;

    // Kaçan (escaped) lokal değişkenler için UpvalueCell register'ları.
    // cell_slot_map_[name] = hücre register numarası (n_locals..n_locals+n_cells-1)
    // temps_base_ = n_locals + n_cells  (temp register'ların başladığı yer)
    std::unordered_map<std::string, int>  cell_slot_map_;
    int                                   temps_base_ = 0;

    // CONST enforcement: `const X = ...` ile tanımlanan isimlerin kümesi.
    // compile_fn'de cell_slot_map_ ile AYNI save/restore deseniyle taşınır
    // — iç içe fonksiyonlar dış scope'un const'larını doğru miras alır,
    // kardeş fonksiyonlar birbirini etkilemez.
    std::unordered_set<std::string>       const_names_;

    // OPT-1: Whether the current module has any function declarations.
    // If true, module locals are also written to globals_ so fns can LOAD_GLOBAL them.
    bool module_has_fns_ = false;
    bool last_expr_has_branch_ = false;
    int  fn_depth_ = 0;  // 0 = module level, >0 = inside function  // disable OPT-2 after AND/OR expressions
    // Break/continue patch stacks (one entry per nested loop)
    struct LoopContext {
        std::vector<int> break_patches;    // JUMP instructions to patch to loop end
        std::vector<int> continue_patches; // JUMP instructions to patch to loop start
        int loop_start = 0;
    };
    std::vector<LoopContext> loop_stack_;

    // ── Register allocation ───────────────────────────────────────────────────

    int alloc_temp() {
        int r = next_temp_++;
        if (r >= RVM_MAX_REGS - 1)
            throw RCompileError("too many temp registers (max 255)");
        if (next_temp_ > peak_temp_) peak_temp_ = next_temp_;
        return r;
    }

    void free_temp(int r) {
        // Sadece son alloc edilen register'ı serbest bırak (LIFO)
        // r < next_temp_-1 ise zaten freed veya permanent local — yoksay
        if (r >= temps_base_ && r == next_temp_ - 1) --next_temp_;
    }

    // Sabit register (değişken slotu) — geri verilmez
    int var_reg(const std::string& name) const {
        auto it = co_->slot_map.find(name);
        if (it != co_->slot_map.end()) return it->second;
        return -1;  // global
    }

    // ── Instruction emission ──────────────────────────────────────────────────

    int emit(ROp op, uint8_t rA, uint8_t rB, uint8_t rC, int line = 0) {
        co_->rinstructions.push_back(rins_ABC(op, rA, rB, rC));
        co_->rlines.push_back(static_cast<uint16_t>(line));
        return static_cast<int>(co_->rinstructions.size()) - 1;
    }

    int emit_Bx(ROp op, uint8_t rA, uint16_t Bx, int line = 0) {
        co_->rinstructions.push_back(rins_ABx(op, rA, Bx));
        co_->rlines.push_back(static_cast<uint16_t>(line));
        return static_cast<int>(co_->rinstructions.size()) - 1;
    }

    int emit_J(ROp op, uint8_t rA, int sBx, int line = 0) {
        co_->rinstructions.push_back(rins_AsBx(op, rA, sBx));
        co_->rlines.push_back(static_cast<uint16_t>(line));
        return static_cast<int>(co_->rinstructions.size()) - 1;
    }

    void patch(int idx, int sBx) {
        auto ins = co_->rinstructions[static_cast<std::size_t>(idx)];
        co_->rinstructions[static_cast<std::size_t>(idx)] =
            rins_AsBx(rins_op(ins), rins_rA(ins), sBx);
    }

    int here() const { return static_cast<int>(co_->rinstructions.size()); }
    int K(Value v)   { return co_->add_const(v); }
    int S(const std::string& s) { return static_cast<int>(co_->intern(s)); }
    // G(name): assign/lookup global integer index for LOAD_GLOBAL/STORE_GLOBAL.
    // Unlike S() (string pool), G() indices are shared across all CodeObjects in a module.
    // G() reverted to S() — global index resolution uses string pool for now
    int G(const std::string& name) { return S(name); }

    // ── Locals collection (collect_locals from compiler.h — reimplemented) ────

    static std::vector<std::string> collect_locals(const std::vector<Param>& params,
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

    // ── Escaped local tespiti ─────────────────────────────────────────────────
    // my_locals içindeki hangi değişkenlerin nested fn'ler tarafından capture
    // edildiğini bulur. Bunlar için UpvalueCell oluşturulacak.
    std::vector<std::string> find_escaped_locals(
        const StmtList& body,
        const std::vector<std::string>& my_locals)
    {
        std::vector<std::string> escaped;
        auto add = [&](const std::string& n) {
            for (auto& e : escaped) if (e == n) return;
            escaped.push_back(n);
        };

        std::function<void(const StmtList&)> scan = [&](const StmtList& stmts) {
            for (auto& sp : stmts) {
                std::visit([&](const auto& nd) {
                    using T = std::decay_t<decltype(nd)>;
                    if constexpr (std::is_same_v<T, FnDecl>) {
                        // Bu nested fn'in my_locals'tan kaç değişkeni aldığını bul
                        auto fn_locals = collect_locals(nd.params, nd.body);
                        std::vector<std::string> fvs;
                        collect_freevar_names(nd.body, fn_locals, my_locals, fvs);
                        for (auto& fv : fvs) add(fv);
                        // fn gövdesine inme — kendi scope'u
                    } else {
                        if constexpr (std::is_same_v<T, IfStmt>)
                            { scan(nd.body); scan(nd.else_body); }
                        if constexpr (std::is_same_v<T, WhileStmt>) scan(nd.body);
                        if constexpr (std::is_same_v<T, ForStmt>)   scan(nd.body);
                        if constexpr (std::is_same_v<T, TryCatch>)
                            { scan(nd.try_body); scan(nd.catch_body); }
                        if constexpr (std::is_same_v<T, MatchStmt>)
                            for (auto& arm : nd.arms) scan(arm.body);
                        // Lambda expression'larda captured variables
                        auto scan_expr_lambda = [&](const ExprNode& expr) {
                            std::function<void(const ExprNode&)> se = [&](const ExprNode& e) {
                                std::visit([&](const auto& en) {
                                    using ET = std::decay_t<decltype(en)>;
                                    if constexpr (std::is_same_v<ET, LambdaExpr>) {
                                        std::vector<std::string> lp;
                                        for (auto& p : en.params) lp.push_back(p);
                                        std::function<void(const ExprNode&)> fi = [&](const ExprNode& ie) {
                                            std::visit([&](const auto& in) {
                                                using IT = std::decay_t<decltype(in)>;
                                                if constexpr (std::is_same_v<IT, Ident>) {
                                                    bool isp = false;
                                                    for (auto& p : lp) if (p==in.name){isp=true;break;}
                                                    if (!isp) for (auto& ml : my_locals) if (ml==in.name){add(in.name);break;}
                                                }
                                                if constexpr (std::is_same_v<IT, BinOp>)  {fi(*in.left);fi(*in.right);}
                                                if constexpr (std::is_same_v<IT, UnaryOp>) fi(*in.operand);
                                                if constexpr (std::is_same_v<IT, FnCall>)  {fi(*in.callee);for(auto&a:in.args)fi(*a);}
                                            }, ie.v);
                                        };
                                        if (!en.is_block && en.body) fi(*en.body);
                                    }
                                    if constexpr (std::is_same_v<ET, BinOp>)  {se(*en.left);se(*en.right);}
                                    if constexpr (std::is_same_v<ET, UnaryOp>) se(*en.operand);
                                    if constexpr (std::is_same_v<ET, FnCall>)  {se(*en.callee);for(auto&a:en.args)se(*a);}
                                }, e.v);
                            };
                            se(expr);
                        };
                        if constexpr (std::is_same_v<T, ReturnStmt>) { if (nd.value) scan_expr_lambda(*nd.value); }
                        if constexpr (std::is_same_v<T, LetStmt>)    scan_expr_lambda(*nd.value);
                        if constexpr (std::is_same_v<T, ExprStmt>)   scan_expr_lambda(*nd.expr);
                    }
                }, sp->v);
            }
        };
        scan(body);
        return escaped;
    }

    // ── Freevar analizi ───────────────────────────────────────────────────────
    // AST'yi dolaşarak hangi değişkenlerin bu fn'de local olmadığını bul
    static void collect_freevar_names(const StmtList& body,
                                      const std::vector<std::string>& locals,
                                      const std::vector<std::string>& outer_scope,
                                      std::vector<std::string>& out,
                                      const std::unordered_set<std::string>* globals_only = nullptr) {
        // globals_only: names that live ONLY in globals_ (not in a register).
        // These should NOT be captured as upvalues — use LOAD_GLOBAL instead.
        auto is_local = [&](const std::string& n) {
            for (auto& l : locals) if (l == n) return true;
            return false;
        };
        auto is_outer = [&](const std::string& n) {
            for (auto& o : outer_scope) if (o == n) return true;
            return false;
        };
        auto is_global_only = [&](const std::string& n) {
            return globals_only && globals_only->count(n) > 0;
        };
        auto add_fv = [&](const std::string& n) {
            if (is_outer(n) && !is_local(n) && !is_global_only(n)) {
                for (auto& f : out) if (f == n) return;
                out.push_back(n);
            }
        };

        std::function<void(const ExprNode&)> walk_expr = [&](const ExprNode& e) {
            std::visit([&](const auto& n) {
                using T = std::decay_t<decltype(n)>;
                if constexpr (std::is_same_v<T, Ident>)      add_fv(n.name);
                if constexpr (std::is_same_v<T, BinOp>)      { walk_expr(*n.left); walk_expr(*n.right); }
                if constexpr (std::is_same_v<T, UnaryOp>)    walk_expr(*n.operand);
                if constexpr (std::is_same_v<T, FnCall>)     { walk_expr(*n.callee); for (auto& a : n.args) walk_expr(*a); }
                if constexpr (std::is_same_v<T, MethodCallExpr>) { walk_expr(*n.obj); for (auto& a : n.args) walk_expr(*a); }
                if constexpr (std::is_same_v<T, AttrExpr>)   walk_expr(*n.obj);
                if constexpr (std::is_same_v<T, IndexExpr>)  { walk_expr(*n.obj); walk_expr(*n.idx); }
                if constexpr (std::is_same_v<T, ListLit>)    for (auto& el : n.elements) walk_expr(*el);
                if constexpr (std::is_same_v<T, PipeExpr>)   { walk_expr(*n.left); walk_expr(*n.right); }
            }, e.v);
        };
        std::function<void(const StmtList&)> walk = [&](const StmtList& stmts) {
            for (auto& sp : stmts) {
                std::visit([&](const auto& n) {
                    using T = std::decay_t<decltype(n)>;
                    if constexpr (std::is_same_v<T, ExprStmt>)   walk_expr(*n.expr);
                    if constexpr (std::is_same_v<T, PrintStmt>)  walk_expr(*n.value);
                    if constexpr (std::is_same_v<T, ReturnStmt>) { if (n.value) walk_expr(*n.value); }
                    if constexpr (std::is_same_v<T, LetStmt>)    walk_expr(*n.value);
                    if constexpr (std::is_same_v<T, AssignStmt>) { walk_expr(*n.target); walk_expr(*n.value); }
                    if constexpr (std::is_same_v<T, IfStmt>)     { walk_expr(*n.condition); walk(n.body); walk(n.else_body); }
                    if constexpr (std::is_same_v<T, WhileStmt>)  { walk_expr(*n.condition); walk(n.body); }
                    if constexpr (std::is_same_v<T, ForStmt>)    { walk_expr(*n.iterable); walk(n.body); }
                    if constexpr (std::is_same_v<T, RaiseStmt>)  walk_expr(*n.value);
                    if constexpr (std::is_same_v<T, TryCatch>)   { walk(n.try_body); walk(n.catch_body); }
                    if constexpr (std::is_same_v<T, FnDecl>) {
                        // Nested fn'in TÜM transitive freevar ihtiyacını bul
                        // (kendi torunları dahil) — böylece 2+ seviyeli
                        // (transitive) capture doğru çalışır. Örnek:
                        // outer(a){ middle(b){ inner(c){ ret a+b+c } } } —
                        // inner `a`ya ihtiyaç duyuyor; middle bunu KENDİ
                        // freevar'ı olarak almalı ki outer'dan alıp inner'a
                        // aktarabilsin (pass-through upvalue). emit_load_var
                        // zaten "kendi upvalue'um" durumunu doğru ele alıyor
                        // (LOAD_UPVAL emit ediyor) — eksik olan tek şey bu
                        // transitive keşifti. (Bulundu: bkz. BUG_REPORT.md
                        // kök neden #5.)
                        auto nested_locals = collect_locals(n.params, n.body);
                        std::vector<std::string> merged_outer = locals;
                        merged_outer.insert(merged_outer.end(),
                                             outer_scope.begin(), outer_scope.end());
                        std::vector<std::string> nested_fvs;
                        collect_freevar_names(n.body, nested_locals, merged_outer,
                                               nested_fvs, globals_only);
                        for (auto& fv : nested_fvs) add_fv(fv);
                    }
                }, sp->v);
            }
        };
        walk(body);
    }

    // ── Fonksiyon derleyici ───────────────────────────────────────────────────

    // compile_fn: fnbody'yi derler, gerekirse Closure vs CodeObject döndürür
    // has_freevars çıktısı: caller MAKE_CLOSURE mu yoksa MAKE_FN mi emit edeceğini söyler
    CodeObject* compile_fn(const std::string& name,
                            const std::vector<Param>& params,
                            const StmtList& body,
                            bool* has_freevars_out = nullptr) {
        fn_depth_++;
        struct FnDepthGuard { int& d; ~FnDepthGuard(){ d--; } } _guard{fn_depth_};
        // ── State kaydet ──────────────────────────────────────────────────────
        CodeObject* saved_co    = co_;
        int         saved_nl    = n_locals_;
        int         saved_temp  = next_temp_;
        int         saved_peak  = peak_temp_;
        int         saved_tbase = temps_base_;
        auto        saved_fvmap = freevar_map_;
        auto        saved_fvs   = freevars_;
        auto        saved_enc   = enclosing_locals_;
        auto        saved_cmap  = cell_slot_map_;
        auto        saved_const = const_names_;

        // ── Locals ve escaped vars ────────────────────────────────────────────
        auto locals  = collect_locals(params, body);
        int  n_local = static_cast<int>(locals.size());

        // Hangi locals'lar nested fn'ler tarafından capture ediliyor?
        // Bunlar için UpvalueCell oluşturulacak.
        auto escaped = find_escaped_locals(body, locals);

        // Cell register'ları: n_local .. n_local+n_escaped-1  (kalıcı, free edilmez)
        cell_slot_map_.clear();
        for (int i = 0; i < static_cast<int>(escaped.size()); i++)
            cell_slot_map_[escaped[static_cast<std::size_t>(i)]] = n_local + i;

        // Temp register'lar cell'lerden sonra başlar
        int n_cells   = static_cast<int>(escaped.size());
        temps_base_   = n_local + n_cells;

        // ── Freevar analizi (bu fn'in kendi upvalue'ları) ─────────────────────
        std::vector<std::string> outer_scope = enclosing_locals_;
        for (auto& l : (saved_co ? saved_co->varnames : std::vector<std::string>{}))
            outer_scope.push_back(l);

        std::vector<std::string> fvs;
        std::unordered_set<std::string> globals_only_set;
        collect_freevar_names(body, locals, outer_scope, fvs, &globals_only_set);

        // ── CodeObject oluştur ────────────────────────────────────────────────
        auto* fn_co = new CodeObject(name, false);
        fn_co->is_register_vm = true;
        fn_co->n_locals = n_local;
        fn_co->n_regs   = temps_base_;
        fn_co->varnames.resize(static_cast<std::size_t>(n_local));
        for (int i = 0; i < n_local; i++) {
            fn_co->varnames[static_cast<std::size_t>(i)]   = locals[static_cast<std::size_t>(i)];
            fn_co->slot_map[locals[static_cast<std::size_t>(i)]] = i;
        }
        for (const auto& p : params) fn_co->params.push_back(p.name);
        fn_co->freevars = fvs;

        // ── Compiler state güncelle ───────────────────────────────────────────
        freevar_map_.clear();
        freevars_.clear();
        for (int i = 0; i < static_cast<int>(fvs.size()); i++) {
            freevar_map_[fvs[static_cast<std::size_t>(i)]] = i;
            freevars_.push_back(fvs[static_cast<std::size_t>(i)]);
        }
        enclosing_locals_ = outer_scope;
        for (auto& l : locals) enclosing_locals_.push_back(l);

        co_        = fn_co;
        n_locals_  = n_local;
        next_temp_ = temps_base_;
        peak_temp_ = temps_base_;

        // ── Escaped param'lar için hücre oluştur ─────────────────────────────
        // Parametreler r0..n_params-1'de gelir.
        // Escaped ise: MAKE_CELL cell_reg, param_reg
        for (int i = 0; i < static_cast<int>(params.size()); i++) {
            auto cit = cell_slot_map_.find(params[static_cast<std::size_t>(i)].name);
            if (cit != cell_slot_map_.end()) {
                emit(ROp::MAKE_CELL,
                     static_cast<uint8_t>(cit->second),
                     static_cast<uint8_t>(i), 0, 0);
            }
        }

        // ── Gövdeyi derle ────────────────────────────────────────────────────
        for (const auto& sp : body) compile_stmt(*sp);
        emit(ROp::RETURN_NULL, 0, 0, 0);

        // ── Peephole optimization ─────────────────────────────────────────────
        peephole(fn_co);

        fn_co->n_regs = peak_temp_;

        // ── IC pre-sizing ─────────────────────────────────────────────────────
        // CALL instruction sayısı kadar IC slot'u şimdiden ayır.
        // Lazy resize overhead'ini ortadan kaldırır.
        // IC sized to instruction count so ci=ip-1 always indexes correctly
        {
            std::size_t n_ins = fn_co->rinstructions.size();
            if (n_ins > 0) {
                fn_co->call_ic_.assign(n_ins, nullptr);
                fn_co->call_ico_.assign(n_ins, nullptr);
                fn_co->call_icl_.assign(n_ins, nullptr);
                // nparams/nregs not pre-sized here (lazy)
            }
        }

        if (has_freevars_out) *has_freevars_out = !fvs.empty();

        // ── State geri yükle ─────────────────────────────────────────────────
        co_           = saved_co;
        n_locals_     = saved_nl;
        next_temp_    = saved_temp;
        peak_temp_    = saved_peak;
        temps_base_   = saved_tbase;
        freevar_map_  = saved_fvmap;
        freevars_     = saved_fvs;
        enclosing_locals_ = saved_enc;
        cell_slot_map_= saved_cmap;
        const_names_  = saved_const;

        return fn_co;
    }

    // ── Program derleyici ─────────────────────────────────────────────────────

    CodeObject* compile_program(const Program& program) {
        auto* root = new CodeObject("<module>", true);
        root->is_register_vm = true;
        root->n_locals = 0;
        root->n_regs   = 0;

        co_           = root;
        n_locals_     = 0;
        next_temp_    = 0;
        peak_temp_    = 0;
        temps_base_   = 0;
        cell_slot_map_.clear();

        // OPT-1: Collect module-level let/mut locals → register slots
        // Only LetStmt, ForStmt vars, TryCatch err_vars — NOT FnDecl names.
        // Functions stay in globals_ so inner functions can find them via LOAD_GLOBAL.
        {
            std::vector<std::string> mod_locals;
            auto add_local = [&](const std::string& n) {
                for (const auto& s : mod_locals) if (s == n) return;
                mod_locals.push_back(n);
            };
            std::function<void(const StmtList&)> walk_lets = [&](const StmtList& stmts){
                for (const auto& sp : stmts) {
                    std::visit([&](const auto& n) {
                        using T = std::decay_t<decltype(n)>;
                        if constexpr (std::is_same_v<T, LetStmt>)   add_local(n.name);
                        if constexpr (std::is_same_v<T, ForStmt>)  { add_local(n.var); walk_lets(n.body); }
                        if constexpr (std::is_same_v<T, WhileStmt>)  walk_lets(n.body);
                        if constexpr (std::is_same_v<T, IfStmt>)   { walk_lets(n.body); walk_lets(n.else_body); }
                        if constexpr (std::is_same_v<T, TryCatch>)  { walk_lets(n.try_body); add_local(n.err_var); walk_lets(n.catch_body); }
                        if constexpr (std::is_same_v<T, MatchStmt>) { for (const auto& arm : n.arms) walk_lets(arm.body); }
                    }, sp->v);
                }
            };
            walk_lets(program.declarations);
            // Detect which module locals are captured (escaped) by inner functions.
            // Escaped vars CANNOT use the register optimization because:
            //   Pass 1 emits fn closures (MAKE_CLOSURE+CAPTURE) before
            //   Pass 3 emits MAKE_CELL — ordering would leave the cell uninitialized.
            // Solution: escaped vars stay in globals_ only (old behavior, correct).
            // Non-escaped vars get register slots (OPT-1 speedup).
            auto escaped = find_escaped_locals(program.declarations, mod_locals);
            std::unordered_set<std::string> escaped_set(escaped.begin(), escaped.end());

            // Only assign register slots to non-escaped locals
            int slot_idx = 0;
            for (const auto& name : mod_locals) {
                if (escaped_set.count(name) == 0) {
                    root->slot_map[name] = slot_idx;
                    root->varnames.push_back(name);
                    slot_idx++;
                }
                // escaped vars intentionally excluded — they stay in globals_
            }
            int n_local = slot_idx;

            // No cell_slot_map_ for module scope — escaped vars use globals_
            cell_slot_map_.clear();

            n_locals_   = n_local;
            temps_base_ = n_local;
            next_temp_  = temps_base_;
            peak_temp_  = temps_base_;
            root->n_locals = n_local;
        }

        // OPT-1: detect which module locals are accessed by inner fns (escape analysis)
        // Only escaped locals need STORE_GLOBAL double-write + LOAD_GLOBAL read.
        // Non-escaped locals stay register-only even when fns exist.
        module_has_fns_ = false;
        {
            // Collect all module-level local names
            std::unordered_set<std::string> module_local_names;
            for (const auto& [nm, _] : co_->slot_map)
                module_local_names.insert(nm);

            // Walk all inner fn bodies and check if they reference module locals
            // via free variables (LOAD_GLOBAL of a name that is a module local)
            std::function<bool(const std::vector<StmtPtr>&)> fns_capture_locals;
            fns_capture_locals = [&](const std::vector<StmtPtr>& stmts) -> bool {
                for (auto& sp : stmts) {
                    if (auto* fd = std::get_if<FnDecl>(&sp->v)) {
                        // Check if this fn's body uses any module local by name
                        // Convert Param vector to string vector for find_escaped_locals
                        std::vector<std::string> pnames;
                        for (auto& p : fd->params) pnames.push_back(p.name);
                        auto escaped = find_escaped_locals(fd->body, pnames);
                        for (auto& e : escaped)
                            if (module_local_names.count(e)) return true;
                        // Also recurse into nested fns
                        if (fns_capture_locals(fd->body)) return true;
                    }
                }
                return false;
            };
            module_has_fns_ = fns_capture_locals(program.declarations);
        }

        // Pass 0: struct tanımları
        for (const auto& sp : program.declarations) {
            if (auto* sd = std::get_if<StructDecl>(&sp->v))
                compile_struct_decl(*sd);
        }

        // Pass 1: fn tanımları (globals'a STORE_GLOBAL)
        for (const auto& sp : program.declarations) {
            if (auto* fn = std::get_if<FnDecl>(&sp->v))
                compile_fn_to_global(*fn);
        }

        // Pass 2: struct metodları
        for (const auto& sp : program.declarations) {
            if (auto* smd = std::get_if<StructMethodDecl>(&sp->v))
                compile_struct_method(*smd);
        }

        // Pass 3: gövde (fn/struct/method olmayan)
        for (const auto& sp : program.declarations) {
            bool skip = std::visit([](const auto& n) -> bool {
                using T = std::decay_t<decltype(n)>;
                return std::is_same_v<T, FnDecl> ||
                       std::is_same_v<T, StructDecl> ||
                       std::is_same_v<T, StructMethodDecl>;
            }, sp->v);
            if (!skip) compile_stmt(*sp);
        }

        emit(ROp::RETURN_NULL, 0, 0, 0);
        root->n_regs = peak_temp_;
        return root;
    }

    // ── Upvalue capture emission ───────────────────────────────────────────────
    // MAKE_CLOSURE'dan sonra her freevar için bir CALL_UPVAL yerine
    // doğrudan register'dan upvalue dolduruyoruz.
    // Strateji: MAKE_CLOSURE r_closure, Kx oluşturduktan sonra
    // her freevar için LOAD_GLOBAL (veya local) + NativeFn injection
    // VM'de MAKE_CLOSURE sonrası upvalues doldurulmalı.
    //
    // Basit yaklaşım: Closure'ı oluştururken freevar değerlerini
    // parent frame'deki register'lardan okuyup upvalues'a inject et.
    // Bunun için yeni ROp::CAPTURE instruction kullanılacak.
    //
    // CAPTURE encoding (ABC):
    //   rA = closure register
    //   rB = source register (parent frame'deki değer)
    //   rC = upvalue index

    // ── Peephole optimizer ───────────────────────────────────────────────────
    //
    // Çok geçişli peephole: MOVE rV, rD → önceki instruction'ın dest'ini rD→rV çevir.
    // NOP compaction ile gereksiz MOVE'ları ve boşlukları temizle.
    //
    // Kısıtlar:
    //   · rD = temp register (>= n_locals)
    //   · Önceki instruction rD'yi dest olarak üretmeli
    //   · rD MOVE'dan sonra kullanılmamalı
    //   · Önceki instruction CALL, JUMP vs değil
    static void peephole(CodeObject* co) {
        auto& ins = co->rinstructions;
        auto& lns = co->rlines;
        int   n   = static_cast<int>(ins.size());
        int   nloc = co->n_locals;

        if (n < 2) return;

        // rA alanını yeniden yaz (instruction'ın dest registerını değiştir)
        auto set_rA = [](uint32_t instr, uint8_t new_rA) -> uint32_t {
            return (instr & 0xFF00FFFF) | (static_cast<uint32_t>(new_rA) << 16);
        };

        // Belirli bir register'ın [from_idx, to_idx) aralığında kaynak olarak
        // kullanılıp kullanılmadığını kontrol et.
        // Eğer o register overwrite edilirse false döner (artık canlı değil).
        auto reg_read_in = [&](int from_idx, int to_idx, uint8_t reg) -> bool {
            for (int j = from_idx; j < to_idx && j < n; j++) {
                uint32_t instr = ins[static_cast<std::size_t>(j)];
                ROp op = rins_op(instr);
                if (op == ROp::NOP) continue;
                uint8_t rA = rins_rA(instr);
                uint8_t rB = rins_rB(instr);
                uint8_t rC = rins_rC(instr);

                // rA okuma (bazı opcode'larda rA kaynak da)
                switch (op) {
                // ABx format: rB ve rC register değil — sadece rA yazar, okuma yok
                case ROp::LOAD_K: case ROp::LOAD_GLOBAL: case ROp::MAKE_FN:
                case ROp::MAKE_CLOSURE: case ROp::IMPORT: case ROp::IMPORT_FROM:
                    // Bu instruction'lar rB/rC'yi register olarak kullanmaz
                    break;  // sadece rA yazılır, ileride overwrite check yapılır
                case ROp::STORE_GLOBAL: case ROp::RETURN: case ROp::PRINT:
                case ROp::RAISE: case ROp::STORE_UPVAL:
                    if (rA == reg) return true;
                    break;
                case ROp::STORE_ATTR: case ROp::CELL_SET:
                    if (rA == reg || rB == reg) return true;
                    break;
                case ROp::STORE_INDEX:
                    if (rA == reg || rB == reg || rC == reg) return true;
                    break;
                case ROp::CALL:
                    if (rA == reg) return true;
                    for (int k = 0; k < static_cast<int>(rC); k++)
                        if (rB + k == reg) return true;
                    break;
                case ROp::TAIL_CALL:
                    if (rA == reg) return true;
                    for (int k = 0; k < static_cast<int>(rC); k++)
                        if (rB + k == reg) return true;
                    break;
                case ROp::SELF_TAIL_CALL:
                    for (int k = 0; k < static_cast<int>(rC); k++)
                        if (rB + k == reg) return true;
                    break;
                case ROp::BUILD_LIST:
                    for (int k = 0; k < static_cast<int>(rC); k++)
                        if (rB + k == reg) return true;
                    break;
                case ROp::BUILD_MAP:
                    for (int k = 0; k < static_cast<int>(rC) * 2; k++)
                        if (rB + k == reg) return true;
                    break;
                case ROp::CAPTURE:
                    if (rA == reg || rB == reg) return true;
                    break;
                default:
                    if (rB == reg || rC == reg) return true;
                    break;
                }

                // rA yazılıyorsa reg artık canlı değil
                switch (op) {
                case ROp::STORE_GLOBAL: case ROp::STORE_ATTR: case ROp::STORE_INDEX:
                case ROp::STORE_UPVAL: case ROp::CELL_SET:
                case ROp::RETURN: case ROp::RETURN_NULL: case ROp::PRINT:
                case ROp::RAISE: case ROp::SELF_TAIL_CALL: case ROp::TAIL_CALL:
                case ROp::JUMP: case ROp::JUMP_IF_FALSE: case ROp::JUMP_IF_TRUE:
                case ROp::NOP:
                    break;
                default:
                    if (rA == reg) return false; // overwritten
                    break;
                }
            }
            return false;
        };

        // ABx formatlarda rB/rC register değil (sabit index)
        auto is_abx = [](ROp op) -> bool {
            switch (op) {
            case ROp::LOAD_K: case ROp::LOAD_GLOBAL: case ROp::STORE_GLOBAL:
            case ROp::MAKE_FN: case ROp::MAKE_CLOSURE: case ROp::IMPORT:
            case ROp::IMPORT_FROM: case ROp::SETUP_EXCEPT:
            case ROp::JUMP: case ROp::JUMP_IF_FALSE: case ROp::JUMP_IF_TRUE:
            case ROp::LOAD_ATTR: case ROp::STORE_ATTR:
                return true;
            default: return false;
            }
        };

        // ALU (2-operand): rV = rV op x formu güvenli (okuma önce, yazma sonra)
        auto is_alu = [](ROp op) -> bool {
            switch (op) {
            case ROp::ADD: case ROp::SUB: case ROp::MUL: case ROp::DIV: case ROp::MOD:
            case ROp::BAND: case ROp::BOR: case ROp::BXOR: case ROp::BLSH: case ROp::BRSH:
            case ROp::EQ: case ROp::NEQ: case ROp::LT: case ROp::GT: case ROp::LTE: case ROp::GTE:
                return true;
            default: return false;
            }
        };

        // ── Çok geçişli MOVE eleme ────────────────────────────────────────────
        bool changed = true;
        while (changed) {
            changed = false;
            for (int i = 1; i < n; i++) {
                uint32_t mv = ins[static_cast<std::size_t>(i)];
                if (rins_op(mv) != ROp::MOVE) continue;
                uint8_t rV = rins_rA(mv);   // hedef
                uint8_t rD = rins_rB(mv);   // kaynak (geçici)
                if (rins_rC(mv) != 0) continue;

                // rD temp mi?
                if (rD < static_cast<uint8_t>(nloc)) continue;

                // Önceki non-NOP instruction'ı bul
                int pi = i - 1;
                while (pi >= 0 && rins_op(ins[static_cast<std::size_t>(pi)]) == ROp::NOP) --pi;
                if (pi < 0) continue;

                uint32_t prev   = ins[static_cast<std::size_t>(pi)];
                ROp      pop    = rins_op(prev);

                // Önceki instruction rD'yi üretmeli
                if (rins_rA(prev) != rD) continue;

                // Yazma-yapamayan instruction'lar
                switch (pop) {
                case ROp::STORE_GLOBAL: case ROp::STORE_ATTR: case ROp::STORE_INDEX:
                case ROp::STORE_UPVAL: case ROp::CELL_SET:
                case ROp::RETURN: case ROp::RETURN_NULL: case ROp::PRINT: case ROp::RAISE:
                case ROp::SELF_TAIL_CALL: case ROp::TAIL_CALL:
                case ROp::NOP: case ROp::JUMP: case ROp::JUMP_IF_FALSE: case ROp::JUMP_IF_TRUE:
                case ROp::CALL:    // CALL: rA hem callee hem return dest — değiştirme
                case ROp::CAPTURE: // CAPTURE: rA = closure (read), rA yazmıyor
                    continue;
                default: break;
                }

                // pi+1..i-1 arasında rD kullanımı (NOP atla)
                if (reg_read_in(pi + 1, i, rD)) continue;

                // MOVE'dan sonra rD kullanımı
                if (reg_read_in(i + 1, n, rD)) continue;

                // rV, prev'in kaynağıysa kontrol
                if (!is_abx(pop)) {
                    uint8_t pB = rins_rB(prev), pC = rins_rC(prev);
                    bool rv_src = (pB == rV || pC == rV);
                    if (rv_src) {
                        if (!is_alu(pop)) continue;   // güvensiz
                        if (rV == rD) continue;        // dest=src döngüsü
                    }
                }

                // Uygula: prev'in rA'sını rD → rV, MOVE → NOP
                ins[static_cast<std::size_t>(pi)] = set_rA(prev, rV);
                ins[static_cast<std::size_t>(i)]  = rins_ABC(ROp::NOP, 0, 0, 0);
                changed = true;
            }
        }

        // ── NOP compaction ────────────────────────────────────────────────────
        // old_ip → new_ip haritası
        std::vector<int> ip_map(static_cast<std::size_t>(n + 1), 0);
        int new_ip = 0;
        for (int i = 0; i < n; i++) {
            ip_map[static_cast<std::size_t>(i)] = new_ip;
            if (rins_op(ins[static_cast<std::size_t>(i)]) != ROp::NOP) ++new_ip;
        }
        ip_map[static_cast<std::size_t>(n)] = new_ip;

        // Jump offset'lerini güncelle (NOP silinmeden önce)
        for (int i = 0; i < n; i++) {
            if (rins_op(ins[static_cast<std::size_t>(i)]) == ROp::NOP) continue;
            ROp op = rins_op(ins[static_cast<std::size_t>(i)]);
            switch (op) {
            case ROp::JUMP:
            case ROp::JUMP_IF_FALSE:
            case ROp::JUMP_IF_TRUE:
            case ROp::SETUP_EXCEPT: {
                int sBx_old    = rins_sBx(ins[static_cast<std::size_t>(i)]);
                int target_old = i + 1 + sBx_old;
                if (target_old < 0)  target_old = 0;
                if (target_old > n)  target_old = n;
                int new_i      = ip_map[static_cast<std::size_t>(i)];
                int target_new = ip_map[static_cast<std::size_t>(target_old)];
                int sBx_new    = target_new - (new_i + 1);
                uint8_t rA     = rins_rA(ins[static_cast<std::size_t>(i)]);
                ins[static_cast<std::size_t>(i)] = rins_AsBx(op, rA, sBx_new);
                break;
            }
            case ROp::ITER_NEXT: {
                int off_old    = static_cast<int>(rins_rC(ins[static_cast<std::size_t>(i)]));
                int target_old = i + 1 + off_old;
                if (target_old > n) target_old = n;
                int new_i      = ip_map[static_cast<std::size_t>(i)];
                int target_new = ip_map[static_cast<std::size_t>(target_old)];
                int off_new    = target_new - (new_i + 1);
                if (off_new < 0) off_new = 0;
                uint8_t ra = rins_rA(ins[static_cast<std::size_t>(i)]);
                uint8_t rb = rins_rB(ins[static_cast<std::size_t>(i)]);
                ins[static_cast<std::size_t>(i)] = rins_ABC(ROp::ITER_NEXT, ra, rb,
                    static_cast<uint8_t>(off_new));
                break;
            }
            default: break;
            }
        }

        // NOP'ları sil
        std::vector<uint32_t> new_ins;
        std::vector<uint16_t> new_lns;
        new_ins.reserve(static_cast<std::size_t>(n));
        new_lns.reserve(static_cast<std::size_t>(n));
        for (int i = 0; i < n; i++) {
            if (rins_op(ins[static_cast<std::size_t>(i)]) != ROp::NOP) {
                new_ins.push_back(ins[static_cast<std::size_t>(i)]);
                new_lns.push_back(i < static_cast<int>(lns.size())
                    ? lns[static_cast<std::size_t>(i)] : 0);
            }
        }
        ins = std::move(new_ins);
        lns = std::move(new_lns);
    }

    void emit_upvalue_captures(int closure_r, const std::vector<std::string>& fvs, int line) {
        for (int i = 0; i < static_cast<int>(fvs.size()); i++) {
            const std::string& fv_name = fvs[static_cast<std::size_t>(i)];

            // Eğer dıştaki fn'de bu değişken bir cell register'ındaysa,
            // hücrenin kendisini (pointer) geç — CELL_GET değil.
            auto cit = cell_slot_map_.find(fv_name);
            if (cit != cell_slot_map_.end()) {
                // CAPTURE closure_r, cell_reg, i → closure.upvalues[i] = cell pointer
                emit(ROp::CAPTURE,
                     static_cast<uint8_t>(closure_r),
                     static_cast<uint8_t>(cit->second),
                     static_cast<uint8_t>(i), line);
            } else {
                // Değişken bu fn'de plain local veya global — değeri kopyala
                int src = emit_load_var(fv_name, line);
                emit(ROp::CAPTURE,
                     static_cast<uint8_t>(closure_r),
                     static_cast<uint8_t>(src),
                     static_cast<uint8_t>(i), line);
                free_temp(src);
            }
        }
    }

    void compile_struct_decl(const StructDecl& sd) {
        auto* sdef = new StructDef(sd.name, sd.fields);
        int ci = co_->add_const(Value::make_pointer(sdef));
        sdef->release();
        int r = alloc_temp();
        emit_Bx(ROp::LOAD_K, static_cast<uint8_t>(r), static_cast<uint16_t>(ci), sd.line);
        emit_Bx(ROp::STORE_GLOBAL, static_cast<uint8_t>(r),
                static_cast<uint16_t>(G(sd.name)), sd.line);
        free_temp(r);
    }

    void compile_fn_to_global(const FnDecl& fn) {
        bool has_fvs = false;
        CodeObject* fn_co = compile_fn(fn.name, fn.params, fn.body, &has_fvs);
        std::vector<std::string> fvs = fn_co->freevars;
        int ci = co_->add_const(Value::make_pointer(fn_co));
        fn_co->release();

        // If fn is not capture-escaped, keep it in a register (fast RGET access).
        // Otherwise fall back to STORE_GLOBAL so inner fns can find it.
        bool fn_escaped = module_has_fns_;  // conservative: if any fn captures module locals
        int local_slot = -1;
        if (!fn_escaped) {
            // Assign a permanent local slot for this fn name
            local_slot = alloc_temp();
            co_->slot_map[fn.name] = local_slot;
            // NOTE: fn name NOT added to varnames — module-level fns are always
            // accessible via LOAD_GLOBAL. Adding to varnames would cause sibling
            // fns to incorrectly capture them as upvalues instead.
            n_locals_ = local_slot + 1;
            // CRITICAL: temps_base_ must move past fn slot so temps don't clobber it
            if (temps_base_ <= local_slot) temps_base_ = local_slot + 1;
            if (next_temp_ < temps_base_) next_temp_ = temps_base_;
            // Keep co_->n_locals in sync so VM err_reg matches TryCatch vm_err_reg
            co_->n_locals = n_locals_;
        }

        int r = local_slot >= 0 ? local_slot : alloc_temp();
        if (has_fvs) {
            emit_Bx(ROp::MAKE_CLOSURE, static_cast<uint8_t>(r),
                    static_cast<uint16_t>(ci), fn.line);
            emit_upvalue_captures(r, fvs, fn.line);
        } else {
            emit_Bx(ROp::LOAD_K, static_cast<uint8_t>(r),
                    static_cast<uint16_t>(ci), fn.line);
        }
        // Always write to globals_ for runtime fn lookup (import, reflection, etc.)
        // But also keep in register for fast in-module access
        emit_Bx(ROp::STORE_GLOBAL, static_cast<uint8_t>(r),
                static_cast<uint16_t>(G(fn.name)), fn.line);
        if (local_slot < 0) free_temp(r);
        // If local_slot >= 0: register stays live for module duration
    }

    void compile_struct_method(const StructMethodDecl& smd) {
        std::string full = smd.struct_name + "." + smd.method_name;
        CodeObject* mco  = compile_fn(full, smd.params, smd.body);
        int ci = co_->add_const(Value::make_pointer(mco));
        mco->release();
        int r = alloc_temp();
        emit_Bx(ROp::LOAD_K, static_cast<uint8_t>(r),
                static_cast<uint16_t>(ci), smd.line);
        emit_Bx(ROp::STORE_GLOBAL, static_cast<uint8_t>(r),
                static_cast<uint16_t>(G(full)), smd.line);
        free_temp(r);
    }

    // ── Statement compiler ────────────────────────────────────────────────────

    void compile_stmt(const StmtNode& node) {
        std::visit([&](const auto& n) { emit_stmt(n); }, node.v);
    }

    template<typename T> void emit_stmt(const T&) {
        throw RCompileError("unknown statement type");
    }

    void emit_stmt(const LetStmt& n) {
        if (n.constant) const_names_.insert(n.name);
        else            const_names_.erase(n.name);  // yeni mutable let, aynı isimdeki
                                                       // miras kalmış const'u bu scope'ta
                                                       // geçersiz kılar (shadowing)
        int src = emit_expr(*n.value, n.line);

        // Escaped local? → MAKE_CELL (hücre içine koy, ham register'a değil)
        auto cit = cell_slot_map_.find(n.name);
        if (cit != cell_slot_map_.end()) {
            emit(ROp::MAKE_CELL,
                 static_cast<uint8_t>(cit->second),
                 static_cast<uint8_t>(src), 0, n.line);
            free_temp(src);
            return;
        }

        int vr = var_reg(n.name);
        if (vr >= 0) {
            if (src != vr) {
                // OPT-2: redirect last instruction to write directly to vr
                bool opt2_done = false;
                if (src >= temps_base_ && !co_->rinstructions.empty() && !last_expr_has_branch_) {
                    uint32_t& last = co_->rinstructions.back();
                    ROp lop = rins_op(last);
                    bool safe = rins_rA(last) == static_cast<uint8_t>(src) &&
                        lop != ROp::CALL && lop != ROp::TAIL_CALL &&
                        lop != ROp::SELF_TAIL_CALL && lop != ROp::MAKE_CLOSURE &&
                        lop != ROp::CAPTURE && lop != ROp::MAKE_CELL &&
                        lop != ROp::BUILD_LIST && lop != ROp::BUILD_MAP &&
                        lop != ROp::IMPORT && lop != ROp::IMPORT_FROM;
                    if (safe) {
                        last = (last & ~(0xFFu << 16)) | (static_cast<uint32_t>(vr & 0xFF) << 16);
                        if (src == next_temp_ - 1) --next_temp_;
                        opt2_done = true;
                    }
                }
                if (!opt2_done)
                    emit(ROp::MOVE, static_cast<uint8_t>(vr),
                         static_cast<uint8_t>(src), 0, n.line);
            }
            // OPT-1: only double-write to globals_ if fns exist
            if (co_->is_module && module_has_fns_) {
                emit_Bx(ROp::STORE_GLOBAL, static_cast<uint8_t>(vr),
                        static_cast<uint16_t>(G(n.name)), n.line);
            }
            free_temp(src);
        } else {
            emit_Bx(ROp::STORE_GLOBAL, static_cast<uint8_t>(src),
                    static_cast<uint16_t>(G(n.name)), n.line);
            free_temp(src);
        }
    }

    void emit_stmt(const AssignStmt& n) {
        if (auto* id0 = std::get_if<Ident>(&n.target->v)) {
            if (const_names_.count(id0->name))
                throw RCompileError(
                    "'" + id0->name + "' const olarak tanımlandı, yeniden atanamaz",
                    n.line);
        }
        if (auto* id = std::get_if<Ident>(&n.target->v)) {
            int vr  = var_reg(id->name);
            auto cit = cell_slot_map_.find(id->name);
            auto fit = freevar_map_.find(id->name);
            bool is_cell  = (cit != cell_slot_map_.end());
            bool is_upval = !is_cell && (fit != freevar_map_.end());

            // Emit helper: write result to the correct destination
            auto store_result = [&](int src) {
                if (is_cell) {
                    emit(ROp::CELL_SET,
                         static_cast<uint8_t>(cit->second),
                         static_cast<uint8_t>(src), 0, n.line);
                    free_temp(src);
                } else if (is_upval) {
                    emit(ROp::STORE_UPVAL,
                         static_cast<uint8_t>(src),
                         static_cast<uint8_t>(fit->second), 0, n.line);
                    free_temp(src);
                } else if (vr >= 0) {
                    if (src != vr)
                        emit(ROp::MOVE, static_cast<uint8_t>(vr),
                             static_cast<uint8_t>(src), 0, n.line);
                    // OPT-1: keep globals_ in sync only if fns exist
                    if (co_->is_module && module_has_fns_) {
                        emit_Bx(ROp::STORE_GLOBAL, static_cast<uint8_t>(vr),
                                static_cast<uint16_t>(G(id->name)), n.line);
                    }
                    free_temp(src);
                } else {
                    emit_Bx(ROp::STORE_GLOBAL, static_cast<uint8_t>(src),
                            static_cast<uint16_t>(G(id->name)), n.line);
                    free_temp(src);
                }
            };

            if (n.op == "=") {
                int src = emit_expr(*n.value, n.line);
                // OPT-2: if assigning to a local and last instruction wrote to a temp,
                // redirect it to write directly to vr — eliminates MOVE.
                bool opt2_done = false;
                if (vr >= 0 && src != vr && src >= temps_base_ &&
                    !co_->rinstructions.empty()) {
                    uint32_t& last = co_->rinstructions.back();
                    ROp  lop = rins_op(last);
                    uint8_t lrA = rins_rA(last);
                    bool safe = lrA == static_cast<uint8_t>(src) &&
                        lop != ROp::CALL && lop != ROp::TAIL_CALL &&
                        lop != ROp::SELF_TAIL_CALL && lop != ROp::MAKE_CLOSURE &&
                        lop != ROp::CAPTURE && lop != ROp::MAKE_CELL &&
                        lop != ROp::BUILD_LIST && lop != ROp::BUILD_MAP &&
                        lop != ROp::IMPORT && lop != ROp::IMPORT_FROM;
                    if (safe) {
                        last = (last & ~(0xFFu << 16)) | (static_cast<uint32_t>(vr & 0xFF) << 16);
                        if (src == next_temp_ - 1) --next_temp_;
                        if (co_->is_module && module_has_fns_)
                            emit_Bx(ROp::STORE_GLOBAL, static_cast<uint8_t>(vr),
                                    static_cast<uint16_t>(G(id->name)), n.line);
                        opt2_done = true;
                    }
                }
                if (!opt2_done) store_result(src);
            } else {
                // Compound: load old, compute, store
                int old = emit_load_var(id->name, n.line);
                // old register'ı koru — sağ taraf compile edilirken üzerine yazılmasın
                int saved = next_temp_;
                if (next_temp_ <= old) next_temp_ = old + 1;
                int rhs = emit_expr(*n.value, n.line);
                if (next_temp_ < saved) next_temp_ = saved;
                int res = alloc_temp();
                static const std::unordered_map<std::string, ROp> cops = {
                    {"+=",ROp::ADD},{"-=",ROp::SUB},{"*=",ROp::MUL},{"/=",ROp::DIV}
                };
                auto it = cops.find(n.op);
                if (it != cops.end())
                    emit(it->second, static_cast<uint8_t>(res),
                         static_cast<uint8_t>(old), static_cast<uint8_t>(rhs), n.line);
                free_temp(rhs); free_temp(old);
                store_result(res);
            }
        } else if (auto* ie = std::get_if<IndexExpr>(&n.target->v)) {
            int obj = emit_expr(*ie->obj, n.line);
            int key = emit_expr(*ie->idx, n.line);
            int val = emit_expr(*n.value, n.line);
            emit(ROp::STORE_INDEX, static_cast<uint8_t>(obj),
                 static_cast<uint8_t>(key), static_cast<uint8_t>(val), n.line);
            free_temp(val); free_temp(key); free_temp(obj);
        } else if (auto* ae = std::get_if<AttrExpr>(&n.target->v)) {
            int obj = emit_expr(*ae->obj, n.line);
            int val = emit_expr(*n.value, n.line);
            // STORE_ATTR encoding: rA=obj, Bx=attr_pool, rC=val (ABC style)
            // Use STORE_ATTR ABx: rA=obj, Bx=attr; val in rC field of ABC
            // Workaround: encode as ABC with rB=val, Bx = attr pool idx (upper 8 unused)
            int ai = S(ae->name);
            // Store: emit two-word encoding — simpler: custom ABC
            // STORE_ATTR: rA=obj_reg, rB=val_reg, upper(Bx)=attr_idx
            // Real encoding used in exec_register: STORE_ATTR ABx rA=obj, Bx=attr, rB (from rC)
            // Use emit_Bx with rA=obj, Bx=attr; then value register conveyed via extra MOVE
            // Simplest: use ABC where rA=obj, rB=val, rC=attr_pool_idx (if fits in 8 bit)
            if (ai < 256) {
                emit(ROp::STORE_ATTR,
                     static_cast<uint8_t>(obj),
                     static_cast<uint8_t>(val),
                     static_cast<uint8_t>(ai), n.line);
            } else {
                // Fallback for large attr pool — use ABx (loses val register in rC)
                // This is a known limitation; attr pool > 255 is rare
                emit_Bx(ROp::STORE_ATTR, static_cast<uint8_t>(obj),
                        static_cast<uint16_t>(ai), n.line);
            }
            free_temp(val); free_temp(obj);
        } else {
            int src = emit_expr(*n.value, n.line);
            free_temp(src);
        }
    }

    void emit_stmt(const PrintStmt& n) {
        int r = emit_expr(*n.value, n.line);
        emit(ROp::PRINT, static_cast<uint8_t>(r), 0, 0, n.line);
        free_temp(r);
    }

    void emit_stmt(const ExprStmt& n) {
        int r = emit_expr(*n.expr, n.line);
        free_temp(r);
    }

    void emit_stmt(const ReturnStmt& n) {
        // Return at module level is a compile error
        if (fn_depth_ == 0)
            throw RCompileError("'ret'/'return' outside function", n.line);
        if (!n.value) {
            emit(ROp::RETURN_NULL, 0, 0, 0, n.line);
            return;
        }
        // Tail call tespiti: ret f(args) → TAIL_CALL
        // Sadece FnCall ve MethodCallExpr tail-call olabilir.
        // BinOp, if, let gibi ifadeler tail call değildir.
        if (auto* call = std::get_if<FnCall>(&n.value->v)) {
            emit_tail_call(*call, n.line);
            return;
        }
        // Normal return
        int r = emit_expr(*n.value, n.line);
        emit(ROp::RETURN, static_cast<uint8_t>(r), 0, 0, n.line);
        free_temp(r);
    }

    // Tail call: TAIL_CALL callee, arg_base, n_args
    void emit_tail_call(const FnCall& call, int line) {
        // Self-recursive tail call tespiti:
        // callee bir Ident ve adı mevcut fonksiyona eşitse → SELF_TAIL_CALL
        bool is_self = false;
        if (auto* id = std::get_if<Ident>(&call.callee->v)) {
            if (co_ && id->name == co_->name && !co_->freevars.empty() == false) {
                // Global fn'de self-recursion (closure değil)
                auto fit = freevar_map_.find(id->name);
                if (fit == freevar_map_.end())  // closure değilse
                    is_self = true;
            }
        }

        if (is_self) {
            // SELF_TAIL_CALL: sadece argümanları hazırla + ip=0
            int n_args   = static_cast<int>(call.args.size());
            int arg_base = temps_base_;  // geçici alan
            while (next_temp_ < arg_base + n_args) alloc_temp();
            for (int i = 0; i < n_args; i++) {
                int dst = arg_base + i;
                int src = emit_expr(*call.args[static_cast<std::size_t>(i)], line);
                if (src != dst) {
                    emit(ROp::MOVE, static_cast<uint8_t>(dst),
                         static_cast<uint8_t>(src), 0, line);
                }
                if (src >= temps_base_ && src < dst) free_temp(src);
            }
            emit(ROp::SELF_TAIL_CALL, 0,
                 static_cast<uint8_t>(arg_base),
                 static_cast<uint8_t>(n_args), line);
            return;
        }

        // Genel tail call
        int callee = emit_expr(*call.callee, line);
        int arg_base = callee + 1;
        int n_args = static_cast<int>(call.args.size());
        for (int i = 0; i < n_args; i++) {
            int dst = arg_base + i;
            while (next_temp_ <= dst) alloc_temp();
            int src = emit_expr(*call.args[static_cast<std::size_t>(i)], line);
            if (src != dst) {
                emit(ROp::MOVE, static_cast<uint8_t>(dst),
                     static_cast<uint8_t>(src), 0, line);
            }
            if (src >= temps_base_ && src < dst) free_temp(src);
        }
        emit(ROp::TAIL_CALL,
             static_cast<uint8_t>(callee),
             static_cast<uint8_t>(arg_base),
             static_cast<uint8_t>(n_args), line);
    }

    void emit_stmt(const IfStmt& n) {
        int cond = emit_expr(*n.condition, n.line);
        int jf   = emit_J(ROp::JUMP_IF_FALSE, static_cast<uint8_t>(cond), 0, n.line);
        free_temp(cond);
        for (const auto& s : n.body) compile_stmt(*s);
        if (!n.else_body.empty()) {
            int je = emit_J(ROp::JUMP, 0, 0, n.line);
            patch(jf, here() - (jf + 1));
            for (const auto& s : n.else_body) compile_stmt(*s);
            patch(je, here() - (je + 1));
        } else {
            patch(jf, here() - (jf + 1));
        }
    }

    void emit_stmt(const WhileStmt& n) {
        int loop_start = here();
        int cond = emit_expr(*n.condition, n.line);
        int jf   = emit_J(ROp::JUMP_IF_FALSE, static_cast<uint8_t>(cond), 0, n.line);
        free_temp(cond);
        auto saved_slot_map  = co_->slot_map;
        auto saved_varnames  = co_->varnames;
        int  saved_n_locals  = n_locals_;
        int  saved_temps_base= temps_base_;
        loop_stack_.push_back({});
        loop_stack_.back().loop_start = loop_start;
        for (const auto& s : n.body) compile_stmt(*s);
        co_->slot_map = saved_slot_map;
        co_->varnames  = saved_varnames;
        n_locals_      = saved_n_locals;
        temps_base_    = saved_temps_base;
        if (next_temp_ < temps_base_) next_temp_ = temps_base_;
        // Patch continue → jump back to condition re-eval
        for (int p : loop_stack_.back().continue_patches)
            patch(p, loop_start - (p + 1));
        emit_J(ROp::JUMP, 0, loop_start - (here() + 1), n.line);
        // Patch break + condition-false → after loop
        patch(jf, here() - (jf + 1));
        for (int p : loop_stack_.back().break_patches)
            patch(p, here() - (p + 1));
        loop_stack_.pop_back();
    }

    void emit_stmt(const ForStmt& n) {
        int iter_src = emit_expr(*n.iterable, n.line);
        int iter_r   = alloc_temp();

        // Loop variable always gets its OWN fresh register (Python semantics).
        // If `n.var` already exists in outer scope, the loop var SHADOWS it —
        // the outer binding is NOT modified during or after the loop.
        int saved_n_locals = n_locals_;
        int saved_slot     = -1;          // previous slot_map entry for n.var
        bool had_prev_slot = false;

        // Check if outer scope already has this name
        auto prev_it = co_->slot_map.find(n.var);
        if (prev_it != co_->slot_map.end()) {
            saved_slot     = prev_it->second;
            had_prev_slot  = true;
        }

        // Always allocate a fresh temp for the loop variable
        int var_r = alloc_temp();
        // var_is_temp is always true — cleanup always happens
        co_->slot_map[n.var] = var_r;
        if (!had_prev_slot) co_->varnames.push_back(n.var);
        n_locals_ = var_r + 1;
        if (next_temp_ < n_locals_) next_temp_ = n_locals_;

        emit(ROp::MAKE_ITER, static_cast<uint8_t>(iter_r),
             static_cast<uint8_t>(iter_src), 0, n.line);
        free_temp(iter_src);

        int loop_start = here();
        // ITER_NEXT iter_r, var_r, sBx → if exhausted jump by sBx
        int jdone = emit_J(ROp::ITER_NEXT, static_cast<uint8_t>(iter_r), 0, n.line);
        // Patch rB with var_r (encoding trick: rB in ABC byte)
        // ITER_NEXT AsBx: rA=iter, rB(from ABC byte[2])=var, sBx=offset
        // Need to store var_r in the instruction rB field
        // Current emit_J uses rins_AsBx which only has rA and Bx — no rB!
        // Fix: use emit() with special encoding for ITER_NEXT
        // Rewrite last instruction as ABC-style with sBx in upper 16:
        // Use full ABC encoding: op(8) rA(8) rB(8) rC(8)
        // For ITER_NEXT: rA=iter, rB=var_reg, rC=jump_offset_hi ... too complex
        // Simplest: after ITER_NEXT jump, MOVE var_r ← iter_r (iterator yields into iter_r)
        // Actually in exec_register: ITER_NEXT rA=iter, rB=var_reg, sBx=offset
        // rB is stored in the ABC byte slot — we need to go back and fix the instruction

        // Fix: rebuild the last instruction to include rB=var_r
        {
            auto& last = co_->rinstructions.back();
            ROp   op   = rins_op(last);
            uint8_t ra = rins_rA(last);
            int    sbx = rins_sBx(last);
            // Encode as: op(8) rA(8) rB(8) rC_hi(4)|rC_lo(4)
            // sBx is stored in Bx field. rB in the byte between rA and Bx.
            // But AsBx format: [op][rA][Bx_hi][Bx_lo] — no room for rB.
            // Solution: use ABC format and store sBx offset in rB+rC combined:
            // (rB<<8 | rC) = (uint16_t)sBx ... but sBx can be large.
            // Alternative: Use a dedicated encoding:
            // Instruction bits: [op:8][iter_reg:8][var_reg:8][jump_offset:8]
            // This limits jump to 127 forward — OK for most loops.
            // For large jumps, use JUMP after body.
            // For now: emit ITER_NEXT as ABC with rA=iter, rB=var, rC=0 (placeholder)
            // Then patch rC with small offset later.
            (void)op; (void)ra; (void)sbx;
            // Re-emit as ABC
            last = rins_ABC(ROp::ITER_NEXT,
                            static_cast<uint8_t>(iter_r),
                            static_cast<uint8_t>(var_r),
                            0);  // rC = jump offset (will patch)
        }

        loop_stack_.push_back({});
        loop_stack_.back().loop_start = loop_start;
        for (const auto& s : n.body) compile_stmt(*s);
        // Patch continue → jump back to loop_start (re-check ITER_NEXT)
        for (int p : loop_stack_.back().continue_patches)
            patch(p, loop_start - (p + 1));
        auto saved_break_patches = loop_stack_.back().break_patches;
        loop_stack_.pop_back();
        // Jump back
        emit_J(ROp::JUMP, 0, loop_start - (here() + 1), n.line);
        // Patch ITER_NEXT rC with exit offset
        int exit_ip  = here();
        int iter_ip  = jdone;
        int exit_off = exit_ip - (iter_ip + 1);
        // Store exit_off in rC byte (only valid if 0..255)
        if (exit_off >= 0 && exit_off < 256) {
            auto& ins = co_->rinstructions[static_cast<std::size_t>(iter_ip)];
            uint8_t ra = rins_rA(ins);
            uint8_t rb = rins_rB(ins);
            ins = rins_ABC(ROp::ITER_NEXT, ra, rb, static_cast<uint8_t>(exit_off));
        } else {
            // Large offset — use intermediate JUMP
            // (rare — for very long loops)
            auto& ins = co_->rinstructions[static_cast<std::size_t>(iter_ip)];
            uint8_t ra = rins_rA(ins);
            uint8_t rb = rins_rB(ins);
            // rC=1 → skip 1 instruction (the JUMP below)
            ins = rins_ABC(ROp::ITER_NEXT, ra, rb, 1);
            emit_J(ROp::JUMP, 0, exit_off - 1, n.line);
        }

        // Patch break → after loop
        if (!loop_stack_.empty() && !loop_stack_.back().break_patches.empty()) {
            for (int p : loop_stack_.back().break_patches)
                patch(p, here() - (p + 1));
        }
        if (var_r >= n_locals_) free_temp(var_r);
        free_temp(iter_r);

        // Clean up loop var: restore outer scope if it existed, else remove
        {
            if (had_prev_slot) {
                // Restore previous outer binding — loop var was a shadow
                co_->slot_map[n.var] = saved_slot;
            } else {
                co_->slot_map.erase(n.var);
                if (!co_->varnames.empty() && co_->varnames.back() == n.var)
                    co_->varnames.pop_back();
            }
            n_locals_ = saved_n_locals;
            if (next_temp_ <= var_r) next_temp_ = saved_n_locals;
        }
    }

    void emit_stmt(const MatchStmt& n) {
        int val = emit_expr(*n.value, n.line);
        std::vector<int> end_jumps;
        for (const auto& arm : n.arms) {
            if (!arm.pattern) {
                // wildcard
                for (const auto& s : arm.body) compile_stmt(*s);
                int je = emit_J(ROp::JUMP, 0, 0, n.line);
                end_jumps.push_back(je);
                break;
            }
            int pat = emit_expr(*arm.pattern, n.line);
            int cmp = alloc_temp();
            emit(ROp::EQ, static_cast<uint8_t>(cmp),
                 static_cast<uint8_t>(val), static_cast<uint8_t>(pat), n.line);
            free_temp(pat);
            int jf = emit_J(ROp::JUMP_IF_FALSE, static_cast<uint8_t>(cmp), 0, n.line);
            free_temp(cmp);
            for (const auto& s : arm.body) compile_stmt(*s);
            int je = emit_J(ROp::JUMP, 0, 0, n.line);
            end_jumps.push_back(je);
            patch(jf, here() - (jf + 1));
        }
        int end = here();
        for (int j : end_jumps) patch(j, end - (j + 1));
        free_temp(val);
    }

    void emit_stmt(const TryCatch& n) {
        int setup = emit_J(ROp::SETUP_EXCEPT, 0, 0, n.line);
        for (const auto& s : n.try_body) compile_stmt(*s);
        emit(ROp::POP_EXCEPT, 0, 0, 0, n.line);
        int skip = emit_J(ROp::JUMP, 0, 0, n.line);
        patch(setup, here() - (setup + 1));
        // Exception değeri err_var register'ına gelir
        // exec_register'da: err_reg = n_locals, RSET(frame.reg_base, err_reg, exc)
        // Biz n_locals'ı err_var slotuna map edelim (collect_locals bunu yaptı)
        // The VM writes the exception value into register n_locals_ at catch entry.
        // If err_var is mapped to a different register, emit a MOVE to sync it.
        int vm_err_reg = n_locals_;    // VM always writes here (exec_register line: err_reg = n_locals)
        int err_r = var_reg(n.err_var);
        if (err_r < 0) {
            // err_var not yet in slot_map — allocate it at n_locals_ (matches VM write)
            err_r = n_locals_;
            co_->slot_map[n.err_var] = err_r;
            co_->varnames.push_back(n.err_var);
            n_locals_ = err_r + 1;
            if (next_temp_ < n_locals_) next_temp_ = n_locals_;
        } else if (err_r != vm_err_reg) {
            // VM wrote to vm_err_reg, but var is mapped elsewhere — emit MOVE
            emit(ROp::MOVE, static_cast<uint8_t>(err_r),
                 static_cast<uint8_t>(vm_err_reg), 0, n.line);
        }
        for (const auto& s : n.catch_body) compile_stmt(*s);
        patch(skip, here() - (skip + 1));
    }

    void emit_stmt(const RaiseStmt& n) {
        int r = emit_expr(*n.value, n.line);
        // RAISE exception — wrap string to Exception if needed
        // (exec_register handles this)
        emit(ROp::RAISE, static_cast<uint8_t>(r), 0, 0, n.line);
        free_temp(r);
    }

    void emit_stmt(const ImportStmt& n) {
        int r = alloc_temp();
        int si = static_cast<int>(co_->intern(n.alias ? *n.alias : n.module));
        // IMPORT rA, Bx=module_name_pool_idx
        emit_Bx(ROp::IMPORT, static_cast<uint8_t>(r),
                static_cast<uint16_t>(S(n.module)), n.line);
        std::string target = n.alias ? *n.alias : n.module;
        auto dot = target.rfind('.');
        if (dot != std::string::npos) target = target.substr(dot + 1);
        emit_Bx(ROp::STORE_GLOBAL, static_cast<uint8_t>(r),
                static_cast<uint16_t>(G(target)), n.line);
        (void)si;
        free_temp(r);
    }

    void emit_stmt(const FromImportStmt& n) {
        // r_mod = import(module)
        int r_mod = alloc_temp();
        emit_Bx(ROp::IMPORT, static_cast<uint8_t>(r_mod),
                static_cast<uint16_t>(S(n.module)), n.line);
        for (const auto& [sym, alias] : n.names) {
            int r_val = alloc_temp();
            // IMPORT_FROM rA=dest, rB=mod_reg, Bx=sym_pool
            // Encoding: use Bx for sym pool, rB implicit from preceding instruction
            // For simplicity: LOAD_ATTR rA=dest, rB=mod, Bx=sym
            emit_Bx(ROp::LOAD_ATTR,
                    static_cast<uint8_t>(r_val),
                    static_cast<uint16_t>(S(sym)), n.line);
            // But LOAD_ATTR needs rB=obj — re-emit with rC field as rB
            // Fix: override last instruction to set rB = r_mod
            {
                auto& last = co_->rinstructions.back();
                // LOAD_ATTR ABx: rA=dest, Bx=attr — but rB (obj) is missing
                // Use ABC: rA=dest, rB=obj, rC=attr_pool (if <256)
                int ai = S(sym);
                if (ai < 256) {
                    last = rins_ABC(ROp::LOAD_ATTR,
                                    static_cast<uint8_t>(r_val),
                                    static_cast<uint8_t>(r_mod),
                                    static_cast<uint8_t>(ai));
                    co_->rlines.back() = static_cast<uint16_t>(n.line);
                }
            }
            std::string target = alias ? *alias : sym;
            emit_Bx(ROp::STORE_GLOBAL, static_cast<uint8_t>(r_val),
                    static_cast<uint16_t>(G(target)), n.line);
            free_temp(r_val);
        }
        free_temp(r_mod);
    }

    void emit_stmt(const FnDecl& n) {
        bool has_fvs = false;
        CodeObject* fn_co = compile_fn(n.name, n.params, n.body, &has_fvs);
        std::vector<std::string> fvs = fn_co->freevars;
        int ci = co_->add_const(Value::make_pointer(fn_co));
        fn_co->release();
        int r = alloc_temp();
        // If this fn captures itself (recursive closure), pre-create its cell
        // so it's available when CAPTURE runs ("tying the knot").
        auto cit2 = cell_slot_map_.find(n.name);
        bool self_recursive = false;
        if (cit2 != cell_slot_map_.end() &&
            std::find(fvs.begin(), fvs.end(), n.name) != fvs.end()) {
            // Pre-create an empty cell; will be filled via CELL_SET after closure created
            emit(ROp::LOAD_NULL, static_cast<uint8_t>(r), 0, 0, n.line);
            emit(ROp::MAKE_CELL, static_cast<uint8_t>(cit2->second),
                 static_cast<uint8_t>(r), 0, n.line);
            self_recursive = true;
        }
        if (has_fvs) {
            emit_Bx(ROp::MAKE_CLOSURE, static_cast<uint8_t>(r),
                    static_cast<uint16_t>(ci), n.line);
            emit_upvalue_captures(r, fvs, n.line);
        } else {
            emit_Bx(ROp::LOAD_K, static_cast<uint8_t>(r),
                    static_cast<uint16_t>(ci), n.line);
        }
        if (self_recursive) {
            // Fill the pre-created cell with the actual closure
            emit(ROp::CELL_SET, static_cast<uint8_t>(cit2->second),
                 static_cast<uint8_t>(r), 0, n.line);
            free_temp(r);
            return;
        }
        if (cit2 != cell_slot_map_.end()) {
            emit(ROp::MAKE_CELL, static_cast<uint8_t>(cit2->second),
                 static_cast<uint8_t>(r), 0, n.line);
            free_temp(r);
        } else {
            int vr = var_reg(n.name);
            if (vr >= 0) {
                if (r != vr)
                    emit(ROp::MOVE, static_cast<uint8_t>(vr),
                         static_cast<uint8_t>(r), 0, n.line);
                free_temp(r);
            } else {
                emit_Bx(ROp::STORE_GLOBAL, static_cast<uint8_t>(r),
                        static_cast<uint16_t>(G(n.name)), n.line);
                free_temp(r);
            }
        }
    }

    void emit_stmt(const StructDecl&)       {}
    void emit_stmt(const StructMethodDecl&) {}

    void emit_stmt(const BreakStmt& n) {
        if (loop_stack_.empty())
            throw RCompileError("break outside loop", n.line);
        int j = emit_J(ROp::JUMP, 0, 0, n.line);
        loop_stack_.back().break_patches.push_back(j);
    }
    void emit_stmt(const ContinueStmt& n) {
        if (loop_stack_.empty())
            throw RCompileError("continue outside loop", n.line);
        // Patch continue to loop_start after loop body is compiled
        int j = emit_J(ROp::JUMP, 0, 0, n.line);
        loop_stack_.back().continue_patches.push_back(j);
    }
    void emit_stmt(const SpawnStmt& n) {
        // spawn fn(args) — henüz register VM'de tam destek yok
        // Compile as normal call but SPAWN opcode
        int r = emit_expr(*n.call, n.line);
        (void)r;
        // TODO: SPAWN opcode
        free_temp(r);
    }

    // ── Expression compiler ───────────────────────────────────────────────────
    // Her emit_expr çağrısı bir hedef register döndürür.
    // Caller bu register'ı kullandıktan sonra free_temp ile serbest bırakır.

    int emit_expr(const ExprNode& node, int line = 0) {
        return std::visit([&](const auto& n) -> int {
            return emit_e(n, line ? line : 0);
        }, node.v);
    }

    template<typename T> int emit_e(const T&, int) {
        throw RCompileError("unknown expression type");
    }

    int emit_e(const NumberLit& n, int line) {
        int r  = alloc_temp();
        Value v = n.is_int ? Value::make_int(n.ival) : Value::make_float(n.value);
        emit_Bx(ROp::LOAD_K, static_cast<uint8_t>(r),
                static_cast<uint16_t>(K(v)), line ? line : n.line);
        return r;
    }

    int emit_e(const StrLit& n, int line) {
        int r = alloc_temp();
        emit_Bx(ROp::LOAD_K, static_cast<uint8_t>(r),
                static_cast<uint16_t>(K(PolluxString::make(n.value))),
                line ? line : n.line);
        return r;
    }

    int emit_e(const FStrLit& n, int line) {
        int ln = line ? line : n.line;
        int base = next_temp_;
        int count = 0;
        for (const auto& part : n.parts) {
            int slot = alloc_temp();  // consecutive register ayır
            if (part.kind == AstFStrPart::Kind::Lit) {
                emit_Bx(ROp::LOAD_K, static_cast<uint8_t>(slot),
                        static_cast<uint16_t>(K(PolluxString::make(part.text))), ln);
            } else {
                // Inner expr compile — önce slot'u ayırdık, şimdi içeriği doldur
                int saved_next = next_temp_;
                bool emitted = false;
                try {
                    Lexer inner_lex(part.text);
                    auto inner_toks = inner_lex.tokenize();
                    Parser inner_parser(std::move(inner_toks));
                    auto inner_prog  = inner_parser.parse();
                    if (!inner_prog.declarations.empty()) {
                        if (auto* es = std::get_if<ExprStmt>(&inner_prog.declarations[0]->v)) {
                            next_temp_ = slot;  // slot'u geçici olarak geri ver
                            int r = emit_expr(*es->expr, ln);
                            if (r != slot) {
                                // Farklı register'da geldi — MOVE ile slot'a kopyala
                                emit(ROp::MOVE, static_cast<uint8_t>(slot),
                                     static_cast<uint8_t>(r), 0, ln);
                                if (r > slot) next_temp_ = slot + 1;  // r temp'ini de serbest bırak
                            }
                            next_temp_ = slot + 1;
                            emitted = true;
                        }
                    }
                } catch (...) {}
                if (!emitted) {
                    next_temp_ = saved_next;
                    emit_Bx(ROp::LOAD_K, static_cast<uint8_t>(slot),
                            static_cast<uint16_t>(K(PolluxString::make("{" + part.text + "}"))), ln);
                    next_temp_ = slot + 1;
                }
            }
            ++count;
        }
        // FORMAT_STR dest=base, base, count (in-place: result goes to base)
        emit(ROp::FORMAT_STR, static_cast<uint8_t>(base),
             static_cast<uint8_t>(base), static_cast<uint8_t>(count), ln);
        // parts temp'leri serbest bırak; base register sonucu içeriyor
        next_temp_ = base + 1;
        return base;
    }

    int emit_e(const BoolLit& n, int line) {
        int r = alloc_temp();
        emit(ROp::LOAD_BOOL, static_cast<uint8_t>(r), n.value ? 1 : 0, 0, line ? line : n.line);
        return r;
    }

    int emit_e(const NullLit& n, int line) {
        int r = alloc_temp();
        emit(ROp::LOAD_NULL, static_cast<uint8_t>(r), 0, 0, line ? line : n.line);
        return r;
    }

    int emit_e(const Ident& n, int line) {
        return emit_load_var(n.name, line ? line : n.line);
    }

    int emit_load_var(const std::string& name, int line) {
        // 1. Escaped local (UpvalueCell) — hücre üzerinden oku
        auto cit = cell_slot_map_.find(name);
        if (cit != cell_slot_map_.end()) {
            int r = alloc_temp();
            emit(ROp::CELL_GET,
                 static_cast<uint8_t>(r),
                 static_cast<uint8_t>(cit->second), 0, line);
            return r;
        }
        // 2. Regular local
        int vr = var_reg(name);
        if (vr >= 0) return vr;
        // 3. Upvalue (nested fn capture)
        auto fit = freevar_map_.find(name);
        if (fit != freevar_map_.end()) {
            int r = alloc_temp();
            emit(ROp::LOAD_UPVAL,
                 static_cast<uint8_t>(r),
                 static_cast<uint8_t>(fit->second),
                 0, line);
            return r;
        }
        // 4. Global
        int r = alloc_temp();
        emit_Bx(ROp::LOAD_GLOBAL, static_cast<uint8_t>(r),
                static_cast<uint16_t>(G(name)), line);
        return r;
    }

    int emit_e(const BinOp& n, int line) {
        int ln = line ? line : n.line;

        // Constant folding
        auto* lnum = std::get_if<NumberLit>(&n.left->v);
        auto* rnum = std::get_if<NumberLit>(&n.right->v);
        if (lnum && rnum) {
            double a = lnum->is_int ? (double)lnum->ival : lnum->value;
            double b = rnum->is_int ? (double)rnum->ival : rnum->value;
            Value folded; bool ok = true;
            bool both_int = lnum->is_int && rnum->is_int;
            if      (n.op == "+")  folded = both_int ? Value::make_int(lnum->ival + rnum->ival) : Value::make_float(a+b);
            else if (n.op == "-")  folded = both_int ? Value::make_int(lnum->ival - rnum->ival) : Value::make_float(a-b);
            else if (n.op == "*")  folded = both_int ? Value::make_int(lnum->ival * rnum->ival) : Value::make_float(a*b);
            else if (n.op == "/")  { if (b==0.0) ok=false; else folded=Value::make_float(a/b); }
            else if (n.op == "%")  { if (both_int&&rnum->ival!=0) folded=Value::make_int(lnum->ival%rnum->ival); else if(!both_int&&b!=0.0) folded=Value::make_float(std::fmod(a,b)); else ok=false; }
            else if (n.op == "//") { if (b==0.0) ok=false; else if(both_int){int64_t q=lnum->ival/rnum->ival;if((lnum->ival^rnum->ival)<0&&q*rnum->ival!=lnum->ival)q--;folded=Value::make_int(q);}else folded=Value::make_float(std::floor(a/b)); }
            else if (n.op == "<")  folded = Value::make_bool(a <  b);
            else if (n.op == ">")  folded = Value::make_bool(a >  b);
            else if (n.op == "<=") folded = Value::make_bool(a <= b);
            else if (n.op == ">=") folded = Value::make_bool(a >= b);
            else if (n.op == "==") folded = Value::make_bool(a == b);
            else if (n.op == "!=") folded = Value::make_bool(a != b);
            else ok = false;
            if (ok) {
                int r = alloc_temp();
                emit_Bx(ROp::LOAD_K, static_cast<uint8_t>(r),
                        static_cast<uint16_t>(co_->add_const(folded)), ln);
                return r;
            }
        }

        // Short-circuit and/or
        if (n.op == "and") {
            // false and X → false (short-circuit); true and X → X
            int left = emit_expr(*n.left, ln);
            int dest = alloc_temp();
            emit(ROp::MOVE, static_cast<uint8_t>(dest),
                 static_cast<uint8_t>(left), 0, ln);    // dest = left (short-circuit value)
            int jf = emit_J(ROp::JUMP_IF_FALSE, static_cast<uint8_t>(left), 0, ln);
            free_temp(left);
            int right = emit_expr(*n.right, ln);
            emit(ROp::MOVE, static_cast<uint8_t>(dest),
                 static_cast<uint8_t>(right), 0, ln);   // dest = right (full eval)
            free_temp(right);
            patch(jf, here() - (jf + 1));
            last_expr_has_branch_ = true;  // disable OPT-2 in LetStmt
            return dest;
        }
        if (n.op == "or") {
            // true or X → true (short-circuit); false or X → X
            int left = emit_expr(*n.left, ln);
            int dest = alloc_temp();
            emit(ROp::MOVE, static_cast<uint8_t>(dest),
                 static_cast<uint8_t>(left), 0, ln);    // dest = left (short-circuit value)
            int jt = emit_J(ROp::JUMP_IF_TRUE, static_cast<uint8_t>(left), 0, ln);
            free_temp(left);
            int right = emit_expr(*n.right, ln);
            emit(ROp::MOVE, static_cast<uint8_t>(dest),
                 static_cast<uint8_t>(right), 0, ln);   // dest = right (full eval)
            free_temp(right);
            patch(jt, here() - (jt + 1));
            last_expr_has_branch_ = true;  // disable OPT-2 in LetStmt
            return dest;
        }

        static const std::unordered_map<std::string, ROp> op_map = {
            {"+",ROp::ADD},{"-",ROp::SUB},{"*",ROp::MUL},{"/",ROp::DIV},{"%",ROp::MOD},
            {"//",ROp::IDIV},
            {"==",ROp::EQ},{"!=",ROp::NEQ},{"<",ROp::LT},{">",ROp::GT},
            {"<=",ROp::LTE},{">=",ROp::GTE},
            {"&",ROp::BAND},{"|",ROp::BOR},{"^",ROp::BXOR},
            {"<<",ROp::BLSH},{">>",ROp::BRSH},
        };
        int l = emit_expr(*n.left, ln);
        // Kritik: l register'ını koruma altına al.
        // r hesaplanırken alloc_temp l'nin üzerine yazabilir (next_temp_ geri çekilmişse).
        // l'yi geçici olarak "canlı" tut: next_temp_'i l+1'in altına düşürme.
        int saved_temp = next_temp_;
        if (next_temp_ <= l) next_temp_ = l + 1;
        int r = emit_expr(*n.right, ln);
        // r hesaplandı; next_temp_'i MAX(saved, mevcut) yap
        if (next_temp_ < saved_temp) next_temp_ = saved_temp;
        int d = alloc_temp();
        auto it = op_map.find(n.op);
        if (it != op_map.end()) {
            ROp rop = it->second;
            // Peephole: if right operand came from LOAD_K, use *_K opcode
            bool peepholed = false;
            if ((rop == ROp::ADD || rop == ROp::SUB || rop == ROp::LT || rop == ROp::LTE)
                && !co_->rinstructions.empty() && r >= temps_base_) {
                // Check if last instruction was LOAD_K into r
                uint32_t last = co_->rinstructions.back();
                if (rins_op(last) == ROp::LOAD_K && rins_rA(last) == static_cast<uint8_t>(r)) {
                    uint16_t kx = static_cast<uint16_t>(rins_Bx(last));
                    // Only apply if constant is small int (fits in rC byte, 0-255)
                    if (kx < 256) {
                        // Remove the LOAD_K (we'll embed Kx in the new instruction)
                        co_->rinstructions.pop_back();
                        if (co_->rlines.size() == co_->rinstructions.size() + 1)
                            co_->rlines.pop_back();
                        // Choose *_K variant
                        ROp kop = (rop == ROp::ADD) ? ROp::ADD_K :
                                  (rop == ROp::SUB) ? ROp::SUB_K :
                                  (rop == ROp::LT)  ? ROp::LT_K  : ROp::LTE_K;
                        // Emit: kop rD, rL, Kx
                        emit(kop, static_cast<uint8_t>(d),
                             static_cast<uint8_t>(l), static_cast<uint8_t>(kx), ln);
                        // Undo alloc of r (LOAD_K result no longer needed)
                        if (r == next_temp_ - 1) --next_temp_;
                        peepholed = true;
                    }
                }
            }
            if (!peepholed)
                emit(rop, static_cast<uint8_t>(d),
                     static_cast<uint8_t>(l), static_cast<uint8_t>(r), ln);
        }
        free_temp(r); free_temp(l);
        return d;
    }

    int emit_e(const UnaryOp& n, int line) {
        int ln = line ? line : n.line;
        int src = emit_expr(*n.operand, ln);
        int dst = alloc_temp();
        if (n.op == "-")   emit(ROp::NEG,  static_cast<uint8_t>(dst), static_cast<uint8_t>(src), 0, ln);
        else if (n.op == "not") emit(ROp::NOT, static_cast<uint8_t>(dst), static_cast<uint8_t>(src), 0, ln);
        else if (n.op == "~")   emit(ROp::BINV,static_cast<uint8_t>(dst), static_cast<uint8_t>(src), 0, ln);
        free_temp(src);
        return dst;
    }

    int emit_e(const FnCall& n, int line) {
        int ln = line ? line : n.line;
        // Strateji: callee register al, argümanları SONRA callee+1'den başlayan
        // consecutive slotlara kopyala. Bu CALL'ın arg_base beklentisini karşılar.
        int callee = emit_expr(*n.callee, ln);   // callee register

        // OPT-1 compat: if callee is a local slot, CALL writes result back to it,
        // clobbering the variable. Copy to a temp so the local is preserved.
        if (callee < temps_base_) {
            int callee_tmp = alloc_temp();
            emit(ROp::MOVE, static_cast<uint8_t>(callee_tmp),
                 static_cast<uint8_t>(callee), 0, ln);
            callee = callee_tmp;
        }

        // arg_base = callee + 1 (her zaman callee'nin bir üstü)
        int arg_base = callee + 1;

        // Her argümanı compile et, sonucu arg_base+i'ye MOVE et
        int n_args = static_cast<int>(n.args.size());
        for (int i = 0; i < n_args; i++) {
            int src = emit_expr(*n.args[static_cast<std::size_t>(i)], ln);
            int dst = arg_base + i;
            // next_temp_'i dst+1 pozisyonuna getir (gerekirse büyüt)
            while (next_temp_ <= dst) alloc_temp();
            if (src != dst) {
                // Ensure dst is allocated
                emit(ROp::MOVE, static_cast<uint8_t>(dst),
                     static_cast<uint8_t>(src), 0, ln);
            }
            // src'yi serbest bırak (dst'yi değil — o arg slot)
            if (src >= n_locals_ && src < dst) free_temp(src);
        }

        // CALL callee, arg_base, n_args → sonuç callee'ye yazılır
        emit(ROp::CALL, static_cast<uint8_t>(callee),
             static_cast<uint8_t>(arg_base),
             static_cast<uint8_t>(n_args), ln);

        // Arg slotları serbest — next_temp_'i callee+1'e çek
        if (arg_base < next_temp_) next_temp_ = callee + 1;

        // callee register sonuç içeriyor, döndür
        return callee;
    }

    int emit_e(const MethodCallExpr& n, int line) {
        int ln = line ? line : n.line;
        int obj = emit_expr(*n.obj, ln);

        // OPT-1 compat: callee_reg - 1 must equal obj_reg for self-injection
        if (obj < temps_base_) {
            int obj_tmp = alloc_temp();
            emit(ROp::MOVE, static_cast<uint8_t>(obj_tmp),
                 static_cast<uint8_t>(obj), 0, ln);
            obj = obj_tmp;
        }

        int method = alloc_temp();
        int ai = S(n.method);
        if (ai < 256)
            emit(ROp::LOAD_ATTR, static_cast<uint8_t>(method),
                 static_cast<uint8_t>(obj), static_cast<uint8_t>(ai), ln);
        else
            emit_Bx(ROp::LOAD_ATTR, static_cast<uint8_t>(method),
                    static_cast<uint16_t>(ai), ln);

        int arg_base = method + 1;
        while (next_temp_ <= arg_base) alloc_temp();

        int n_args = static_cast<int>(n.args.size());
        for (int i = 0; i < n_args; i++) {
            int src_r = emit_expr(*n.args[static_cast<std::size_t>(i)], ln);
            int dst   = arg_base + i;
            while (next_temp_ <= dst) alloc_temp();
            if (src_r != dst)
                emit(ROp::MOVE, static_cast<uint8_t>(dst),
                     static_cast<uint8_t>(src_r), 0, ln);
            if (src_r >= n_locals_ && src_r < dst) free_temp(src_r);
        }

        emit(ROp::CALL, static_cast<uint8_t>(method),
             static_cast<uint8_t>(arg_base),
             static_cast<uint8_t>(n_args), ln);
        next_temp_ = arg_base;
        free_temp(obj);
        return method;
    }
    int emit_e(const IndexExpr& n, int line) {
        int ln  = line ? line : n.line;
        int obj = emit_expr(*n.obj, ln);
        int key = emit_expr(*n.idx, ln);
        int dst = alloc_temp();
        emit(ROp::LOAD_INDEX, static_cast<uint8_t>(dst),
             static_cast<uint8_t>(obj), static_cast<uint8_t>(key), ln);
        free_temp(key); free_temp(obj);
        return dst;
    }

    int emit_e(const AttrExpr& n, int line) {
        int ln  = line ? line : n.line;
        int obj = emit_expr(*n.obj, ln);
        int dst = alloc_temp();
        int ai  = S(n.name);
        if (ai < 256)
            emit(ROp::LOAD_ATTR, static_cast<uint8_t>(dst),
                 static_cast<uint8_t>(obj), static_cast<uint8_t>(ai), ln);
        else
            emit_Bx(ROp::LOAD_ATTR, static_cast<uint8_t>(dst),
                    static_cast<uint16_t>(ai), ln);
        free_temp(obj);
        return dst;
    }

    int emit_e(const ListLit& n, int line) {
        int ln   = line ? line : n.line;
        int base = next_temp_;
        int count = static_cast<int>(n.elements.size());
        for (int i = 0; i < count; i++) {
            int slot = base + i;
            // Slot'un alloc edilmiş olduğundan emin ol
            while (next_temp_ <= slot) alloc_temp();
            int src = emit_expr(*n.elements[static_cast<std::size_t>(i)], ln);
            if (src != slot) {
                emit(ROp::MOVE, static_cast<uint8_t>(slot),
                     static_cast<uint8_t>(src), 0, ln);
            }
            // src'yi free et (slot'u değil)
            if (src >= n_locals_ && src != slot) free_temp(src);
            // next_temp_'i en az slot+1'e getir
            if (next_temp_ <= slot) next_temp_ = slot + 1;
        }
        int dst = next_temp_++;
        if (next_temp_ > peak_temp_) peak_temp_ = next_temp_;
        emit(ROp::BUILD_LIST, static_cast<uint8_t>(dst),
             static_cast<uint8_t>(base),
             static_cast<uint8_t>(count), ln);
        next_temp_ = dst + 1;
        if (next_temp_ > peak_temp_) peak_temp_ = next_temp_;
        return dst;
    }

    int emit_e(const MapLit& n, int line) {
        int ln    = line ? line : n.line;
        int base  = next_temp_;
        int n_pairs = static_cast<int>(n.pairs.size());
        for (int i = 0; i < n_pairs; i++) {
            // key slot = base + i*2, val slot = base + i*2 + 1
            int kslot = base + i * 2;
            int vslot = base + i * 2 + 1;
            while (next_temp_ <= kslot) alloc_temp();
            int ksrc = emit_expr(*n.pairs[static_cast<std::size_t>(i)].first, ln);
            if (ksrc != kslot)
                emit(ROp::MOVE, static_cast<uint8_t>(kslot),
                     static_cast<uint8_t>(ksrc), 0, ln);
            if (ksrc >= n_locals_ && ksrc != kslot) free_temp(ksrc);
            if (next_temp_ <= kslot) next_temp_ = kslot + 1;

            while (next_temp_ <= vslot) alloc_temp();
            int vsrc = emit_expr(*n.pairs[static_cast<std::size_t>(i)].second, ln);
            if (vsrc != vslot)
                emit(ROp::MOVE, static_cast<uint8_t>(vslot),
                     static_cast<uint8_t>(vsrc), 0, ln);
            if (vsrc >= n_locals_ && vsrc != vslot) free_temp(vsrc);
            if (next_temp_ <= vslot) next_temp_ = vslot + 1;
        }
        int dst = next_temp_++;
        if (next_temp_ > peak_temp_) peak_temp_ = next_temp_;
        emit(ROp::BUILD_MAP, static_cast<uint8_t>(dst),
             static_cast<uint8_t>(base),
             static_cast<uint8_t>(n_pairs), ln);
        next_temp_ = dst + 1;
        if (next_temp_ > peak_temp_) peak_temp_ = next_temp_;
        return dst;
    }

    int emit_e(const RangeExpr& n, int line) {
        // MAKE_RANGE rA, rB, rC:
        //   rB=start_reg, rC=(end_reg | inclusive<<7), step=regs[end_reg+1]
        // s/e/st must be consecutive — allocate directly to guarantee this.
        // Avoid MOVE by emitting literals directly into their slots.
        int ln = line ? line : n.line;

        // Allocate three consecutive regs: s, e=s+1, st=s+2
        int s  = alloc_temp();  // start
        int e  = alloc_temp();  // end   (must == s+1)
        int st = alloc_temp();  // step  (must == s+2)

        // Emit start into s
        if (auto* nl = std::get_if<NumberLit>(&n.start->v)) {
            Value sv = nl->is_int ? Value::make_int(nl->ival) : Value::make_float(nl->value);
            emit_Bx(ROp::LOAD_K,(uint8_t)s,(uint16_t)co_->add_const(sv),ln);
        } else {
            int tmp = emit_expr(*n.start, ln);
            if (tmp != s) { emit(ROp::MOVE,(uint8_t)s,(uint8_t)tmp,0,ln); free_temp(tmp); }
        }

        // Emit end into e
        if (auto* nl = std::get_if<NumberLit>(&n.end->v)) {
            Value ev = nl->is_int ? Value::make_int(nl->ival) : Value::make_float(nl->value);
            emit_Bx(ROp::LOAD_K,(uint8_t)e,(uint16_t)co_->add_const(ev),ln);
        } else {
            int tmp = emit_expr(*n.end, ln);
            if (tmp != e) { emit(ROp::MOVE,(uint8_t)e,(uint8_t)tmp,0,ln); free_temp(tmp); }
        }

        // Emit step into st
        if (n.step) {
            if (auto* nl = std::get_if<NumberLit>(&n.step->v)) {
                Value stv = nl->is_int ? Value::make_int(nl->ival) : Value::make_float(nl->value);
                emit_Bx(ROp::LOAD_K,(uint8_t)st,(uint16_t)co_->add_const(stv),ln);
            } else {
                int tmp = emit_expr(*n.step, ln);
                if (tmp != st) { emit(ROp::MOVE,(uint8_t)st,(uint8_t)tmp,0,ln); free_temp(tmp); }
            }
        } else {
            emit_Bx(ROp::LOAD_K,(uint8_t)st,(uint16_t)co_->add_const(Value::make_int(1)),ln);
        }

        uint8_t end_enc = (uint8_t)e | (n.inclusive ? 0x80u : 0x00u);
        int dst = alloc_temp();
        emit(ROp::MAKE_RANGE,(uint8_t)dst,(uint8_t)s,end_enc,ln);
        free_temp(st); free_temp(e); free_temp(s);
        return dst;
    }

    int emit_e(const LambdaExpr& n, int line) {
        int ln = line ? line : n.line;
        std::vector<Param> params;
        for (const auto& p : n.params) params.push_back({p, std::nullopt});

        bool has_fvs = false;
        CodeObject* lco;

        if (n.is_block) {
            // Block body: fn(x) { stmts } — compile_fn ile tam closure desteği
            lco = compile_fn("<lambda>", params, n.block_body, &has_fvs);
        } else {
            // Expression body: fn(x) => expr
            // Tek ReturnStmt oluştur
            StmtList body;
            // Kopyalamak için ExprPtr kullanamayız, compile_fn'ye giremeyiz.
            // Alternatif: inline compile (mevcut yaklaşım)
            CodeObject* saved_co   = co_;
            int saved_nl           = n_locals_;
            int saved_temp         = next_temp_;
            int saved_peak         = peak_temp_;
            int saved_tbase        = temps_base_;
            auto saved_cmap        = cell_slot_map_;
            auto saved_fvmap       = freevar_map_;
            auto saved_fvs_v       = freevars_;
            auto saved_enc         = enclosing_locals_;

            lco = new CodeObject("<lambda>", false);
            lco->is_register_vm = true;
            lco->n_locals = static_cast<int>(n.params.size());
            for (int i = 0; i < static_cast<int>(n.params.size()); i++) {
                lco->params.push_back(n.params[static_cast<std::size_t>(i)]);
                lco->varnames.push_back(n.params[static_cast<std::size_t>(i)]);
                lco->slot_map[n.params[static_cast<std::size_t>(i)]] = i;
            }
            // Arrow lambda freevar analysis
            std::vector<std::string> lambda_locals;
            for (auto& p : n.params) lambda_locals.push_back(p);
            std::vector<std::string> outer;
            if (saved_co) for (auto& vn : saved_co->varnames) outer.push_back(vn);
            for (auto& o : saved_enc) outer.push_back(o);
            std::vector<std::string> fvs_found;
            std::function<void(const ExprNode&)> find_fvs = [&](const ExprNode& e) {
                std::visit([&](const auto& en) {
                    using ET = std::decay_t<decltype(en)>;
                    if constexpr (std::is_same_v<ET, Ident>) {
                        bool isp = false;
                        for (auto& p : lambda_locals) if (p==en.name){isp=true;break;}
                        if (!isp) {
                            bool in_outer = false;
                            for (auto& o : outer) if (o==en.name){in_outer=true;break;}
                            if (in_outer || saved_cmap.count(en.name)) {
                                bool already = false;
                                for (auto& f : fvs_found) if (f==en.name){already=true;break;}
                                if (!already) fvs_found.push_back(en.name);
                            }
                        }
                    }
                    if constexpr (std::is_same_v<ET, BinOp>)   {find_fvs(*en.left);find_fvs(*en.right);}
                    if constexpr (std::is_same_v<ET, UnaryOp>)  find_fvs(*en.operand);
                    if constexpr (std::is_same_v<ET, FnCall>)   {find_fvs(*en.callee);for(auto&a:en.args)find_fvs(*a);}
                    if constexpr (std::is_same_v<ET, MethodCallExpr>) {find_fvs(*en.obj);for(auto&a:en.args)find_fvs(*a);}
                    if constexpr (std::is_same_v<ET, IndexExpr>) {find_fvs(*en.obj);find_fvs(*en.idx);}
                    if constexpr (std::is_same_v<ET, AttrExpr>)  find_fvs(*en.obj);
                    if constexpr (std::is_same_v<ET, ListLit>)   for(auto&el:en.elements)find_fvs(*el);
                }, e.v);
            };
            find_fvs(*n.body);
            lco->freevars = fvs_found;
            has_fvs = !fvs_found.empty();

            co_           = lco;
            n_locals_     = static_cast<int>(n.params.size());
            next_temp_    = n_locals_;
            peak_temp_    = n_locals_;
            temps_base_   = n_locals_;
            cell_slot_map_.clear();
            freevar_map_.clear(); freevars_.clear();
            for (int i = 0; i < (int)fvs_found.size(); i++) {
                freevar_map_[fvs_found[static_cast<std::size_t>(i)]] = i;
                freevars_.push_back(fvs_found[static_cast<std::size_t>(i)]);
            }
            enclosing_locals_ = outer;

            int ret = emit_expr(*n.body, ln);
            emit(ROp::RETURN, static_cast<uint8_t>(ret), 0, 0, ln);
            emit(ROp::RETURN_NULL, 0, 0, 0, ln);
            lco->n_regs = peak_temp_;

            co_               = saved_co;
            n_locals_         = saved_nl;
            next_temp_        = saved_temp;
            peak_temp_        = saved_peak;
            temps_base_       = saved_tbase;
            cell_slot_map_    = std::move(saved_cmap);
            freevar_map_      = std::move(saved_fvmap);
            freevars_         = std::move(saved_fvs_v);
            enclosing_locals_ = std::move(saved_enc);
        }

        std::vector<std::string> fvs = lco->freevars;
        int ci = co_->add_const(Value::make_pointer(lco));
        lco->release();
        int r = alloc_temp();
        if (has_fvs && !fvs.empty()) {
            emit_Bx(ROp::MAKE_CLOSURE, static_cast<uint8_t>(r),
                    static_cast<uint16_t>(ci), ln);
            emit_upvalue_captures(r, fvs, ln);
        } else {
            emit_Bx(ROp::LOAD_K, static_cast<uint8_t>(r),
                    static_cast<uint16_t>(ci), ln);
        }
        return r;
    }

    int emit_e(const PipeExpr& n, int line) {
        // left |> right → right(left)
        int ln    = line ? line : n.line;
        int left  = emit_expr(*n.left, ln);
        int right = emit_expr(*n.right, ln);
        int base  = left;
        emit(ROp::CALL, static_cast<uint8_t>(right),
             static_cast<uint8_t>(base), 1, ln);
        free_temp(left);
        return right;
    }

    int emit_e(const AwaitExpr& n, int line) {
        int ln = line ? line : n.line;
        int r  = emit_expr(*n.value, ln);
        // AWAIT opcode — register VM'de henüz tam destek yok
        return r;
    }
};
