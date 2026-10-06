#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// Pollux v4.9 — ast.h
//
// ast_nodes.py'nin C++ portu.
//
// Tasarım kararları:
//   · std::unique_ptr<Node> ile sahiplik — arena yok (faz 4.9 yeterli)
//   · std::variant<tüm node türleri> → ExprNode ve StmtNode alias'ları
//   · Visitor pattern yok — TypeChecker ve Compiler doğrudan std::visit kullanır
//   · Her node'da int line alanı (hata mesajları için)
// ══════════════════════════════════════════════════════════════════════════════
#include <string>
#include <vector>
#include <memory>
#include <variant>
#include <optional>
#include <cstdint>


// ── Forward declaration ───────────────────────────────────────────────────────
struct ExprNode;   // variant over all expression node types
struct StmtNode;   // variant over all statement node types

using ExprPtr  = std::unique_ptr<ExprNode>;
using StmtPtr  = std::unique_ptr<StmtNode>;
using ExprList = std::vector<ExprPtr>;
using StmtList = std::vector<StmtPtr>;


// ── f-string part (mirrors lexer FStrPart) ────────────────────────────────────
struct AstFStrPart {
    enum class Kind : uint8_t { Lit, Expr } kind;
    std::string text;   // Lit: literal text; Expr: raw expression source
};


// ══════════════════════════════════════════════════════════════════════════════
// Expression nodes
// ══════════════════════════════════════════════════════════════════════════════

struct NumberLit  { double value;  int line = 0; bool is_int = true; int64_t ival = 0; };
struct StrLit     { std::string value; int line = 0; };
struct FStrLit    { std::vector<AstFStrPart> parts; int line = 0; };
struct BoolLit    { bool value; int line = 0; };
struct NullLit    { int line = 0; };

struct Ident      { std::string name; int line = 0; };

struct BinOp {
    std::string op;
    ExprPtr left, right;
    int line = 0;
};

struct UnaryOp {
    std::string op;
    ExprPtr operand;
    int line = 0;
};

struct FnCall {
    ExprPtr callee;
    ExprList args;
    int line = 0;
};

struct IndexExpr {
    ExprPtr obj, idx;
    int line = 0;
};

struct AttrExpr {
    ExprPtr obj;
    std::string name;
    int line = 0;
};

struct MethodCallExpr {
    ExprPtr obj;
    std::string method;
    ExprList args;
    int line = 0;
};

struct ListLit {
    ExprList elements;
    int line = 0;
};

struct MapLit {
    std::vector<std::pair<ExprPtr, ExprPtr>> pairs;
    int line = 0;
};

struct RangeExpr {
    ExprPtr start, end;
    bool inclusive = false;
    ExprPtr step;   // nullptr = no step
    int line = 0;
};

struct LambdaExpr {
    std::vector<std::string> params;
    ExprPtr  body;         // expression body: fn(x) => expr
    StmtList block_body;   // block body: fn(x) { stmts }
    bool     is_block = false;
    int line = 0;
};

struct PipeExpr {
    ExprPtr left, right;
    int line = 0;
};

struct AwaitExpr {
    ExprPtr value;
    int line = 0;
};

// Variant over all expression types
using ExprVariant = std::variant<
    NumberLit,
    StrLit,
    FStrLit,
    BoolLit,
    NullLit,
    Ident,
    BinOp,
    UnaryOp,
    FnCall,
    IndexExpr,
    AttrExpr,
    MethodCallExpr,
    ListLit,
    MapLit,
    RangeExpr,
    LambdaExpr,
    PipeExpr,
    AwaitExpr
>;

struct ExprNode {
    ExprVariant v;
    template<typename T>
    explicit ExprNode(T&& val) : v(std::forward<T>(val)) {}
};

// Factory helpers
template<typename T, typename... Args>
ExprPtr make_expr(Args&&... args) {
    return std::make_unique<ExprNode>(T{std::forward<Args>(args)...});
}


// ══════════════════════════════════════════════════════════════════════════════
// Statement nodes
// ══════════════════════════════════════════════════════════════════════════════

struct Param {
    std::string name;
    std::optional<std::string> type_hint;
};

// ─────────────────────────────────────────────────────────────────────────────

struct LetStmt {
    std::string name;
    ExprPtr     value;
    bool        mutable_  = true;
    bool        constant  = false;
    std::optional<std::string> type_hint;
    int line = 0;
};

struct AssignStmt {
    ExprPtr target;   // Ident, IndexExpr, or AttrExpr
    std::string op;   // "=" "+=" "-=" "*=" "/="
    ExprPtr value;
    int line = 0;
};

struct PrintStmt {
    ExprPtr value;
    int line = 0;
};

struct ReturnStmt {
    ExprPtr value;   // nullptr = return null
    int line = 0;
};

struct IfStmt {
    ExprPtr condition;
    StmtList body;
    StmtList else_body;   // empty = no else
    int line = 0;
};

struct WhileStmt {
    ExprPtr condition;
    StmtList body;
    int line = 0;
};

struct ForStmt {
    std::string var;
    ExprPtr     iterable;
    StmtList    body;
    bool        parallel = false;
    int line = 0;
};

struct MatchArm {
    ExprPtr     pattern;   // nullptr = wildcard (_)
    StmtList    body;
};

struct MatchStmt {
    ExprPtr value;
    std::vector<MatchArm> arms;
    int line = 0;
};

struct TryCatch {
    StmtList try_body;
    std::string err_var;
    StmtList catch_body;
    int line = 0;
};

struct RaiseStmt {
    ExprPtr value;
    int line = 0;
};

struct ImportStmt {
    std::string module;
    std::optional<std::string> alias;
    int line = 0;
};

struct FromImportStmt {
    std::string module;
    std::vector<std::pair<std::string, std::optional<std::string>>> names;
    int line = 0;
};

struct ExprStmt {
    ExprPtr expr;
    int line = 0;
};

// ── Declarations ─────────────────────────────────────────────────────────────

struct FnDecl {
    std::string name;
    std::vector<Param> params;
    StmtList body;
    std::optional<std::string> return_type;
    int line = 0;
};

struct StructDecl {
    std::string name;
    std::vector<std::string> fields;
    int line = 0;
};

struct StructMethodDecl {
    std::string struct_name;
    std::string method_name;
    std::vector<Param> params;
    StmtList body;
    std::optional<std::string> return_type;
    int line = 0;
};

struct SpawnStmt {
    ExprPtr call;   // FnCall or MethodCallExpr
    int line = 0;
};
struct BreakStmt    { int line = 0; };
struct ContinueStmt { int line = 0; };

// Variant over all statement / declaration types
using StmtVariant = std::variant<
    LetStmt,
    AssignStmt,
    PrintStmt,
    ReturnStmt,
    IfStmt,
    WhileStmt,
    ForStmt,
    MatchStmt,
    TryCatch,
    RaiseStmt,
    ImportStmt,
    FromImportStmt,
    ExprStmt,
    FnDecl,
    StructDecl,
    StructMethodDecl,
    SpawnStmt,
    BreakStmt,
    ContinueStmt
>;

struct StmtNode {
    StmtVariant v;
    template<typename T>
    explicit StmtNode(T&& val) : v(std::forward<T>(val)) {}
};

template<typename T, typename... Args>
StmtPtr make_stmt(Args&&... args) {
    return std::make_unique<StmtNode>(T{std::forward<Args>(args)...});
}

// ── Top-level program ─────────────────────────────────────────────────────────

struct Program {
    StmtList declarations;
};
