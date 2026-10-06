#pragma once
// ══════════════════════════════════════════════════════════════════════════════
// Pollux v4.9 — typechecker.h  (port of typechecker.py)
// Opt-in Gradual Typing: hint→enforce, no hint→infer, unknown→Any
// ══════════════════════════════════════════════════════════════════════════════
#include "ast.h"
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>
#include <optional>
#include <variant>

// ── Tip sistemi ───────────────────────────────────────────────────────────────
enum class TypeKind : uint8_t {
    Any,Int,Float,Str,Bool,Null,List,Map,Future,Fn,Struct
};
struct PolluxType {
    TypeKind kind = TypeKind::Any;
    std::string struct_name;                       // Struct için
    std::vector<PolluxType> param_types;           // Fn için
    std::shared_ptr<PolluxType> ret_type;          // Fn için
    bool operator==(const PolluxType& o) const noexcept {
        if (kind != o.kind) return false;
        if (kind == TypeKind::Struct) return struct_name == o.struct_name;
        return true;
    }
    bool operator!=(const PolluxType& o) const noexcept { return !(*this==o); }
    bool compat(const PolluxType& o) const noexcept {
        if (kind==TypeKind::Any||o.kind==TypeKind::Any) return true;
        return *this==o;
    }
    std::string name() const {
        switch(kind){
        case TypeKind::Any:    return "Any";
        case TypeKind::Int:    return "int";
        case TypeKind::Float:  return "float";
        case TypeKind::Str:    return "str";
        case TypeKind::Bool:   return "bool";
        case TypeKind::Null:   return "null";
        case TypeKind::List:   return "list";
        case TypeKind::Map:    return "map";
        case TypeKind::Future: return "Future";
        case TypeKind::Fn:     return "fn";
        case TypeKind::Struct: return struct_name;
        } return "?";
    }
};
inline PolluxType T_ANY()   { return {TypeKind::Any,   {}, {}, nullptr}; }
inline PolluxType T_INT()   { return {TypeKind::Int,   {}, {}, nullptr}; }
inline PolluxType T_FLOAT() { return {TypeKind::Float, {}, {}, nullptr}; }
inline PolluxType T_STR()   { return {TypeKind::Str,   {}, {}, nullptr}; }
inline PolluxType T_BOOL()  { return {TypeKind::Bool,  {}, {}, nullptr}; }
inline PolluxType T_NULL()  { return {TypeKind::Null,  {}, {}, nullptr}; }
inline PolluxType T_LIST()  { return {TypeKind::List,  {}, {}, nullptr}; }
inline PolluxType T_MAP()   { return {TypeKind::Map,   {}, {}, nullptr}; }
inline PolluxType T_FUT()   { return {TypeKind::Future,{}, {}, nullptr}; }
inline PolluxType T_FN()    { return {TypeKind::Fn,    {}, {}, nullptr}; }
inline PolluxType T_STRUCT(const std::string& n){
    PolluxType t; t.kind=TypeKind::Struct; t.struct_name=n; return t; }

inline PolluxType parse_type_hint(const std::optional<std::string>& h){
    if(!h) return T_ANY();
    static const std::unordered_map<std::string,PolluxType> tbl={
        {"int",T_INT()},{"float",T_FLOAT()},{"str",T_STR()},
        {"bool",T_BOOL()},{"null",T_NULL()},{"list",T_LIST()},
        {"map",T_MAP()},{"Future",T_FUT()},{"fn",T_FN()},{"Any",T_ANY()}};
    auto it=tbl.find(*h); return it!=tbl.end()?it->second:T_ANY();
}

// ── Tip hatası ────────────────────────────────────────────────────────────────
struct TypeError_ {
    std::string msg; int line=0;
    std::string format() const {
        return "[TypeError] line "+std::to_string(line)+": "+msg; }
};

// ── Struct tanım ──────────────────────────────────────────────────────────────
struct StructDef_ {
    std::string name;
    std::unordered_map<std::string,PolluxType> fields;
    std::unordered_map<std::string,PolluxType> methods;  // metot adı -> Fn tipi (param_types self hariç, ret_type)
};

// ── TypeEnv ───────────────────────────────────────────────────────────────────
class TypeEnv {
public:
    explicit TypeEnv(TypeEnv* p=nullptr,std::string nm="<global>")
        :parent_(p),name_(std::move(nm)),ret_(T_ANY()){}
    void set(const std::string& n,PolluxType t){ vars_[n]=std::move(t); }
    PolluxType get(const std::string& n) const {
        auto it=vars_.find(n);
        if(it!=vars_.end()) return it->second;
        return parent_?parent_->get(n):T_ANY();
    }
    void set_struct(const std::string& n,StructDef_ s){
        TypeEnv* e=this; while(e->parent_) e=e->parent_;
        e->structs_[n]=std::move(s);
    }
    const StructDef_* get_struct(const std::string& n) const {
        const TypeEnv* e = this;
        while (e) {
            auto it = e->structs_.find(n);
            if (it != e->structs_.end()) return &it->second;
            e = e->parent_;
        }
        return nullptr;
    }
    PolluxType return_type() const { return ret_; }
    void set_return_type(PolluxType t){ ret_=std::move(t); }
    std::unique_ptr<TypeEnv> child(std::string nm="<scope>") const {
        auto c=std::make_unique<TypeEnv>(const_cast<TypeEnv*>(this),std::move(nm));
        c->ret_=ret_; return c;
    }
private:
    TypeEnv* parent_; std::string name_;
    std::unordered_map<std::string,PolluxType> vars_;
    std::unordered_map<std::string,StructDef_> structs_;
    PolluxType ret_;
};

// ── TypeChecker ───────────────────────────────────────────────────────────────
class TypeChecker {
public:
    static constexpr int MAX_ERRORS=20;
    std::vector<TypeError_> check(const Program& prog){
        errors_.clear(); stopped_=false;
        TypeEnv global; seed(global);
        for(auto& s:prog.declarations){ if(stopped_)break; reg(*s,global); }
        for(auto& s:prog.declarations){ if(stopped_)break; stmt(*s,global); }
        return errors_;
    }
private:
    std::vector<TypeError_> errors_; bool stopped_=false;
    void err(const std::string& m,int ln=0){
        errors_.push_back({m,ln});
        if((int)errors_.size()>=MAX_ERRORS) stopped_=true;
    }
    void seed(TypeEnv& e){
        for(auto* n:{"print","len","range","int","float","str","bool",
                     "type","input","abs","min","max","round",
                     "math","os","time","random","io"}) e.set(n,T_FN());
    }
    // ── Pass 0 ───────────────────────────────────────────────────────────────
    void reg(const StmtNode& sn,TypeEnv& e){
        std::visit([&](auto& n){ reg_impl(n,e); },sn.v); }
    void reg_impl(const StructDecl& n,TypeEnv& e){
        StructDef_ sd; sd.name=n.name;
        for(auto& f:n.fields) sd.fields[f]=T_ANY();
        e.set_struct(n.name,sd); e.set(n.name,T_STRUCT(n.name));
    }
    void reg_impl(const FnDecl& n,TypeEnv& e){
        PolluxType fn=T_FN();
        fn.ret_type=std::make_shared<PolluxType>(parse_type_hint(n.return_type));
        for(auto& p:n.params) fn.param_types.push_back(parse_type_hint(p.type_hint));
        e.set(n.name,fn);
    }
    void reg_impl(const StructMethodDecl& n,TypeEnv& e){
        // struct_name için StructDecl'in bu turda ZATEN registre olduğunu
        // varsayıyoruz (kaynak sırası: struct önce, metotları sonra —
        // mevcut si(StructMethodDecl) da aynı varsayımı yapıyor).
        const StructDef_* existing=e.get_struct(n.struct_name);
        if(!existing) return;  // struct tanımlı değil — ayrı bir hata zaten (bu turda değil)
        StructDef_ sd=*existing;
        PolluxType mt=T_FN();
        mt.ret_type=std::make_shared<PolluxType>(parse_type_hint(n.return_type));
        // params[0] = self, imzaya dahil edilmiyor (çağrı sitesinde de verilmiyor)
        for(auto it=n.params.begin()+(n.params.empty()?0:1);it!=n.params.end();++it)
            mt.param_types.push_back(parse_type_hint(it->type_hint));
        sd.methods[n.method_name]=mt;
        e.set_struct(n.struct_name,sd);
    }
    template<typename T> void reg_impl(const T&,TypeEnv&){}
    // ── Statements ───────────────────────────────────────────────────────────
    void stmt(const StmtNode& sn,TypeEnv& e){
        if(stopped_)return;
        std::visit([&](auto& n){ si(n,e); },sn.v);
    }
    void si(const LetStmt& n,TypeEnv& e){
        PolluxType vt=expr(*n.value,e), ht=parse_type_hint(n.type_hint);
        if(ht.kind!=TypeKind::Any){
            if(!vt.compat(ht))
                err("'"+n.name+"': type mismatch — expected "+ht.name()+", got "+vt.name(),n.line);
            e.set(n.name,ht);
        } else e.set(n.name,vt);
    }
    void si(const AssignStmt& n,TypeEnv& e){
        PolluxType vt=expr(*n.value,e);
        if(auto* id=std::get_if<Ident>(&n.target->v)){
            PolluxType dt=e.get(id->name);
            if(dt.kind!=TypeKind::Any&&!vt.compat(dt))
                err("'"+id->name+"': assignment type mismatch — variable is "+dt.name()+", value is "+vt.name(),n.line);
        }
    }
    void si(const FnDecl& n,TypeEnv& e){
        reg_impl(n,e);
        auto c=e.child(n.name); c->set_return_type(parse_type_hint(n.return_type));
        for(auto& p:n.params) c->set(p.name,parse_type_hint(p.type_hint));
        for(auto& s:n.body) stmt(*s,*c);
    }
    void si(const StructDecl&,TypeEnv&){}
    void si(const StructMethodDecl& n,TypeEnv& e){
        auto c=e.child(n.struct_name+"."+n.method_name);
        c->set_return_type(parse_type_hint(n.return_type));
        const StructDef_* sd=e.get_struct(n.struct_name);
        if(sd) c->set("self",T_STRUCT(n.struct_name));
        for(auto it=n.params.begin()+1;it!=n.params.end();++it)
            c->set(it->name,parse_type_hint(it->type_hint));
        for(auto& s:n.body) stmt(*s,*c);
    }
    void si(const IfStmt& n,TypeEnv& e){
        expr(*n.condition,e);
        auto c=e.child("if"); for(auto& s:n.body) stmt(*s,*c);
        if(!n.else_body.empty()){auto ec=e.child("else");for(auto& s:n.else_body) stmt(*s,*ec);}
    }
    void si(const WhileStmt& n,TypeEnv& e){
        expr(*n.condition,e); auto c=e.child("while");
        for(auto& s:n.body) stmt(*s,*c);
    }
    void si(const ForStmt& n,TypeEnv& e){
        expr(*n.iterable,e); auto c=e.child("for"); c->set(n.var,T_ANY());
        for(auto& s:n.body) stmt(*s,*c);
    }
    void si(const ReturnStmt& n,TypeEnv& e){
        PolluxType rt=n.value?expr(*n.value,e):T_NULL();
        PolluxType ex=e.return_type();
        if(ex.kind!=TypeKind::Any&&!rt.compat(ex))
            err("ret: beklenen "+ex.name()+", gelen "+rt.name(),n.line);
    }
    void si(const PrintStmt& n,TypeEnv& e){ expr(*n.value,e); }
    void si(const ExprStmt& n,TypeEnv& e){ expr(*n.expr,e); }
    void si(const TryCatch& n,TypeEnv& e){
        auto tc=e.child("try"); for(auto& s:n.try_body) stmt(*s,*tc);
        auto cc=e.child("catch"); cc->set(n.err_var,T_STR());
        for(auto& s:n.catch_body) stmt(*s,*cc);
    }
    void si(const MatchStmt& n,TypeEnv& e){
        expr(*n.value,e);
        for(auto& arm:n.arms){auto mc=e.child("match");for(auto& s:arm.body)stmt(*s,*mc);}
    }
    void si(const RaiseStmt& n,TypeEnv& e){ expr(*n.value,e); }
    void si(const ImportStmt& n,TypeEnv& e){
        e.set(n.alias.value_or(n.module),T_ANY()); }
    void si(const FromImportStmt& n,TypeEnv& e){
        for(auto&[nm,al]:n.names) e.set(al.value_or(nm),T_ANY()); }
    void si(const SpawnStmt& n,TypeEnv& e){ expr(*n.call,e); }
    void si(const BreakStmt&, TypeEnv&){}
    void si(const ContinueStmt&, TypeEnv&){}
    // ── Expressions ──────────────────────────────────────────────────────────
    PolluxType expr(const ExprNode& en,TypeEnv& e){
        if(stopped_) return T_ANY();
        return std::visit([&](auto& n)->PolluxType{ return ei(n,e); },en.v);
    }
    PolluxType ei(const NumberLit& n,TypeEnv&){ return n.is_int?T_INT():T_FLOAT(); }
    PolluxType ei(const StrLit&,TypeEnv&){ return T_STR(); }
    PolluxType ei(const FStrLit&,TypeEnv&){ return T_STR(); }
    PolluxType ei(const BoolLit&,TypeEnv&){ return T_BOOL(); }
    PolluxType ei(const NullLit&,TypeEnv&){ return T_NULL(); }
    PolluxType ei(const ListLit& n,TypeEnv& e){
        for(auto& el:n.elements) expr(*el,e);
        return T_LIST(); }
    PolluxType ei(const MapLit& n,TypeEnv& e){
        for(auto&[k,v]:n.pairs){expr(*k,e);expr(*v,e);} return T_MAP(); }
    PolluxType ei(const Ident& n,TypeEnv& e){ return e.get(n.name); }
    PolluxType ei(const BinOp& n,TypeEnv& e){
        PolluxType l=expr(*n.left,e), r=expr(*n.right,e);
        const std::string& op=n.op;
        if(op=="=="||op=="!="||op=="<"||op==">"||op=="<="||op==">="||op=="and"||op=="or")
            return T_BOOL();
        if(op=="+"||op=="-"||op=="*"||op=="/"||op=="%"){
            if(l.kind==TypeKind::Float||r.kind==TypeKind::Float) return T_FLOAT();
            if(op=="+"&&(l.kind==TypeKind::Str||r.kind==TypeKind::Str)) return T_STR();
            if(l.kind==TypeKind::Int&&r.kind==TypeKind::Int) return T_INT();
            return T_ANY();
        }
        if(op=="&"||op=="|"||op=="^"||op=="<<"||op==">>") return T_INT();
        return T_ANY();
    }
    PolluxType ei(const UnaryOp& n,TypeEnv& e){
        PolluxType t=expr(*n.operand,e);
        if(n.op=="not") return T_BOOL();
        if(n.op=="~") return T_INT();
        if(n.op=="-"&&(t.kind==TypeKind::Int||t.kind==TypeKind::Float)) return t;
        return T_ANY();
    }
    PolluxType ei(const FnCall& n,TypeEnv& e){
        PolluxType ft=expr(*n.callee,e);
        std::vector<PolluxType> arg_types;
        arg_types.reserve(n.args.size());
        for(auto& a:n.args) arg_types.push_back(expr(*a,e));
        if(ft.kind==TypeKind::Struct){
            const StructDef_* sd=e.get_struct(ft.struct_name);
            if(sd&&(int)n.args.size()!=(int)sd->fields.size())
                err("'"+ft.struct_name+"' "+std::to_string(sd->fields.size())+
                    " alan bekliyor, "+std::to_string(n.args.size())+" verildi",n.line);
            return ft;
        }
        if(ft.kind==TypeKind::Fn){
            // Çağrı argümanlarını fonksiyonun hint'lenmiş parametre
            // tipleriyle karşılaştır — önceden bu hiç yapılmıyordu
            // (fn f(a:int) iken f("x") sessizce geçiyordu).
            std::string fname;
            if(auto* id=std::get_if<Ident>(&n.callee->v)) fname=id->name;
            std::size_t nchk=std::min(arg_types.size(),ft.param_types.size());
            for(std::size_t i=0;i<nchk;i++){
                const PolluxType& pt=ft.param_types[i];
                if(pt.kind!=TypeKind::Any && !arg_types[i].compat(pt))
                    err((fname.empty()?"fonksiyon":"'"+fname+"'")+
                        " çağrısı: argüman "+std::to_string(i+1)+
                        " tip uyuşmazlığı — beklenen "+pt.name()+
                        ", verilen "+arg_types[i].name(),n.line);
            }
            if(ft.ret_type) return *ft.ret_type;
        }
        return T_ANY();
    }
    PolluxType ei(const MethodCallExpr& n,TypeEnv& e){
        PolluxType ot=expr(*n.obj,e);
        std::vector<PolluxType> arg_types;
        arg_types.reserve(n.args.size());
        for(auto& a:n.args) arg_types.push_back(expr(*a,e));
        if(ot.kind==TypeKind::Struct){
            const StructDef_* sd=e.get_struct(ot.struct_name);
            if(sd){
                auto mit=sd->methods.find(n.method);
                if(mit!=sd->methods.end()){
                    const PolluxType& mt=mit->second;
                    std::size_t nchk=std::min(arg_types.size(),mt.param_types.size());
                    for(std::size_t i=0;i<nchk;i++){
                        const PolluxType& pt=mt.param_types[i];
                        if(pt.kind!=TypeKind::Any && !arg_types[i].compat(pt))
                            err("'"+ot.struct_name+"."+n.method+
                                "' çağrısı: argüman "+std::to_string(i+1)+
                                " tip uyuşmazlığı — beklenen "+pt.name()+
                                ", verilen "+arg_types[i].name(),n.line);
                    }
                    if(mt.ret_type) return *mt.ret_type;
                }
            }
        }
        return mret(ot,n.method);
    }
    PolluxType ei(const AttrExpr& n,TypeEnv& e){
        PolluxType ot=expr(*n.obj,e);
        if(ot.kind==TypeKind::Struct){
            const StructDef_* sd=e.get_struct(ot.struct_name);
            if(sd){auto it=sd->fields.find(n.name);if(it!=sd->fields.end())return it->second;}
        } return T_ANY();
    }
    PolluxType ei(const IndexExpr& n,TypeEnv& e){
        expr(*n.obj,e); expr(*n.idx,e); return T_ANY(); }
    PolluxType ei(const LambdaExpr& n,TypeEnv& e){
        auto c=e.child("<lambda>");
        for(auto& p:n.params) c->set(p,T_ANY());
        expr(*n.body,*c); return T_FN();
    }
    PolluxType ei(const PipeExpr& n,TypeEnv& e){
        expr(*n.left,e); expr(*n.right,e); return T_ANY(); }
    PolluxType ei(const RangeExpr& n,TypeEnv& e){
        expr(*n.start,e); expr(*n.end,e);
        if(n.step) expr(*n.step,e);
        return T_LIST();
    }
    PolluxType ei(const AwaitExpr& n,TypeEnv& e){ expr(*n.value,e); return T_ANY(); }
    // ── Method return table ───────────────────────────────────────────────────
    PolluxType mret(const PolluxType& ot,const std::string& m){
        if(ot.kind==TypeKind::List){
            static const std::unordered_map<std::string,PolluxType> M={
                {"push",T_NULL()},{"pop",T_ANY()},{"len",T_INT()},
                {"contains",T_BOOL()},{"join",T_STR()},{"sort",T_NULL()},
                {"reverse",T_NULL()},{"slice",T_LIST()},{"map",T_LIST()},
                {"filter",T_LIST()},{"reduce",T_ANY()},{"first",T_ANY()},
                {"last",T_ANY()},{"index",T_INT()},{"copy",T_LIST()},
                {"clear",T_NULL()},{"extend",T_NULL()}};
            auto it=M.find(m); return it!=M.end()?it->second:T_ANY();
        }
        if(ot.kind==TypeKind::Str){
            static const std::unordered_map<std::string,PolluxType> M={
                {"upper",T_STR()},{"lower",T_STR()},{"trim",T_STR()},
                {"len",T_INT()},{"split",T_LIST()},{"replace",T_STR()},
                {"contains",T_BOOL()},{"starts",T_BOOL()},{"ends",T_BOOL()},
                {"index",T_INT()},{"slice",T_STR()},{"repeat",T_STR()},
                {"chars",T_LIST()},{"lines",T_LIST()}};
            auto it=M.find(m); return it!=M.end()?it->second:T_ANY();
        }
        if(ot.kind==TypeKind::Map){
            static const std::unordered_map<std::string,PolluxType> M={
                {"keys",T_LIST()},{"values",T_LIST()},{"has",T_BOOL()},
                {"set",T_NULL()},{"del",T_NULL()},{"len",T_INT()},
                {"items",T_LIST()},{"get",T_ANY()},{"copy",T_MAP()},{"merge",T_MAP()}};
            auto it=M.find(m); return it!=M.end()?it->second:T_ANY();
        }
        if(ot.kind==TypeKind::Future){
            if(m=="result"||m=="await") return T_ANY();
            if(m=="done") return T_BOOL();
        }
        return T_ANY();
    }
};
inline std::vector<TypeError_> typecheck(const Program& p){ return TypeChecker().check(p); }
inline std::string format_type_errors(const std::vector<TypeError_>& e){
    std::string o; for(auto& err:e) o+="  "+err.format()+"\n"; return o; }
