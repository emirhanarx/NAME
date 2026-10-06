// test_errors.cpp — v5.4 Register VM
// Build: g++ -std=c++17 -O2 value.cpp opcode.cpp vm.cpp test_errors.cpp -o test_errors
#include "vm.h"
#include "object.h"
#include "rop.h"
#include "code_object.h"
#include <cstdio>
#include <stdexcept>
#include <string>

static int tests_run = 0, tests_passed = 0;
#define CHECK(cond, msg) do { ++tests_run; \
    if (cond) { ++tests_passed; std::printf("  PASS  %s\n", msg); } \
    else { std::printf("  FAIL  %s  (line %d)\n", msg, __LINE__); } } while(0)
#define CHECK_EQ(a,b,msg)       CHECK((a)==(b), msg)
#define CHECK_CONTAINS(s,sub,m) CHECK((s).find(sub)!=std::string::npos, m)
#define THROWS(E,expr) [&]()->bool{try{expr;return false;}catch(const E&){return true;}catch(...){return false;}}()
#define RUN(fn) do { std::printf("\n-- %s --\n",#fn); \
    try{fn();}catch(const std::exception&e){std::printf("  EXCEPTION: %s\n",e.what());} } while(0)

struct RB {
    CodeObject* co;
    explicit RB(const char* name, int n_regs=16, bool is_mod=true) {
        co = new CodeObject(name, is_mod);
        co->is_register_vm = true; co->n_regs = n_regs; co->n_locals = 0;
    }
    int emit(ROp op,uint8_t rA,uint8_t rB,uint8_t rC,int line=1){
        co->rinstructions.push_back(rins_ABC(op,rA,rB,rC));
        co->rlines.push_back((uint16_t)line);
        return (int)co->rinstructions.size()-1;
    }
    int emit_Bx(ROp op,uint8_t rA,uint16_t Bx,int line=1){
        co->rinstructions.push_back(rins_ABx(op,rA,Bx));
        co->rlines.push_back((uint16_t)line);
        return (int)co->rinstructions.size()-1;
    }
    int K(Value v)        { return co->add_const(v); }
    int Ks(const char* s) { return co->add_const(PolluxString::make(s)); }
    int S(const char* s)  { return co->intern(s); }
};

// 1. TypeError int+bool
void test_type_error_add() {
    RB b("<te_add>");
    b.emit_Bx(ROp::LOAD_K,    0, b.K(Value::make_int(5)),    12);
    b.emit_Bx(ROp::LOAD_K,    1, b.K(Value::make_bool(true)),12);
    b.emit   (ROp::ADD,        2, 0, 1, 12);
    b.emit   (ROp::RETURN_NULL,0, 0, 0);
    VM vm; bool threw = THROWS(TypeError, vm.exec(b.co)); b.co->release();
    CHECK(threw, "int + bool -> TypeError");
    RB b2("<te_add2>");
    b2.emit_Bx(ROp::LOAD_K,    0, b2.K(Value::make_int(5)),    12);
    b2.emit_Bx(ROp::LOAD_K,    1, b2.K(Value::make_bool(true)),12);
    b2.emit   (ROp::ADD,        2, 0, 1, 12);
    b2.emit   (ROp::RETURN_NULL,0, 0, 0);
    try { VM vm2; vm2.exec(b2.co); b2.co->release(); }
    catch (const TypeError& e) {
        b2.co->release(); std::string msg = e.what();
        CHECK_CONTAINS(msg, "'+' operat",       "TypeError msg operatoru iceriyor");
        CHECK_CONTAINS(msg, "int",              "TypeError msg int iceriyor");
        CHECK_CONTAINS(msg, "bool",             "TypeError msg bool iceriyor");
        CHECK_CONTAINS(msg, "not supported",   "TypeError msg not supported iceriyor");
    }
}

// 2. NameError
void test_name_error() {
    RB b("<te_name>");
    b.emit_Bx(ROp::LOAD_GLOBAL, 0, b.S("tanimsiz_degisken"), 7);
    b.emit   (ROp::RETURN_NULL,  0, 0, 0);
    try { VM vm; vm.exec(b.co); b.co->release(); CHECK(false,"NameError firlatilamadi"); }
    catch (const NameError& e) {
        b.co->release(); std::string msg = e.what();
        CHECK_CONTAINS(msg, "tanimsiz_degisken", "NameError degisken adi");
        CHECK_CONTAINS(msg, "is not defined",   "NameError message");
        CHECK(true, "NameError firlatialdi");
    }
}

// 3. ZeroDivisionError div
void test_zero_div() {
    RB b("<te_zdiv>");
    b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(10)), 3);
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(0)),  3);
    b.emit   (ROp::DIV,    2, 0, 1, 3); b.emit(ROp::RETURN_NULL,0,0,0);
    try { VM vm; vm.exec(b.co); b.co->release(); CHECK(false,"ZeroDivisionError firlatilamadi"); }
    catch (const ZeroDivisionError& e) {
        b.co->release();
        CHECK_CONTAINS(std::string(e.what()), "division by zero", "ZeroDivisionError message");
        CHECK(true, "ZeroDivisionError firlatialdi");
    }
}

// 4. ZeroDivisionError mod
void test_zero_mod() {
    RB b("<te_zmod>");
    b.emit_Bx(ROp::LOAD_K, 0, b.K(Value::make_int(7)), 5);
    b.emit_Bx(ROp::LOAD_K, 1, b.K(Value::make_int(0)), 5);
    b.emit   (ROp::MOD,    2, 0, 1, 5); b.emit(ROp::RETURN_NULL,0,0,0);
    try { VM vm; vm.exec(b.co); b.co->release(); CHECK(false,"ZeroDivisionError mod firlatilamadi"); }
    catch (const ZeroDivisionError& e) {
        b.co->release();
        CHECK_CONTAINS(std::string(e.what()), "modulo", "Modulo sifir mesaj");
        CHECK(true, "ZeroDivisionError mod firlatialdi");
    }
}

// 5-6. ArityError
void test_arity_error() {
    RB fn("<topla_fn>", 8, false); fn.co->params = {"a","b"};
    fn.emit(ROp::ADD, 2, 0, 1, 1); fn.emit(ROp::RETURN, 2, 0, 0, 1);
    Value fv = Value::make_pointer(fn.co);
    // Az
    { RB b("<te_arity_low>");
      b.emit_Bx(ROp::LOAD_K,0,b.K(fv),10);
      b.emit_Bx(ROp::LOAD_K,1,b.K(Value::make_int(1)),10);
      b.emit(ROp::CALL,0,1,1,10); b.emit(ROp::RETURN_NULL,0,0,0);
      try { VM vm; vm.exec(b.co); b.co->release(); CHECK(false,"ArityError az"); }
      catch (const ArityError& e) { b.co->release(); std::string msg=e.what();
        CHECK_CONTAINS(msg,"topla","ArityError fn adi");
        CHECK_CONTAINS(msg,"2","ArityError beklenen sayi");
        CHECK_CONTAINS(msg,"expects","ArityError expects");
        CHECK(true,"ArityError az firlatialdi"); } }
    // Fazla
    { RB b("<te_arity_high>");
      b.emit_Bx(ROp::LOAD_K,0,b.K(fv),11);
      b.emit_Bx(ROp::LOAD_K,1,b.K(Value::make_int(1)),11);
      b.emit_Bx(ROp::LOAD_K,2,b.K(Value::make_int(2)),11);
      b.emit_Bx(ROp::LOAD_K,3,b.K(Value::make_int(3)),11);
      b.emit(ROp::CALL,0,1,3,11); b.emit(ROp::RETURN_NULL,0,0,0);
      try { VM vm; vm.exec(b.co); b.co->release(); CHECK(false,"ArityError fazla"); }
      catch (const ArityError& e) { b.co->release();
        CHECK_CONTAINS(std::string(e.what()),"3","ArityError fazla sayi");
        CHECK(true,"ArityError fazla firlatialdi"); } }
    fn.co->release();
}

// 7-9. AttributeError
void test_attribute_errors() {
    auto* sdef = new StructDef("Point",{"x","y"}); Value sv=Value::make_pointer(sdef);
    // 7. LOAD_ATTR olmayan
    { RB b("<te_attr_load>"); int iz=b.S("z");
      b.emit_Bx(ROp::LOAD_K,0,b.K(sv),20);
      b.emit_Bx(ROp::LOAD_K,1,b.K(Value::make_int(3)),20);
      b.emit_Bx(ROp::LOAD_K,2,b.K(Value::make_int(4)),20);
      b.emit(ROp::CALL,0,1,2,20);
      b.emit(ROp::LOAD_ATTR,1,0,(uint8_t)iz,20); b.emit(ROp::RETURN_NULL,0,0,0);
      try { VM vm; vm.exec(b.co); b.co->release(); CHECK(false,"AttrError LOAD_ATTR"); }
      catch (const AttributeError& e) { b.co->release(); std::string msg=e.what();
        CHECK_CONTAINS(msg,"Point","AttrError struct adi");
        CHECK_CONTAINS(msg,"z","AttrError alan adi");
        CHECK(true,"AttributeError LOAD_ATTR firlatialdi"); } }
    // 8. STORE_ATTR olmayan
    { RB b("<te_attr_store>"); int iz=b.S("z");
      b.emit_Bx(ROp::LOAD_K,0,b.K(sv),21);
      b.emit_Bx(ROp::LOAD_K,1,b.K(Value::make_int(3)),21);
      b.emit_Bx(ROp::LOAD_K,2,b.K(Value::make_int(4)),21);
      b.emit(ROp::CALL,0,1,2,21);
      b.emit_Bx(ROp::LOAD_K,1,b.K(Value::make_int(99)),21);
      b.emit(ROp::STORE_ATTR,0,1,(uint8_t)iz,21); b.emit(ROp::RETURN_NULL,0,0,0);
      try { VM vm; vm.exec(b.co); b.co->release(); CHECK(false,"AttrError STORE_ATTR"); }
      catch (const AttributeError& e) { b.co->release();
        CHECK_CONTAINS(std::string(e.what()),"attribute","STORE_ATTR attribute message");
        CHECK(true,"AttributeError STORE_ATTR firlatialdi"); } }
    // 9. LOAD_ATTR olmayan metot
    { RB b("<te_attr_method>"); int iu=b.S("ucur");
      b.emit_Bx(ROp::LOAD_K,0,b.K(sv),22);
      b.emit_Bx(ROp::LOAD_K,1,b.K(Value::make_int(3)),22);
      b.emit_Bx(ROp::LOAD_K,2,b.K(Value::make_int(4)),22);
      b.emit(ROp::CALL,0,1,2,22);
      b.emit(ROp::LOAD_ATTR,1,0,(uint8_t)iu,22); b.emit(ROp::RETURN_NULL,0,0,0);
      try { VM vm; vm.exec(b.co); b.co->release(); CHECK(false,"AttrError method"); }
      catch (const AttributeError& e) { b.co->release(); std::string msg=e.what();
        CHECK_CONTAINS(msg,"Point","LOAD_ATTR struct adi");
        CHECK_CONTAINS(msg,"ucur","LOAD_ATTR alan adi");
        CHECK(true,"AttributeError olmayan alan firlatialdi"); } }
    sv.as_pointer()->release();
}

// 10-11. ValueError liste indeksi
void test_value_errors() {
    // 10. LOAD_INDEX sinir disi
    { RB b("<te_idx_load>");
      b.emit_Bx(ROp::LOAD_K,   0,b.K(Value::make_int(10)),30);
      b.emit(ROp::BUILD_LIST,   2,0,1,30);
      b.emit_Bx(ROp::LOAD_K,   1,b.K(Value::make_int(5)),30);
      b.emit(ROp::LOAD_INDEX,   3,2,1,30); b.emit(ROp::RETURN_NULL,0,0,0);
      try { VM vm; vm.exec(b.co); b.co->release(); CHECK(false,"ValueError LOAD_INDEX"); }
      catch (const ValueError& e) { b.co->release();
        CHECK_CONTAINS(std::string(e.what()),"out of range","ValueError index out of range");
        CHECK(true,"ValueError LOAD_INDEX firlatialdi"); } }
    // 11. STORE_INDEX sinir disi
    { RB b("<te_idx_store>");
      b.emit_Bx(ROp::LOAD_K,   0,b.K(Value::make_int(10)),31);
      b.emit(ROp::BUILD_LIST,   2,0,1,31);
      b.emit_Bx(ROp::LOAD_K,   1,b.K(Value::make_int(10)),31);
      b.emit_Bx(ROp::LOAD_K,   3,b.K(Value::make_int(99)),31);
      b.emit(ROp::STORE_INDEX,  2,1,3,31); b.emit(ROp::RETURN_NULL,0,0,0);
      try { VM vm; vm.exec(b.co); b.co->release(); CHECK(false,"ValueError STORE_INDEX"); }
      catch (const ValueError& e) { b.co->release();
        CHECK_CONTAINS(std::string(e.what()),"out of range","ValueError STORE_INDEX out of range");
        CHECK(true,"ValueError STORE_INDEX firlatialdi"); } }
}

// 12. TypeError MAKE_ITER
void test_not_iterable() {
    RB b("<te_iter>");
    b.emit_Bx(ROp::LOAD_K,   0,b.K(Value::make_int(42)),40);
    b.emit(ROp::MAKE_ITER,    1,0,0,40); b.emit(ROp::RETURN_NULL,0,0,0);
    try { VM vm; vm.exec(b.co); b.co->release(); CHECK(false,"TypeError MAKE_ITER"); }
    catch (const TypeError& e) { b.co->release(); std::string msg=e.what();
        CHECK_CONTAINS(msg,"int","MAKE_ITER tip adi");
        CHECK_CONTAINS(msg,"is not iterable","MAKE_ITER not iterable");
        CHECK(true,"TypeError MAKE_ITER firlatialdi"); }
}

// 13. TypeError cagrilamaz
void test_not_callable() {
    RB b("<te_call>");
    b.emit_Bx(ROp::LOAD_K,   0,b.K(Value::make_int(42)),50);
    b.emit(ROp::CALL,         0,1,0,50); b.emit(ROp::RETURN_NULL,0,0,0);
    try { VM vm; vm.exec(b.co); b.co->release(); CHECK(false,"TypeError cagrilamaz"); }
    catch (const TypeError& e) { b.co->release();
        CHECK_CONTAINS(std::string(e.what()),"is not callable","TypeError not callable");
        CHECK(true,"TypeError int cagrilamaz"); }
}

// 14. current_line_ takibi
void test_current_line_tracking() {
    RB b("<te_line>");
    b.emit_Bx(ROp::LOAD_K,0,b.K(Value::make_int(1)),10);
    b.emit_Bx(ROp::LOAD_K,0,b.K(Value::make_int(1)),50);
    b.emit_Bx(ROp::LOAD_K,0,b.K(Value::make_int(1)),99);
    b.emit_Bx(ROp::LOAD_K,1,b.K(Value::make_int(0)),99);
    b.emit(ROp::DIV,2,0,1,99); b.emit(ROp::RETURN_NULL,0,0,0);
    VM vm;
    try { vm.exec(b.co); b.co->release(); CHECK(false,"ZeroDivisionError firlatilamadi"); }
    catch (const ZeroDivisionError&) { b.co->release();
        CHECK_EQ(vm.current_line(),99,"current_line_ == 99");
        CHECK(true,"current_line_ takibi dogru"); }
}

// 15. format_error() temel
void test_format_error_basic() {
    RB b("<te_fmt>");
    b.emit_Bx(ROp::LOAD_K,0,b.K(Value::make_int(5)),7);
    b.emit_Bx(ROp::LOAD_K,1,b.K(Value::make_bool(false)),7);
    b.emit(ROp::ADD,2,0,1,7); b.emit(ROp::RETURN_NULL,0,0,0);
    VM vm;
    try { vm.exec(b.co); b.co->release(); CHECK(false,"TypeError firlatilamadi"); }
    catch (const TypeError& e) { b.co->release();
        std::string fmt = vm.format_error("TypeError", e.what());
        CHECK_CONTAINS(fmt,"TypeError","format_error header");
        CHECK_CONTAINS(fmt,"-->",      "format_error konum ok");
        CHECK_CONTAINS(fmt,":7",       "format_error satir no");
        CHECK_CONTAINS(fmt,"Traceback","format_error traceback");
        CHECK(true,"format_error temel dogru"); }
}

// 16. format_error() fn adi
void test_format_error_fn_name() {
    RB inner("<hesapla>",8,false); inner.co->params={};
    inner.emit_Bx(ROp::LOAD_K,0,inner.K(Value::make_int(1)),12);
    inner.emit_Bx(ROp::LOAD_K,1,inner.K(Value::make_bool(true)),12);
    inner.emit(ROp::ADD,2,0,1,12); inner.emit(ROp::RETURN_NULL,0,0,0);
    Value fv = Value::make_pointer(inner.co);
    RB b("<te_fn>");
    b.emit_Bx(ROp::LOAD_K,0,b.K(fv),15);
    b.emit(ROp::CALL,0,1,0,15); b.emit(ROp::RETURN_NULL,0,0,0);
    VM vm;
    try { vm.exec(b.co); b.co->release(); inner.co->release(); CHECK(false,"TypeError firlatilamadi"); }
    catch (const TypeError& e) { b.co->release(); inner.co->release();
        CHECK(vm.current_fn().find("hesapla")!=std::string_view::npos,"current_fn_ contains hesapla");
        std::string fmt = vm.format_error("TypeError", e.what());
        CHECK_CONTAINS(fmt,"hesapla","format_error fn adi");
        CHECK_CONTAINS(fmt,":12",    "format_error ic satir no");
        CHECK(true,"format_error fn adi dogru"); }
}

// 17. PolluxException::format()
void test_pollux_exception_format() {
    auto* exc = new PolluxException("ValueError","test hatasi");
    exc->add_frame("fonksiyon_a",10); exc->add_frame("fonksiyon_b",20);
    std::string fmt = exc->format(); exc->release();
    CHECK_CONTAINS(fmt,"Traceback",  "PolluxException Traceback basligi");
    CHECK_CONTAINS(fmt,"ValueError", "PolluxException hata tipi");
    CHECK_CONTAINS(fmt,"test hatas", "PolluxException mesaj");
    CHECK_CONTAINS(fmt,"10",         "PolluxException satir no");
    CHECK_CONTAINS(fmt,"fonksiyon_a","PolluxException fn adi");
    CHECK_CONTAINS(fmt,"most recent call last","PolluxException traceback header");
}

// 18. Struct ArityError
void test_struct_arity_error() {
    auto* sdef = new StructDef("Nokta",{"x","y"});
    Value sv = Value::make_pointer(sdef);
    RB b("<te_struct_arity>");
    b.emit_Bx(ROp::LOAD_K,0,b.K(sv),5);
    b.emit_Bx(ROp::LOAD_K,1,b.K(Value::make_int(3)),5);
    b.emit(ROp::CALL,0,1,1,5); b.emit(ROp::RETURN_NULL,0,0,0);
    try { VM vm; vm.exec(b.co); b.co->release(); sv.as_pointer()->release(); CHECK(false,"Struct ArityError"); }
    catch (const ArityError& e) { b.co->release(); sv.as_pointer()->release(); std::string msg=e.what();
        CHECK_CONTAINS(msg,"Nokta","Struct ArityError struct adi");
        CHECK_CONTAINS(msg,"2","Struct ArityError beklenen alan");
        CHECK_CONTAINS(msg,"1","Struct ArityError verilen alan");
        CHECK(true,"Struct ArityError firlatialdi"); }
}

// 19. Recursive traceback
void test_recursive_error() {
    RB boom("<boom>",8,false); boom.co->params={};
    boom.emit_Bx(ROp::LOAD_K,0,boom.K(Value::make_int(1)),5);
    boom.emit_Bx(ROp::LOAD_K,1,boom.K(Value::make_int(0)),5);
    boom.emit(ROp::DIV,2,0,1,5); boom.emit(ROp::RETURN_NULL,0,0,0);
    Value fv = Value::make_pointer(boom.co);
    RB b("<te_rec>");
    b.emit_Bx(ROp::LOAD_K,0,b.K(fv),10);
    b.emit(ROp::CALL,0,1,0,10); b.emit(ROp::RETURN_NULL,0,0,0);
    VM vm;
    try { vm.exec(b.co); b.co->release(); boom.co->release(); CHECK(false,"ZeroDivisionError"); }
    catch (const ZeroDivisionError&) { b.co->release(); boom.co->release();
        std::string fmt = vm.format_error("ZeroDivisionError","sifira bolme");
        CHECK_CONTAINS(fmt,"boom",     "Traceback boom frame");
        CHECK_CONTAINS(fmt,"Traceback","Traceback bolumu");
        CHECK_CONTAINS(fmt,":5",       "Ic frame satir no");
        CHECK(true,"Recursive traceback dogru"); }
}

// 20. NEG TypeError
void test_neg_type_error() {
    RB b("<te_neg>");
    b.emit_Bx(ROp::LOAD_K,   0,b.Ks("merhaba"),8);
    b.emit(ROp::NEG,           1,0,0,8); b.emit(ROp::RETURN_NULL,0,0,0);
    try { VM vm; vm.exec(b.co); b.co->release(); CHECK(false,"NEG TypeError"); }
    catch (const TypeError& e) { b.co->release();
        CHECK_CONTAINS(std::string(e.what()),"string","NEG TypeError tip adi");
        CHECK(true,"NEG TypeError firlatialdi"); }
}

int main() {
    std::printf("Pollux v5.4 -- Hata Mesajlari Testleri\n");
    RUN(test_type_error_add); RUN(test_name_error); RUN(test_zero_div);
    RUN(test_zero_mod); RUN(test_arity_error); RUN(test_attribute_errors);
    RUN(test_value_errors); RUN(test_not_iterable); RUN(test_not_callable);
    RUN(test_current_line_tracking); RUN(test_format_error_basic);
    RUN(test_format_error_fn_name); RUN(test_pollux_exception_format);
    RUN(test_struct_arity_error); RUN(test_recursive_error); RUN(test_neg_type_error);
    std::printf("\n==================================================\n");
    std::printf("  %d / %d tests passed\n", tests_passed, tests_run);
    std::printf("==================================================\n");
    return (tests_passed == tests_run) ? 0 : 1;
}
