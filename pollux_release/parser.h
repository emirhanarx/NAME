#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// Pollux v4.9 — parser.h
//
// parser.py'nin C++ portu.  Recursive descent, aynı gramer kuralları.
//
// Öncelik sırası (düşükten yükseğe):
//   pipe  (|>)
//   or
//   and
//   not
//   cmp   (== != < > <= >=)
//   bitor (|)
//   bitxor(^)
//   bitand(&)
//   shift (<< >>)
//   add   (+ -)  [range da buradan çıkar: .. ..=]
//   mul   (* / %)
//   unary (- ~ await)
//   postfix ([] . .method() ())
//   primary
// ══════════════════════════════════════════════════════════════════════════════
#include "lexer.h"
#include "ast.h"
#include <string>
#include <vector>
#include <stdexcept>
#include <initializer_list>


// ── Parse hatası ──────────────────────────────────────────────────────────────

struct ParseError : std::runtime_error {
    int line, col;
    ParseError(const std::string& msg, int ln, int c = 0)
        : std::runtime_error(msg), line(ln), col(c) {}
};


// ══════════════════════════════════════════════════════════════════════════════
// Parser
// ══════════════════════════════════════════════════════════════════════════════

class Parser {
public:
    // tokens: output of Lexer::tokenize() — must include EOF_ at end.
    // source_lines: optional, for error display.
    explicit Parser(std::vector<Token> tokens,
                    std::vector<std::string> source_lines = {})
        : source_lines_(std::move(source_lines))
    {
        // Python parser skips NEWLINE and SEMICOLON
        for (auto& t : tokens)
            if (t.type != TT::NEWLINE && t.type != TT::SEMICOLON)
                tokens_.push_back(std::move(t));
    }

    // Main entry: parse top-level program.
    // Throws ParseError on syntax errors.
    Program parse();

    // Public expression parser — used by Compiler for f-string subexpressions.
    ExprPtr parse_expr_public() { return parse_pipe(); }

private:
    std::vector<Token>       tokens_;
    std::vector<std::string> source_lines_;
    std::size_t              pos_ = 0;

    // ── Cursor helpers ────────────────────────────────────────────────────────

    const Token& cur() const noexcept { return tokens_[pos_]; }

    const Token& peek(int n = 1) const noexcept {
        std::size_t p = pos_ + static_cast<std::size_t>(n);
        return p < tokens_.size() ? tokens_[p] : tokens_.back();
    }

    Token adv() {
        Token t = tokens_[pos_];
        if (pos_ < tokens_.size() - 1) ++pos_;
        return t;
    }

    bool match(TT t) const noexcept { return cur().type == t; }

    bool match_any(std::initializer_list<TT> ts) const noexcept {
        for (auto t : ts) if (cur().type == t) return true;
        return false;
    }

    Token expect(TT t, const char* msg = nullptr) {
        if (cur().type != t) {
            std::string m = msg ? msg :
                (std::string("expected '") + tt_name(t) + "', got '" + tt_name(cur().type) + "'");
            throw error(m, cur().line);
        }
        return adv();
    }

    ParseError error(const std::string& msg, int line) const {
        std::string full = "\n  line " + std::to_string(line) + ": " + msg;
        if (!source_lines_.empty() && line > 0 &&
            line <= static_cast<int>(source_lines_.size())) {
            full += "\n  │ " + source_lines_[static_cast<std::size_t>(line - 1)];
            full += "\n  └─ burada";
        }
        return ParseError(full, line);
    }

    // ── Top-level ─────────────────────────────────────────────────────────────

    StmtPtr parse_top();
    StmtPtr parse_fn_decl();
    StmtPtr parse_struct_decl();
    StmtPtr parse_struct_method_decl();
    StmtPtr parse_import_stmt();
    StmtPtr parse_from_import_stmt();

    // ── Statements ────────────────────────────────────────────────────────────

    StmtPtr  parse_stmt();
    StmtList parse_block();
    StmtPtr  parse_let_stmt();
    StmtPtr  parse_if_stmt();
    StmtPtr  parse_while_stmt();
    StmtPtr  parse_for_stmt();
    StmtPtr  parse_return_stmt();
    StmtPtr  parse_print_stmt();
    StmtPtr  parse_match_stmt();
    StmtPtr  parse_try_stmt();
    StmtPtr  parse_raise_stmt();
    StmtPtr  parse_spawn_stmt();

    // ── Expressions (precedence ladder) ──────────────────────────────────────

    ExprPtr parse_pipe();
    ExprPtr parse_expr();
    ExprPtr parse_or();
    ExprPtr parse_and();
    ExprPtr parse_not();
    ExprPtr parse_cmp();
    ExprPtr parse_bitor();
    ExprPtr parse_bitxor();
    ExprPtr parse_bitand();
    ExprPtr parse_shift();
    ExprPtr parse_add();
    ExprPtr parse_mul();
    ExprPtr parse_unary();
    ExprPtr parse_postfix();
    ExprPtr parse_primary();

    ExprList parse_arg_list();

    // ── Param helper ─────────────────────────────────────────────────────────

    std::vector<Param> parse_params();
};


// ══════════════════════════════════════════════════════════════════════════════
// Implementation (header-only)
// ══════════════════════════════════════════════════════════════════════════════

inline Program Parser::parse() {
    Program prog;
    while (!match(TT::EOF_))
        prog.declarations.push_back(parse_top());
    return prog;
}

// ── Top-level ─────────────────────────────────────────────────────────────────

inline StmtPtr Parser::parse_top() {
    // fn Vec2.len(...)  → struct method
    if (match(TT::FN) && peek().type == TT::IDENT && peek(2).type == TT::DOT)
        return parse_struct_method_decl();
    if (match(TT::FN))     return parse_fn_decl();
    if (match(TT::STRUCT)) return parse_struct_decl();
    if (match(TT::IMPORT)) return parse_import_stmt();
    if (match(TT::FROM))   return parse_from_import_stmt();
    return parse_stmt();
}

// ── Declarations ──────────────────────────────────────────────────────────────

inline std::vector<Param> Parser::parse_params() {
    std::vector<Param> params;
    while (!match(TT::RPAREN) && !match(TT::EOF_)) {
        Param p;
        p.name = expect(TT::IDENT).as_str();
        if (match(TT::COLON)) { adv(); p.type_hint = expect(TT::IDENT).as_str(); }
        params.push_back(std::move(p));
        if (match(TT::COMMA)) adv();
    }
    return params;
}

inline StmtPtr Parser::parse_fn_decl() {
    int ln = cur().line;
    expect(TT::FN);
    FnDecl fn;
    fn.line = ln;
    fn.name = expect(TT::IDENT).as_str();
    expect(TT::LPAREN);
    fn.params = parse_params();
    expect(TT::RPAREN);
    if (match(TT::ARROW)) { adv(); fn.return_type = expect(TT::IDENT).as_str(); }
    fn.body = parse_block();
    return make_stmt<FnDecl>(std::move(fn));
}

inline StmtPtr Parser::parse_struct_decl() {
    int ln = cur().line;
    expect(TT::STRUCT);
    StructDecl sd;
    sd.line = ln;
    sd.name = expect(TT::IDENT).as_str();
    expect(TT::LBRACE);
    while (!match(TT::RBRACE) && !match(TT::EOF_)) {
        sd.fields.push_back(expect(TT::IDENT).as_str());
        if (match(TT::COMMA)) adv();
    }
    expect(TT::RBRACE);
    return make_stmt<StructDecl>(std::move(sd));
}

inline StmtPtr Parser::parse_struct_method_decl() {
    int ln = cur().line;
    expect(TT::FN);
    StructMethodDecl smd;
    smd.line        = ln;
    smd.struct_name = expect(TT::IDENT).as_str();
    expect(TT::DOT);
    smd.method_name = expect(TT::IDENT).as_str();
    expect(TT::LPAREN);
    smd.params = parse_params();
    expect(TT::RPAREN);
    if (match(TT::ARROW)) { adv(); smd.return_type = expect(TT::IDENT).as_str(); }
    smd.body = parse_block();
    return make_stmt<StructMethodDecl>(std::move(smd));
}

inline StmtPtr Parser::parse_import_stmt() {
    int ln = cur().line;
    expect(TT::IMPORT);
    ImportStmt is;
    is.line   = ln;
    is.module = expect(TT::IDENT).as_str();
    while (match(TT::DOT)) { adv(); is.module += '.' + expect(TT::IDENT).as_str(); }
    if (match(TT::AS)) { adv(); is.alias = expect(TT::IDENT).as_str(); }
    return make_stmt<ImportStmt>(std::move(is));
}

inline StmtPtr Parser::parse_from_import_stmt() {
    int ln = cur().line;
    expect(TT::FROM);
    FromImportStmt fi;
    fi.line   = ln;
    fi.module = expect(TT::IDENT).as_str();
    while (match(TT::DOT)) { adv(); fi.module += '.' + expect(TT::IDENT).as_str(); }
    expect(TT::IMPORT);
    do {
        if (!fi.names.empty()) adv();  // consume comma
        std::string n = expect(TT::IDENT).as_str();
        std::optional<std::string> a;
        if (match(TT::AS)) { adv(); a = expect(TT::IDENT).as_str(); }
        fi.names.push_back({n, a});
    } while (match(TT::COMMA));
    return make_stmt<FromImportStmt>(std::move(fi));
}

// ── Statements ────────────────────────────────────────────────────────────────

inline StmtList Parser::parse_block() {
    expect(TT::LBRACE);
    StmtList stmts;
    while (!match(TT::RBRACE) && !match(TT::EOF_))
        stmts.push_back(parse_stmt());
    expect(TT::RBRACE);
    return stmts;
}

inline StmtPtr Parser::parse_stmt() {
    if (match_any({TT::LET, TT::MUT, TT::CONST})) return parse_let_stmt();
    if (match(TT::IF))      return parse_if_stmt();
    if (match(TT::WHILE))   return parse_while_stmt();
    if (match(TT::FOR) || (match(TT::PARALLEL) && peek().type == TT::FOR))
                             return parse_for_stmt();
    if (match_any({TT::RETURN, TT::RET})) return parse_return_stmt();
    if (match(TT::PRINT))   return parse_print_stmt();
    if (match(TT::MATCH))   return parse_match_stmt();
    if (match(TT::TRY))     return parse_try_stmt();
    if (match(TT::RAISE))   return parse_raise_stmt();
    if (match(TT::FN))      return parse_fn_decl();
    if (match(TT::STRUCT))  return parse_struct_decl();
    if (match(TT::IMPORT))  return parse_import_stmt();
    if (match(TT::FROM))    return parse_from_import_stmt();
    if (match(TT::SPAWN))   return parse_spawn_stmt();
    if (cur().type == TT::BREAK) {
        int ln = cur().line; adv();
        return std::make_unique<StmtNode>(BreakStmt{ln});
    }
    if (cur().type == TT::CONTINUE) {
        int ln = cur().line; adv();
        return std::make_unique<StmtNode>(ContinueStmt{ln});
    }

    int ln = cur().line;
    ExprPtr expr = parse_pipe();

    // Assignment or compound assignment
    if (match_any({TT::ASSIGN, TT::PLUS_EQ, TT::MINUS_EQ, TT::STAR_EQ, TT::SLASH_EQ})) {
        std::string op = tt_name(cur().type); adv();
        ExprPtr val = parse_pipe();
        AssignStmt as;
        as.target = std::move(expr);
        as.op     = op;
        as.value  = std::move(val);
        as.line   = ln;
        return make_stmt<AssignStmt>(std::move(as));
    }

    ExprStmt es;
    es.expr = std::move(expr);
    es.line = ln;
    return make_stmt<ExprStmt>(std::move(es));
}

inline StmtPtr Parser::parse_let_stmt() {
    int ln = cur().line;
    TT kind = adv().type;
    LetStmt ls;
    ls.line      = ln;
    ls.mutable_  = (kind == TT::MUT);
    ls.constant  = (kind == TT::CONST);
    ls.name      = expect(TT::IDENT).as_str();
    if (match(TT::COLON)) { adv(); ls.type_hint = expect(TT::IDENT).as_str(); }
    expect(TT::ASSIGN);
    ls.value = parse_pipe();
    return make_stmt<LetStmt>(std::move(ls));
}

inline StmtPtr Parser::parse_if_stmt() {
    int ln = cur().line;
    expect(TT::IF);
    IfStmt is;
    is.line      = ln;
    is.condition = parse_pipe();
    is.body      = parse_block();
    if (match(TT::ELSE)) {
        adv();
        if (match(TT::IF)) {
            is.else_body.push_back(parse_if_stmt());
        } else {
            is.else_body = parse_block();
        }
    }
    return make_stmt<IfStmt>(std::move(is));
}

inline StmtPtr Parser::parse_while_stmt() {
    int ln = cur().line;
    expect(TT::WHILE);
    WhileStmt ws;
    ws.line      = ln;
    ws.condition = parse_pipe();
    ws.body      = parse_block();
    return make_stmt<WhileStmt>(std::move(ws));
}

inline StmtPtr Parser::parse_for_stmt() {
    int ln = cur().line;
    ForStmt fs;
    fs.line = ln;
    if (match(TT::PARALLEL)) { adv(); fs.parallel = true; }
    expect(TT::FOR);
    fs.var      = expect(TT::IDENT).as_str();
    expect(TT::IN);
    fs.iterable = parse_pipe();
    fs.body     = parse_block();
    return make_stmt<ForStmt>(std::move(fs));
}

inline StmtPtr Parser::parse_return_stmt() {
    int ln = cur().line;
    adv();  // return / ret
    ReturnStmt rs;
    rs.line = ln;
    if (!match_any({TT::RBRACE, TT::EOF_}))
        rs.value = parse_pipe();
    return make_stmt<ReturnStmt>(std::move(rs));
}

inline StmtPtr Parser::parse_print_stmt() {
    int ln = cur().line;
    expect(TT::PRINT);
    expect(TT::LPAREN);
    PrintStmt ps;
    ps.line  = ln;
    ps.value = parse_pipe();
    expect(TT::RPAREN);
    return make_stmt<PrintStmt>(std::move(ps));
}

inline StmtPtr Parser::parse_match_stmt() {
    int ln = cur().line;
    expect(TT::MATCH);
    MatchStmt ms;
    ms.line  = ln;
    ms.value = parse_pipe();
    expect(TT::LBRACE);
    while (!match(TT::RBRACE) && !match(TT::EOF_)) {
        MatchArm arm;
        // wildcard
        if (match(TT::IDENT) && cur().as_str() == "_") {
            adv();
            arm.pattern = nullptr;
        } else {
            arm.pattern = parse_pipe();
        }
        expect(TT::FAT_ARROW);
        if (match(TT::LBRACE)) arm.body = parse_block();
        else                   arm.body.push_back(parse_stmt());
        ms.arms.push_back(std::move(arm));
        if (match(TT::COMMA)) adv();
    }
    expect(TT::RBRACE);
    return make_stmt<MatchStmt>(std::move(ms));
}

inline StmtPtr Parser::parse_try_stmt() {
    int ln = cur().line;
    expect(TT::TRY);
    TryCatch tc;
    tc.line       = ln;
    tc.try_body   = parse_block();
    expect(TT::CATCH);
    tc.err_var    = expect(TT::IDENT).as_str();
    tc.catch_body = parse_block();
    return make_stmt<TryCatch>(std::move(tc));
}

inline StmtPtr Parser::parse_raise_stmt() {
    int ln = cur().line;
    expect(TT::RAISE);
    RaiseStmt rs;
    rs.line  = ln;
    rs.value = parse_pipe();
    return make_stmt<RaiseStmt>(std::move(rs));
}

inline StmtPtr Parser::parse_spawn_stmt() {
    int ln = cur().line;
    expect(TT::SPAWN);
    SpawnStmt ss;
    ss.line = ln;
    ss.call = parse_pipe();
    return make_stmt<SpawnStmt>(std::move(ss));
}

// ── Expressions ───────────────────────────────────────────────────────────────

inline ExprList Parser::parse_arg_list() {
    ExprList args;
    while (!match(TT::RPAREN) && !match(TT::EOF_)) {
        args.push_back(parse_pipe());
        if (match(TT::COMMA)) adv();
    }
    return args;
}

inline ExprPtr Parser::parse_pipe() {
    ExprPtr left = parse_expr();
    while (match(TT::PIPE_GT)) {
        adv();
        ExprPtr right = parse_primary();
        PipeExpr pe;
        pe.left  = std::move(left);
        pe.right = std::move(right);
        left = std::make_unique<ExprNode>(std::move(pe));
    }
    return left;
}

inline ExprPtr Parser::parse_expr()   { return parse_or(); }

inline ExprPtr Parser::parse_or() {
    ExprPtr l = parse_and();
    while (match(TT::OR)) {
        std::string op = tt_name(adv().type);
        BinOp b; b.op = op; b.left = std::move(l); b.right = parse_and();
        l = std::make_unique<ExprNode>(std::move(b));
    }
    return l;
}

inline ExprPtr Parser::parse_and() {
    ExprPtr l = parse_not();
    while (match(TT::AND)) {
        std::string op = tt_name(adv().type);
        BinOp b; b.op = op; b.left = std::move(l); b.right = parse_not();
        l = std::make_unique<ExprNode>(std::move(b));
    }
    return l;
}

inline ExprPtr Parser::parse_not() {
    if (match(TT::NOT)) {
        int ln = cur().line; adv();
        UnaryOp u; u.op = "not"; u.operand = parse_not(); u.line = ln;
        return std::make_unique<ExprNode>(std::move(u));
    }
    return parse_cmp();
}

inline ExprPtr Parser::parse_cmp() {
    ExprPtr l = parse_bitor();
    while (match_any({TT::EQ, TT::NEQ, TT::LT, TT::GT, TT::LTE, TT::GTE})) {
        std::string op = tt_name(cur().type); adv();
        BinOp b; b.op = op; b.left = std::move(l); b.right = parse_bitor();
        l = std::make_unique<ExprNode>(std::move(b));
    }
    return l;
}

inline ExprPtr Parser::parse_bitor() {
    ExprPtr l = parse_bitxor();
    while (match(TT::PIPE)) {
        adv();
        BinOp b; b.op = "|"; b.left = std::move(l); b.right = parse_bitxor();
        l = std::make_unique<ExprNode>(std::move(b));
    }
    return l;
}

inline ExprPtr Parser::parse_bitxor() {
    ExprPtr l = parse_bitand();
    while (match(TT::CARET)) {
        adv();
        BinOp b; b.op = "^"; b.left = std::move(l); b.right = parse_bitand();
        l = std::make_unique<ExprNode>(std::move(b));
    }
    return l;
}

inline ExprPtr Parser::parse_bitand() {
    ExprPtr l = parse_shift();
    while (match(TT::AMP)) {
        adv();
        BinOp b; b.op = "&"; b.left = std::move(l); b.right = parse_shift();
        l = std::make_unique<ExprNode>(std::move(b));
    }
    return l;
}

inline ExprPtr Parser::parse_shift() {
    ExprPtr l = parse_add();
    while (match_any({TT::LSHIFT, TT::RSHIFT})) {
        std::string op = tt_name(cur().type); adv();
        BinOp b; b.op = op; b.left = std::move(l); b.right = parse_add();
        l = std::make_unique<ExprNode>(std::move(b));
    }
    return l;
}

inline ExprPtr Parser::parse_add() {
    ExprPtr l = parse_mul();
    while (match_any({TT::PLUS, TT::MINUS})) {
        std::string op = tt_name(cur().type); adv();
        BinOp b; b.op = op; b.left = std::move(l); b.right = parse_mul();
        l = std::make_unique<ExprNode>(std::move(b));
    }
    // Range: expr .. expr  or  expr ..= expr
    if (match_any({TT::DOTDOT, TT::DOTDOTEQ})) {
        bool incl = (cur().type == TT::DOTDOTEQ);
        int ln = cur().line; adv();
        ExprPtr end = parse_mul();
        ExprPtr step;
        if (match(TT::STEP)) { adv(); step = parse_mul(); }
        RangeExpr re;
        re.start     = std::move(l);
        re.end       = std::move(end);
        re.inclusive = incl;
        re.step      = std::move(step);
        re.line      = ln;
        return std::make_unique<ExprNode>(std::move(re));
    }
    return l;
}

inline ExprPtr Parser::parse_mul() {
    ExprPtr l = parse_unary();
    while (match_any({TT::STAR, TT::SLASH, TT::IDIV, TT::MOD})) {
        std::string op = tt_name(cur().type); adv();
        BinOp b; b.op = op; b.left = std::move(l); b.right = parse_unary();
        l = std::make_unique<ExprNode>(std::move(b));
    }
    return l;
}

inline ExprPtr Parser::parse_unary() {
    if (match(TT::MINUS)) {
        int ln = cur().line; adv();
        UnaryOp u; u.op = "-"; u.operand = parse_unary(); u.line = ln;
        return std::make_unique<ExprNode>(std::move(u));
    }
    if (match(TT::TILDE)) {
        int ln = cur().line; adv();
        UnaryOp u; u.op = "~"; u.operand = parse_unary(); u.line = ln;
        return std::make_unique<ExprNode>(std::move(u));
    }
    if (match(TT::AWAIT)) {
        int ln = cur().line; adv();
        AwaitExpr ae; ae.value = parse_unary(); ae.line = ln;
        return std::make_unique<ExprNode>(std::move(ae));
    }
    return parse_postfix();
}

inline ExprPtr Parser::parse_postfix() {
    ExprPtr node = parse_primary();
    while (true) {
        if (match(TT::LBRACK)) {
            int ln = cur().line; adv();
            ExprPtr idx = parse_pipe();
            expect(TT::RBRACK);
            IndexExpr ie; ie.obj = std::move(node); ie.idx = std::move(idx); ie.line = ln;
            node = std::make_unique<ExprNode>(std::move(ie));
        } else if (match(TT::DOT)) {
            int ln = cur().line; adv();
            std::string attr = expect(TT::IDENT).as_str();
            if (match(TT::LPAREN)) {
                adv();
                ExprList args = parse_arg_list();
                expect(TT::RPAREN);
                MethodCallExpr mc;
                mc.obj    = std::move(node);
                mc.method = attr;
                mc.args   = std::move(args);
                mc.line   = ln;
                node = std::make_unique<ExprNode>(std::move(mc));
            } else {
                AttrExpr ae; ae.obj = std::move(node); ae.name = attr; ae.line = ln;
                node = std::make_unique<ExprNode>(std::move(ae));
            }
        } else if (match(TT::LPAREN)) {
            // Chained call: f(a)(b)
            int ln = cur().line; adv();
            ExprList args = parse_arg_list();
            expect(TT::RPAREN);
            FnCall fc; fc.callee = std::move(node); fc.args = std::move(args); fc.line = ln;
            node = std::make_unique<ExprNode>(std::move(fc));
        } else {
            break;
        }
    }
    return node;
}

inline ExprPtr Parser::parse_primary() {
    // Lambda: fn(x) => x * x   veya   fn(x) { ret x+1 }
    if (match(TT::FN) && peek().type == TT::LPAREN) {
        int ln = cur().line; adv(); adv();
        std::vector<std::string> params;
        while (!match(TT::RPAREN) && !match(TT::EOF_)) {
            params.push_back(expect(TT::IDENT).as_str());
            if (match(TT::COMMA)) adv();
        }
        expect(TT::RPAREN);
        if (match(TT::FAT_ARROW)) {
            adv(); // => token'ı tüket
            // fn(x) => expr  (expression body)
            LambdaExpr le; le.params = std::move(params); le.body = parse_pipe(); le.line = ln;
            return std::make_unique<ExprNode>(std::move(le));
        } else if (match(TT::LBRACE)) {
            // fn(x) { stmts }  (block body — FnDecl'a benzer şekilde derle)
            // Anonim FnDecl olarak temsil et: isim "__lambda__"
            std::string anon_name = "__lambda__";
            std::vector<Param> fn_params;
            for (auto& p : params) { Param pm; pm.name = p; fn_params.push_back(pm); }
            auto body = parse_block();
            FnDecl fd;
            fd.name   = anon_name;
            fd.params = std::move(fn_params);
            fd.body   = std::move(body);
            fd.line   = ln;
            // FnDecl'ı expression olarak kullanmak için FnExpr yoksa
            // LambdaExpr body'ye tek ReturnStmt koyan bir wrapper yapamayız.
            // En temiz yol: lambda body'yi parse_block ile al, LambdaExpr'e koy.
            // LambdaExpr zaten emit_e'de StmtList olarak derleniyor mu? Kontrol et.
            LambdaExpr le;
            le.params = std::move(params);
            le.line   = ln;
            le.is_block = true;
            le.block_body = std::move(fd.body);
            return std::make_unique<ExprNode>(std::move(le));
        }
        throw ParseError("lambda: '=>' veya '{' bekleniyor", cur().line);
    }

    // Literals
    if (match(TT::INT)) {
        NumberLit nl; nl.is_int = true; nl.ival = cur().as_int();
        nl.value = static_cast<double>(nl.ival); nl.line = cur().line; adv();
        return std::make_unique<ExprNode>(std::move(nl));
    }
    if (match(TT::FLOAT)) {
        NumberLit nl; nl.is_int = false; nl.value = cur().as_float(); nl.line = cur().line; adv();
        return std::make_unique<ExprNode>(std::move(nl));
    }
    if (match(TT::STR)) {
        StrLit sl; sl.value = cur().as_str(); sl.line = cur().line; adv();
        return std::make_unique<ExprNode>(std::move(sl));
    }
    if (match(TT::FSTR)) {
        FStrLit fl; fl.line = cur().line;
        for (auto& p : cur().as_fstr())
            fl.parts.push_back({p.kind == FStrPart::Kind::Lit
                                 ? AstFStrPart::Kind::Lit
                                 : AstFStrPart::Kind::Expr, p.text});
        adv();
        return std::make_unique<ExprNode>(std::move(fl));
    }
    if (match(TT::BOOL)) {
        BoolLit bl; bl.value = cur().as_bool(); bl.line = cur().line; adv();
        return std::make_unique<ExprNode>(std::move(bl));
    }
    if (match(TT::NULL_)) {
        NullLit nl; nl.line = cur().line; adv();
        return std::make_unique<ExprNode>(std::move(nl));
    }

    // List literal [1, 2, 3]
    if (match(TT::LBRACK)) {
        int ln = cur().line; adv();
        ListLit ll; ll.line = ln;
        while (!match(TT::RBRACK) && !match(TT::EOF_)) {
            ll.elements.push_back(parse_pipe());
            if (match(TT::COMMA)) adv();
        }
        expect(TT::RBRACK);
        return std::make_unique<ExprNode>(std::move(ll));
    }

    // Map literal {"key": val}
    if (match(TT::LBRACE)) {
        int ln = cur().line; adv();
        MapLit ml; ml.line = ln;
        while (!match(TT::RBRACE) && !match(TT::EOF_)) {
            ExprPtr k = parse_pipe();
            expect(TT::COLON);
            ExprPtr v = parse_pipe();
            ml.pairs.push_back({std::move(k), std::move(v)});
            if (match(TT::COMMA)) adv();
        }
        expect(TT::RBRACE);
        return std::make_unique<ExprNode>(std::move(ml));
    }

    // Identifier (possibly followed by call — handled in postfix)
    if (match(TT::IDENT)) {
        std::string name = cur().as_str();
        int ln = cur().line; adv();
        // Direct call shorthand (also handled in postfix, but catch here too)
        if (match(TT::LPAREN)) {
            adv();
            ExprList args = parse_arg_list();
            expect(TT::RPAREN);
            FnCall fc;
            fc.callee = std::make_unique<ExprNode>(Ident{name, ln});
            fc.args   = std::move(args);
            fc.line   = ln;
            return std::make_unique<ExprNode>(std::move(fc));
        }
        return std::make_unique<ExprNode>(Ident{name, ln});
    }

    // Parenthesized expression
    if (match(TT::LPAREN)) {
        adv();
        ExprPtr e = parse_pipe();
        expect(TT::RPAREN);
        return e;
    }

    throw error(
        "Unexpected token '" + std::string(tt_name(cur().type)) + "'",
        cur().line);
}
