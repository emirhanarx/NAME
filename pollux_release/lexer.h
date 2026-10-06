#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// Pollux v4.9 — lexer.h
//
// lexer.py'nin C++ portu.  std::string_view ile sıfır kopya tarama.
//
// Token yapısı: type (TT enum), value (std::variant), line, col
// Lexer  sınıfı: tokenize() → std::vector<Token>
//
// Python lexer ile birebir uyum:
//   · Aynı TT enum değerleri (aynı sıra — wire protokol değil, sadece isimler)
//   · Aynı keyword tablosu
//   · f-string parts: vector<FStrPart> {kind, text}
// ══════════════════════════════════════════════════════════════════════════════
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <unordered_map>
#include <stdexcept>
#include <cstdint>


// ── Token türleri ─────────────────────────────────────────────────────────────

enum class TT : uint8_t {
    // Literals
    INT, FLOAT, STR, FSTR, BOOL, IDENT,

    // Keywords
    FN, LET, MUT, CONST,
    IF, ELSE, FOR, IN,
    WHILE, RETURN, RET,
    PRINT, TRUE_, FALSE_, NULL_,
    AND, OR, NOT,
    STRUCT, IMPORT, AS, FROM,
    MATCH, TRY, CATCH, RAISE,
    PARALLEL, STEP,
    SPAWN, AWAIT,
    BREAK, CONTINUE,

    // Arithmetic
    PLUS, MINUS, STAR, SLASH, IDIV, MOD,

    // Bitwise
    AMP, PIPE, CARET, LSHIFT, RSHIFT, TILDE,

    // Comparison
    EQ, NEQ, LT, GT, LTE, GTE,

    // Assignment
    ASSIGN, PLUS_EQ, MINUS_EQ, STAR_EQ, SLASH_EQ,

    // Range
    DOTDOT, DOTDOTEQ,

    // Special operators
    PIPE_GT,    // |>
    FAT_ARROW,  // =>
    ARROW,      // ->
    AT,         // @

    // Delimiters
    LPAREN, RPAREN,
    LBRACE, RBRACE,
    LBRACK, RBRACK,
    COMMA, COLON, DOT, SEMICOLON,

    // Meta
    NEWLINE, EOF_,
};

const char* tt_name(TT t) noexcept;   // → lexer.cpp  (debug / error messages)


// ── f-string part ─────────────────────────────────────────────────────────────
// Python: [('lit','hello'), ('expr','name+1'), ...]
// C++   : vector<FStrPart>

struct FStrPart {
    enum class Kind : uint8_t { Lit, Expr } kind;
    std::string text;
};


// ── Token değeri ──────────────────────────────────────────────────────────────

using TokenValue = std::variant<
    std::monostate,             // no value (keywords, operators, EOF)
    int64_t,                    // INT
    double,                     // FLOAT
    bool,                       // BOOL
    std::string,                // STR, IDENT
    std::vector<FStrPart>       // FSTR
>;


// ── Token ─────────────────────────────────────────────────────────────────────

struct Token {
    TT         type;
    TokenValue value;
    int        line;
    int        col;     // 1-indexed column (for error messages)

    // Convenience accessors
    int64_t                   as_int()   const { return std::get<int64_t>(value); }
    double                    as_float() const { return std::get<double>(value); }
    bool                      as_bool()  const { return std::get<bool>(value); }
    const std::string&        as_str()   const { return std::get<std::string>(value); }
    const std::vector<FStrPart>& as_fstr() const { return std::get<std::vector<FStrPart>>(value); }

    bool is(TT t)                    const noexcept { return type == t; }
    bool is_any(std::initializer_list<TT> ts) const noexcept {
        for (auto t : ts) if (type == t) return true;
        return false;
    }
};


// ── Lexer hatası ──────────────────────────────────────────────────────────────

struct LexerError : std::runtime_error {
    int line, col;
    LexerError(const std::string& msg, int ln, int c)
        : std::runtime_error(msg), line(ln), col(c) {}
};


// ── Keyword tablosu ───────────────────────────────────────────────────────────

inline const std::unordered_map<std::string, TT>& keywords() {
    static const std::unordered_map<std::string, TT> kw = {
        {"fn",       TT::FN},      {"let",      TT::LET},
        {"mut",      TT::MUT},     {"const",    TT::CONST},
        {"if",       TT::IF},      {"else",     TT::ELSE},
        {"for",      TT::FOR},     {"in",       TT::IN},
        {"while",    TT::WHILE},   {"return",   TT::RETURN},
        {"ret",      TT::RET},     {"print",    TT::PRINT},
        {"true",     TT::TRUE_},   {"false",    TT::FALSE_},
        {"null",     TT::NULL_},
        {"and",      TT::AND},     {"or",       TT::OR},
        {"not",      TT::NOT},
        {"struct",   TT::STRUCT},  {"import",   TT::IMPORT},
        {"as",       TT::AS},      {"from",     TT::FROM},
        {"match",    TT::MATCH},   {"try",      TT::TRY},
        {"catch",    TT::CATCH},   {"raise",    TT::RAISE},
        {"parallel", TT::PARALLEL},{"step",     TT::STEP},
        {"spawn",    TT::SPAWN},   {"await",    TT::AWAIT},
        {"break",    TT::BREAK},   {"continue", TT::CONTINUE},
    };
    return kw;
}


// ══════════════════════════════════════════════════════════════════════════════
// Lexer
// ══════════════════════════════════════════════════════════════════════════════

class Lexer {
public:
    // source must outlive tokenize() call (std::string_view borrow).
    explicit Lexer(std::string_view source) : src_(source) {}

    // Main entry point — returns token list ending with EOF_ token.
    // Throws LexerError on invalid input.
    std::vector<Token> tokenize();

private:
    std::string_view src_;
    std::size_t      pos_  = 0;
    int              line_ = 1;
    int              col_  = 1;

    // ── Character helpers ─────────────────────────────────────────────────────

    char cur() const noexcept {
        return pos_ < src_.size() ? src_[pos_] : '\0';
    }

    char peek(int offset = 1) const noexcept {
        std::size_t p = pos_ + static_cast<std::size_t>(offset);
        return p < src_.size() ? src_[p] : '\0';
    }

    char adv() noexcept {
        char ch = src_[pos_++];
        if (ch == '\n') { ++line_; col_ = 1; }
        else            { ++col_; }
        return ch;
    }

    void skip_whitespace() noexcept {
        while (cur() == ' ' || cur() == '\t' || cur() == '\r') adv();
    }

    [[noreturn]] void error(const std::string& msg) const {
        throw LexerError(
            "line " + std::to_string(line_) +
            ", col " + std::to_string(col_) + ": " + msg,
            line_, col_);
    }

    // ── Readers ───────────────────────────────────────────────────────────────

    Token read_string();
    Token read_fstring();
    Token read_number();
    Token read_ident_or_keyword();

    Token make(TT t, int ln, int c) const {
        return Token{t, std::monostate{}, ln, c};
    }
};


// ══════════════════════════════════════════════════════════════════════════════
// Lexer implementation (header-only for simplicity — single translation unit)
// ══════════════════════════════════════════════════════════════════════════════

inline const char* tt_name(TT t) noexcept {
    switch (t) {
    case TT::INT:       return "INT";
    case TT::FLOAT:     return "FLOAT";
    case TT::STR:       return "STR";
    case TT::FSTR:      return "FSTR";
    case TT::BOOL:      return "BOOL";
    case TT::IDENT:     return "IDENT";
    case TT::FN:        return "fn";
    case TT::LET:       return "let";
    case TT::MUT:       return "mut";
    case TT::CONST:     return "const";
    case TT::IF:        return "if";
    case TT::ELSE:      return "else";
    case TT::FOR:       return "for";
    case TT::IN:        return "in";
    case TT::WHILE:     return "while";
    case TT::RETURN:    return "return";
    case TT::RET:       return "ret";
    case TT::PRINT:     return "print";
    case TT::TRUE_:     return "true";
    case TT::FALSE_:    return "false";
    case TT::AND:       return "and";
    case TT::OR:        return "or";
    case TT::NOT:       return "not";
    case TT::STRUCT:    return "struct";
    case TT::IMPORT:    return "import";
    case TT::AS:        return "as";
    case TT::FROM:      return "from";
    case TT::MATCH:     return "match";
    case TT::TRY:       return "try";
    case TT::CATCH:     return "catch";
    case TT::RAISE:     return "raise";
    case TT::PARALLEL:  return "parallel";
    case TT::STEP:      return "step";
    case TT::SPAWN:     return "spawn";
    case TT::AWAIT:     return "await";
    case TT::BREAK:     return "break";
    case TT::CONTINUE:  return "continue";
    case TT::PLUS:      return "+";
    case TT::MINUS:     return "-";
    case TT::STAR:      return "*";
    case TT::SLASH:     return "/";
    case TT::IDIV:      return "//";
    case TT::MOD:       return "%";
    case TT::AMP:       return "&";
    case TT::PIPE:      return "|";
    case TT::CARET:     return "^";
    case TT::LSHIFT:    return "<<";
    case TT::RSHIFT:    return ">>";
    case TT::TILDE:     return "~";
    case TT::EQ:        return "==";
    case TT::NEQ:       return "!=";
    case TT::LT:        return "<";
    case TT::GT:        return ">";
    case TT::LTE:       return "<=";
    case TT::GTE:       return ">=";
    case TT::ASSIGN:    return "=";
    case TT::PLUS_EQ:   return "+=";
    case TT::MINUS_EQ:  return "-=";
    case TT::STAR_EQ:   return "*=";
    case TT::SLASH_EQ:  return "/=";
    case TT::DOTDOT:    return "..";
    case TT::DOTDOTEQ:  return "..=";
    case TT::PIPE_GT:   return "|>";
    case TT::FAT_ARROW: return "=>";
    case TT::ARROW:     return "->";
    case TT::AT:        return "@";
    case TT::LPAREN:    return "(";
    case TT::RPAREN:    return ")";
    case TT::LBRACE:    return "{";
    case TT::RBRACE:    return "}";
    case TT::LBRACK:    return "[";
    case TT::RBRACK:    return "]";
    case TT::COMMA:     return ",";
    case TT::COLON:     return ":";
    case TT::DOT:       return ".";
    case TT::SEMICOLON: return ";";
    case TT::NEWLINE:   return "NEWLINE";
    case TT::EOF_:      return "EOF";
    case TT::NULL_:     return "null";
    }
    return "?";
}

inline Token Lexer::read_string() {
    int ln = line_, c = col_;
    adv();  // opening "
    std::string buf;
    while (cur() && cur() != '"') {
        if (cur() == '\\') {
            adv();
            switch (cur()) {
            case 'n':  buf += '\n'; adv(); break;
            case 't':  buf += '\t'; adv(); break;
            case '"':  buf += '"';  adv(); break;
            case '\\': buf += '\\'; adv(); break;
            default:   buf += cur(); adv(); break;
            }
        } else {
            buf += adv();
        }
    }
    if (!cur()) error("unterminated string literal");
    adv();  // closing "
    return Token{TT::STR, std::move(buf), ln, c};
}

inline Token Lexer::read_fstring() {
    int ln = line_, c = col_;
    adv();  // f
    adv();  // "
    std::vector<FStrPart> parts;
    std::string buf;

    while (cur() && cur() != '"') {
        if (cur() == '\\') {
            adv();
            switch (cur()) {
            case 'n':  buf += '\n'; adv(); break;
            case 't':  buf += '\t'; adv(); break;
            case '"':  buf += '"';  adv(); break;
            default:   buf += cur(); adv(); break;
            }
        } else if (cur() == '{') {
            if (!buf.empty()) {
                parts.push_back({FStrPart::Kind::Lit, std::move(buf)});
                buf.clear();
            }
            adv();  // {
            std::string expr;
            while (cur() && cur() != '}') expr += adv();
            if (cur() == '}') adv();
            parts.push_back({FStrPart::Kind::Expr, std::move(expr)});
        } else {
            buf += adv();
        }
    }
    if (!buf.empty()) parts.push_back({FStrPart::Kind::Lit, std::move(buf)});
    if (cur() == '"') adv();
    return Token{TT::FSTR, std::move(parts), ln, c};
}

inline Token Lexer::read_number() {
    int ln = line_, c = col_;
    std::string buf;
    bool is_float = false;

    while (cur() && (std::isdigit(static_cast<unsigned char>(cur())) ||
           (cur() == '.' && peek() != '.' && !is_float))) {
        if (cur() == '.') is_float = true;
        buf += adv();
    }

    // Scientific notation: 1e2, 1.5e-3, 3E+10
    if (cur() == 'e' || cur() == 'E') {
        is_float = true;
        buf += adv(); // consume 'e'/'E'
        if (cur() == '+' || cur() == '-') buf += adv();
        while (cur() && std::isdigit(static_cast<unsigned char>(cur())))
            buf += adv();
    }

    if (is_float)
        return Token{TT::FLOAT, std::stod(buf), ln, c};
    else
        return Token{TT::INT, static_cast<int64_t>(std::stoll(buf)), ln, c};
}

inline Token Lexer::read_ident_or_keyword() {
    int ln = line_, c = col_;
    std::string buf;
    while (cur() && (std::isalnum(static_cast<unsigned char>(cur())) || cur() == '_'))
        buf += adv();

    auto it = keywords().find(buf);
    if (it != keywords().end()) {
        TT kw = it->second;
        if (kw == TT::TRUE_)  return Token{TT::BOOL, true,  ln, c};
        if (kw == TT::FALSE_) return Token{TT::BOOL, false, ln, c};
        if (kw == TT::NULL_)  return Token{TT::NULL_, std::monostate{}, ln, c};
        return Token{kw, std::monostate{}, ln, c};
    }
    return Token{TT::IDENT, std::move(buf), ln, c};
}

inline std::vector<Token> Lexer::tokenize() {
    std::vector<Token> tokens;
    tokens.reserve(256);

    while (pos_ < src_.size()) {
        skip_whitespace();
        if (pos_ >= src_.size()) break;

        int ln = line_, c = col_;
        char ch = cur();

        // Newline
        if (ch == '\n') {
            adv();
            tokens.push_back(make(TT::NEWLINE, ln, c));
            continue;
        }

        // Line comment  (#  or  //)
        if (ch == '#') {
            while (cur() && cur() != '\n') adv();
            continue;
        }

        // f-string
        if (ch == 'f' && peek() == '"') {
            tokens.push_back(read_fstring());
            continue;
        }

        // String
        if (ch == '"') { tokens.push_back(read_string()); continue; }

        // Number
        if (std::isdigit(static_cast<unsigned char>(ch))) {
            tokens.push_back(read_number());
            continue;
        }

        // Identifier / keyword
        if (std::isalpha(static_cast<unsigned char>(ch)) || ch == '_') {
            tokens.push_back(read_ident_or_keyword());
            continue;
        }

        // Operators and delimiters
        adv();  // consume first char
        switch (ch) {
        case '.':
            if (cur() == '.') {
                adv();
                if (cur() == '=') { adv(); tokens.push_back(make(TT::DOTDOTEQ, ln, c)); }
                else                       tokens.push_back(make(TT::DOTDOT,   ln, c));
            } else                         tokens.push_back(make(TT::DOT,      ln, c));
            break;
        case '-':
            if (cur() == '>') { adv(); tokens.push_back(make(TT::ARROW,    ln, c)); }
            else if (cur()=='=') { adv(); tokens.push_back(make(TT::MINUS_EQ, ln, c)); }
            else                          tokens.push_back(make(TT::MINUS,    ln, c));
            break;
        case '=':
            if (cur() == '=') { adv(); tokens.push_back(make(TT::EQ,        ln, c)); }
            else if (cur()=='>'){ adv(); tokens.push_back(make(TT::FAT_ARROW,ln, c)); }
            else                          tokens.push_back(make(TT::ASSIGN,  ln, c));
            break;
        case '|':
            if (cur() == '>') { adv(); tokens.push_back(make(TT::PIPE_GT,  ln, c)); }
            else                         tokens.push_back(make(TT::PIPE,    ln, c));
            break;
        case '<':
            if (cur() == '=') { adv(); tokens.push_back(make(TT::LTE,    ln, c)); }
            else if (cur()=='<') { adv(); tokens.push_back(make(TT::LSHIFT, ln, c)); }
            else                          tokens.push_back(make(TT::LT,    ln, c));
            break;
        case '>':
            if (cur() == '=') { adv(); tokens.push_back(make(TT::GTE,    ln, c)); }
            else if (cur()=='>'){ adv(); tokens.push_back(make(TT::RSHIFT, ln, c)); }
            else                          tokens.push_back(make(TT::GT,    ln, c));
            break;
        case '+':
            if (cur() == '=') { adv(); tokens.push_back(make(TT::PLUS_EQ, ln, c)); }
            else                         tokens.push_back(make(TT::PLUS,   ln, c));
            break;
        case '*':
            if (cur() == '=') { adv(); tokens.push_back(make(TT::STAR_EQ, ln, c)); }
            else                         tokens.push_back(make(TT::STAR,   ln, c));
            break;
        case '/':
            if (cur() == '=') { adv(); tokens.push_back(make(TT::SLASH_EQ, ln, c)); }
            else if (cur()=='/'){ adv(); tokens.push_back(make(TT::IDIV, ln, 0)); }
            else if (cur()=='*'){
                // Block comment /* ... */
                adv(); // consume '*'
                while (pos_ + 1 < src_.size()) {
                    if (cur() == '*' && peek() == '/') { adv(); adv(); break; }
                    if (cur() == '\n') { line_++; col_ = 0; }
                    adv();
                }
            }
            else                          tokens.push_back(make(TT::SLASH,  ln, c));
            break;
        case '!':
            if (cur() == '=') { adv(); tokens.push_back(make(TT::NEQ, ln, c)); }
            else error("'!' used alone; did you mean '!='?");
            break;
        case '&': tokens.push_back(make(TT::AMP,       ln, c)); break;
        case '^': tokens.push_back(make(TT::CARET,     ln, c)); break;
        case '~': tokens.push_back(make(TT::TILDE,     ln, c)); break;
        case '%': tokens.push_back(make(TT::MOD,       ln, c)); break;
        case '@': tokens.push_back(make(TT::AT,        ln, c)); break;
        case '(': tokens.push_back(make(TT::LPAREN,    ln, c)); break;
        case ')': tokens.push_back(make(TT::RPAREN,    ln, c)); break;
        case '{': tokens.push_back(make(TT::LBRACE,    ln, c)); break;
        case '}': tokens.push_back(make(TT::RBRACE,    ln, c)); break;
        case '[': tokens.push_back(make(TT::LBRACK,    ln, c)); break;
        case ']': tokens.push_back(make(TT::RBRACK,    ln, c)); break;
        case ',': tokens.push_back(make(TT::COMMA,     ln, c)); break;
        case ':': tokens.push_back(make(TT::COLON,     ln, c)); break;
        case ';': tokens.push_back(make(TT::SEMICOLON, ln, c)); break;
        default:
            error("Unknown character '" + std::string(1, ch) + "'");
        }
    }

    tokens.push_back(make(TT::EOF_, line_, col_));
    return tokens;
}
