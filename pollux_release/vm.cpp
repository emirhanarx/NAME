// ══════════════════════════════════════════════════════════════════════════════
// Pollux VM — vm.cpp  v4.7
//
// Faz-1..6 özellikler korundu.
// v4.7 değişiklikleri:
//   · locals_stack_: flat pool, per-frame heap alloc yok
//   · run(): recursive exec_frame → tek iteratif döngü (stack overflow riski yok)
//   · import_module: placeholder caching (circular import), aynı VM'de izole exec
//   · MAKE_FN, BAND/BOR/BXOR/BLSH/BRSH/BINV, FORMAT_STR, MAKE_CONST eklendi
// ══════════════════════════════════════════════════════════════════════════════
#include "vm.h"
#include "object.h"
#include <cmath>
#include <cstdio>
#include <sstream>
#include <cassert>
#include <fstream>
#include <random>
#include <chrono>
#include <memory>
#include <limits>
#include <iostream>
#include <filesystem>
#include <ctime>
#include <sys/stat.h>
#include <thread>
#include <iomanip>

VM::VM() {
    call_stack_.reserve(8192);
    regs_pool_ = new ValueHandle[kRegPoolSize];  // 1MB heap
register_builtins();
}

VM::~VM() {
    // Release all live registers before freeing pool
    for (int i = 0; i < regs_top_; ++i) regs_pool_[i].reset();
    delete[] regs_pool_;
}

// ── exec / exec_catch ─────────────────────────────────────────────────────────

Value VM::exec(CodeObject* code) {
    if (!code->is_register_vm) {
        throw PolluxError(
            "This CodeObject is in stack VM format (.pxc v3.5). "
            "Please recompile from .px source: pollux --compile program.px");
    }
    // exec_register returns a retained Value. Balance it here.
    Value ret = exec_register(code);
    if (ret.is_pointer()) ret.as_pointer()->release();
    return ret;  // non-owning snapshot, valid as long as VM holds another ref
}

Value VM::exec_retain(CodeObject* code) {
    if (!code->is_register_vm) {
        throw PolluxError(
            "This CodeObject is in stack VM format (.pxc v3.5). "
            "Please recompile from .px source: pollux --compile program.px");
    }
    return exec_register(code);  // caller owns the retain
}


Value VM::exec_catch(CodeObject* code) {
    try { return exec(code); }
    catch (PolluxRaise& ex) { { Value _ret = ex.exc; if (_ret.is_pointer()) _ret.as_pointer()->retain(); return _ret; } }
}

// ── setup_call ────────────────────────────────────────────────────────────────

// stack VM kaldırıldı (v5.2)

static void add_fn(PolluxModule* mod, const char* name,
                   NativeFn::RawFn fn) {
    mod->set_export(name, NativeFn::make(name, std::move(fn)));
}

// ── math ─────────────────────────────────────────────────────────────────────

static Value make_math_module() {
    Value mv = PolluxModule::make("math");
    auto* m  = mv.as<PolluxModule>();

    // Sabitler
    m->set_export("pi", Value::make_float(3.141592653589793));
    m->set_export("e",  Value::make_float(2.718281828459045));
    m->set_export("inf",  Value::make_float(std::numeric_limits<double>::infinity()));
    m->set_export("nan",  Value::make_float(std::numeric_limits<double>::quiet_NaN()));

    // sqrt(x) → float
    add_fn(m, "sqrt", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("math.sqrt expects 1 argument");
        if (!a[0].is_float() && !a[0].is_any_int())
            throw TypeError("math.sqrt: numeric argument expected");
        double x = a[0].to_float();
        if (x < 0) throw ValueError("math.sqrt: square root of negative number");
        return Value::make_float(std::sqrt(x));
    });

    // pow(x, y) → float
    add_fn(m, "pow", [](Value* a, int n) -> Value {
        if (n != 2) throw ArityError("math.pow expects 2 arguments");
        if ((!a[0].is_float() && !a[0].is_any_int()) ||
            (!a[1].is_float() && !a[1].is_any_int()))
            throw TypeError("math.pow: numeric arguments expected");
        return Value::make_float(std::pow(a[0].to_float(), a[1].to_float()));
    });

    // abs(x) → int veya float (tip korunur)
    add_fn(m, "abs", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("math.abs expects 1 argument");
        if (a[0].is_int())     return Value::make_int(std::abs(a[0].as_int48()));
        if (a[0].is_any_int()) return Value::make_int(std::abs(a[0].to_int64()));
        if (a[0].is_float())   return Value::make_float(std::fabs(a[0].as_float()));
        throw TypeError("math.abs: numeric argument expected");
    });

    // floor(x) → int
    add_fn(m, "floor", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("math.floor expects 1 argument");
        if (a[0].is_any_int()) return Value::make_int(a[0].to_int64());
        if (a[0].is_float())   return Value::make_int(static_cast<int64_t>(std::floor(a[0].as_float())));
        throw TypeError("math.floor: numeric argument expected");
    });

    // ceil(x) → int
    add_fn(m, "ceil", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("math.ceil expects 1 argument");
        if (a[0].is_any_int()) return Value::make_int(a[0].to_int64());
        if (a[0].is_float())   return Value::make_int(static_cast<int64_t>(std::ceil(a[0].as_float())));
        throw TypeError("math.ceil: numeric argument expected");
    });

    // round(x) → int
    add_fn(m, "round", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("math.round expects 1 argument");
        if (a[0].is_any_int()) return Value::make_int(a[0].to_int64());
        if (a[0].is_float())   return Value::make_int(static_cast<int64_t>(std::round(a[0].as_float())));
        throw TypeError("math.round: numeric argument expected");
    });

    // sin/cos/tan/log: capture-free raw function pointers
    add_fn(m, "sin",  [](Value* a, int n) -> Value {
        if (n!=1||(!a[0].is_float()&&!a[0].is_any_int())) throw ArityError("sin");
        return Value::make_float(std::sin(a[0].to_float())); });
    add_fn(m, "cos",  [](Value* a, int n) -> Value {
        if (n!=1||(!a[0].is_float()&&!a[0].is_any_int())) throw ArityError("cos");
        return Value::make_float(std::cos(a[0].to_float())); });
    add_fn(m, "tan",  [](Value* a, int n) -> Value {
        if (n!=1||(!a[0].is_float()&&!a[0].is_any_int())) throw ArityError("tan");
        return Value::make_float(std::tan(a[0].to_float())); });
    add_fn(m, "log",  [](Value* a, int n) -> Value {
        if (n!=1||(!a[0].is_float()&&!a[0].is_any_int())) throw ArityError("log");
        return Value::make_float(std::log(a[0].to_float())); });
    add_fn(m, "log2", [](Value* a, int n) -> Value {
        if (n!=1||(!a[0].is_float()&&!a[0].is_any_int())) throw ArityError("log2");
        return Value::make_float(std::log2(a[0].to_float())); });
    add_fn(m, "exp",  [](Value* a, int n) -> Value {
        if (n!=1||(!a[0].is_float()&&!a[0].is_any_int())) throw ArityError("exp");
        return Value::make_float(std::exp(a[0].to_float())); });

    // min(a, b) / max(a, b)
    add_fn(m, "min", [](Value* a, int n) -> Value {
        if (n != 2) throw ArityError("math.min expects 2 arguments");
        return (a[0].compare(a[1]) <= 0) ? a[0] : a[1];
    });
    add_fn(m, "max", [](Value* a, int n) -> Value {
        if (n != 2) throw ArityError("math.max expects 2 arguments");
        return (a[0].compare(a[1]) >= 0) ? a[0] : a[1];
    });

    return mv;
}

// ── io ───────────────────────────────────────────────────────────────────────

static Value make_io_module() {
    Value mv = PolluxModule::make("io");
    auto* m  = mv.as<PolluxModule>();

    // println(x) → null  (value_to_string ile dönüştürür)
    add_fn(m, "println", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("io.println expects 1 argument");
        std::printf("%s\n", value_to_string(a[0]).c_str());
        return Value::make_null();
    });

    // print(x) → null  (line sonu yok)
    add_fn(m, "print", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("io.print expects 1 argument");
        std::printf("%s", value_to_string(a[0]).c_str());
        return Value::make_null();
    });

    // input(prompt) → string
    add_fn(m, "input", [](Value* a, int n) -> Value {
        if (n > 1) throw ArityError("io.input takes at most 1 argument");
        if (n == 1) std::printf("%s", value_to_string(a[0]).c_str());
        std::string line;
        if (!std::getline(std::cin, line)) return Value::make_null();
        return PolluxString::make(line);
    });

    // read_file(path) → string
    add_fn(m, "read_file", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("io.read_file expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("io.read_file: string yol bekleniyor");
        const std::string& path = a[0].as<PolluxString>()->str();
        std::ifstream f(path);
        if (!f.is_open())
            throw ValueError("io.read_file: cannot open '" + path + "'");
        std::ostringstream ss;
        ss << f.rdbuf();
        return PolluxString::make(ss.str());
    });

    // write_file(path, content) → null
    add_fn(m, "write_file", [](Value* a, int n) -> Value {
        if (n != 2) throw ArityError("io.write_file expects 2 arguments");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("io.write_file: string yol bekleniyor");
        if (!a[1].is_pointer() || a[1].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("io.write_file: string content expected");
        const std::string& path    = a[0].as<PolluxString>()->str();
        const std::string& content = a[1].as<PolluxString>()->str();
        std::ofstream f(path);
        if (!f.is_open())
            throw ValueError("io.write_file: cannot write '" + path + "'");
        f << content;
        return Value::make_null();
    });

    // append_file(path, content) → null
    add_fn(m, "append_file", [](Value* a, int n) -> Value {
        if (n != 2) throw ArityError("io.append_file expects 2 arguments");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("io.append_file: string yol bekleniyor");
        if (!a[1].is_pointer() || a[1].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("io.append_file: string content expected");
        std::ofstream f(a[0].as<PolluxString>()->str(), std::ios::app);
        if (!f.is_open())
            throw ValueError("io.append_file: cannot open file");
        f << a[1].as<PolluxString>()->str();
        return Value::make_null();
    });

    return mv;
}

// ── random ───────────────────────────────────────────────────────────────────
//
// std::mt19937_64 ile Mersenne Twister.  Lambda'lar generator'ı
// shared_ptr ile capture eder — thread-safe değil (aynı VM, tek thread).

static std::mt19937_64& get_rng() {
    thread_local static std::mt19937_64 rng(
        std::chrono::steady_clock::now().time_since_epoch().count());
    return rng;
}

static Value make_random_module() {
    Value mv = PolluxModule::make("random");
    auto* m  = mv.as<PolluxModule>();

    // Random module uses thread_local static RNG — no capture needed

    add_fn(m, "random", [](Value* /*a*/, int n) -> Value {
        if (n != 0) throw ArityError("random.random takes no arguments");
        std::uniform_real_distribution<double> dist(0.0, 1.0);
        return Value::make_float(dist(get_rng()));
    });

    // randint(a, b) → int [a, b] dahil
    add_fn(m, "randint", [](Value* a, int n) -> Value {
        if (n != 2) throw ArityError("random.randint expects 2 arguments");
        if (!a[0].is_any_int() || !a[1].is_any_int())
            throw TypeError("random.randint: integer arguments expected");
        int64_t lo = a[0].to_int64(), hi = a[1].to_int64();
        if (lo > hi) throw ValueError("random.randint: a > b");
        std::uniform_int_distribution<int64_t> dist(lo, hi);
        return Value::make_int(dist(get_rng()));
    });

    // uniform(a, b) → float [a, b)
    add_fn(m, "uniform", [](Value* a, int n) -> Value {
        if (n != 2) throw ArityError("random.uniform expects 2 arguments");
        if ((!a[0].is_float() && !a[0].is_any_int()) ||
            (!a[1].is_float() && !a[1].is_any_int()))
            throw TypeError("random.uniform: numeric arguments expected");
        std::uniform_real_distribution<double> dist(a[0].to_float(), a[1].to_float());
        return Value::make_float(dist(get_rng()));
    });

    // choice(list) → rastgele bir eleman
    add_fn(m, "choice", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("random.choice expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::List)
            throw TypeError("random.choice: liste bekleniyor");
        auto* lst = a[0].as<PolluxList>();
        if (lst->empty()) throw ValueError("random.choice: cannot choose from empty list");
        std::uniform_int_distribution<std::size_t> dist(0, lst->size() - 1);
        return lst->get(dist(get_rng()));
    });

    // shuffle(list) → null (yerinde karıştırır)
    add_fn(m, "shuffle", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("random.shuffle expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::List)
            throw TypeError("random.shuffle: liste bekleniyor");
        auto* lst = a[0].as<PolluxList>();
        // Fisher-Yates
        for (std::size_t i = lst->size(); i > 1; --i) {
            std::uniform_int_distribution<std::size_t> dist(0, i - 1);
            std::size_t j = dist(get_rng());
            Value tmp = lst->get(i - 1);
            lst->set(i - 1, lst->get(j));
            lst->set(j, tmp);
        }
        return Value::make_null();
    });

    // seed(n) → null (deterministik tekrarlanabilirlik için)
    add_fn(m, "seed", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("random.seed expects 1 argument");
        if (!a[0].is_any_int()) throw TypeError("random.seed: integer expected");
        get_rng().seed(static_cast<uint64_t>(a[0].to_int64()));
        return Value::make_null();
    });

    return mv;
}

// ── register_builtins ─────────────────────────────────────────────────────────

// ── os ───────────────────────────────────────────────────────────────────────

static Value make_os_module() {
    Value mv = PolluxModule::make("os");
    auto* m  = mv.as<PolluxModule>();

    // getcwd() → string
    add_fn(m, "getcwd", [](Value*, int) -> Value {
        try {
            return PolluxString::make(std::filesystem::current_path().string());
        } catch (...) {
            throw PolluxError("os.getcwd: failed to get directory");
        }
    });

    // chdir(path) → null
    add_fn(m, "chdir", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("os.chdir expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("os.chdir: string bekleniyor");
        try {
            std::filesystem::current_path(a[0].as<PolluxString>()->str());
        } catch (...) {
            throw PolluxError("os.chdir: failed to change directory: " + a[0].as<PolluxString>()->str());
        }
        return Value::make_null();
    });

    // listdir(path) → list[string]
    add_fn(m, "listdir", [](Value* a, int n) -> Value {
        std::string path = ".";
        if (n >= 1) {
            if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
                throw TypeError("os.listdir: string bekleniyor");
            path = a[0].as<PolluxString>()->str();
        }
        auto* lst = new PolluxList();
        try {
            for (auto& entry : std::filesystem::directory_iterator(path))
                lst->push_back(PolluxString::make(entry.path().filename().string()));
        } catch (...) {
            lst->release();
            throw PolluxError("os.listdir: cannot read directory: " + path);
        }
        return Value::make_pointer(lst);
    });

    // exists(path) → bool
    add_fn(m, "exists", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("os.exists expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("os.exists: string bekleniyor");
        return Value::make_bool(std::filesystem::exists(a[0].as<PolluxString>()->str()));
    });

    // isfile(path) → bool
    add_fn(m, "isfile", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("os.isfile expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("os.isfile: string bekleniyor");
        return Value::make_bool(std::filesystem::is_regular_file(a[0].as<PolluxString>()->str()));
    });

    // isdir(path) → bool
    add_fn(m, "isdir", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("os.isdir expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("os.isdir: string bekleniyor");
        return Value::make_bool(std::filesystem::is_directory(a[0].as<PolluxString>()->str()));
    });

    // mkdir(path) → null
    add_fn(m, "mkdir", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("os.mkdir expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("os.mkdir: string bekleniyor");
        try {
            std::filesystem::create_directories(a[0].as<PolluxString>()->str());
        } catch (...) {
            throw PolluxError("os.mkdir: failed to create directory: " + a[0].as<PolluxString>()->str());
        }
        return Value::make_null();
    });

    // remove(path) → null
    add_fn(m, "remove", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("os.remove expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("os.remove: string bekleniyor");
        try {
            std::filesystem::remove(a[0].as<PolluxString>()->str());
        } catch (...) {
            throw PolluxError("os.remove: silinemedi: " + a[0].as<PolluxString>()->str());
        }
        return Value::make_null();
    });

    // rename(src, dst) → null
    add_fn(m, "rename", [](Value* a, int n) -> Value {
        if (n != 2) throw ArityError("os.rename expects 2 arguments");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String ||
            !a[1].is_pointer() || a[1].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("os.rename: string arguments expected");
        try {
            std::filesystem::rename(a[0].as<PolluxString>()->str(),
                                    a[1].as<PolluxString>()->str());
        } catch (...) {
            throw PolluxError("os.rename: failed to rename");
        }
        return Value::make_null();
    });

    // getenv(name) → string veya null
    add_fn(m, "getenv", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("os.getenv expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("os.getenv: string bekleniyor");
        const char* val = std::getenv(a[0].as<PolluxString>()->str().c_str());
        if (!val) return Value::make_null();
        return PolluxString::make(val);
    });

    // join(a, b, ...) → path string
    add_fn(m, "join", [](Value* a, int n) -> Value {
        if (n < 1) throw ArityError("os.join en az expects 1 argument");
        std::filesystem::path p;
        for (int i = 0; i < n; i++) {
            if (!a[i].is_pointer() || a[i].as_pointer()->kind() != RefCounted::Kind::String)
                throw TypeError("os.join: string arguments expected");
            p /= a[i].as<PolluxString>()->str();
        }
        return PolluxString::make(p.string());
    });

    // basename(path) → string
    add_fn(m, "basename", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("os.basename expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("os.basename: string bekleniyor");
        return PolluxString::make(
            std::filesystem::path(a[0].as<PolluxString>()->str()).filename().string());
    });

    // dirname(path) → string
    add_fn(m, "dirname", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("os.dirname expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("os.dirname: string bekleniyor");
        return PolluxString::make(
            std::filesystem::path(a[0].as<PolluxString>()->str()).parent_path().string());
    });

    return mv;
}

// ── time ─────────────────────────────────────────────────────────────────────

static Value make_time_module() {
    Value mv = PolluxModule::make("time");
    auto* m  = mv.as<PolluxModule>();

    // time() → float (Unix epoch, saniye)
    add_fn(m, "time", [](Value*, int) -> Value {
        using namespace std::chrono;
        auto now = system_clock::now().time_since_epoch();
        double secs = duration<double>(now).count();
        return Value::make_float(secs);
    });

    // time_ns() → int (nanosaniye)
    add_fn(m, "time_ns", [](Value*, int) -> Value {
        using namespace std::chrono;
        auto now = steady_clock::now().time_since_epoch();
        return Value::make_int(duration_cast<nanoseconds>(now).count());
    });

    // sleep(secs) → null
    add_fn(m, "sleep", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("time.sleep expects 1 argument");
        double secs = 0;
        if (a[0].is_float())    secs = a[0].as_float();
        else if (a[0].is_any_int()) secs = static_cast<double>(a[0].to_int64());
        else throw TypeError("time.sleep: numeric argument expected");
        using namespace std::chrono;
        auto dur = duration<double>(secs);
        std::this_thread::sleep_for(dur);
        return Value::make_null();
    });

    // monotonic() → float (monotonic clock, saniye)
    add_fn(m, "monotonic", [](Value*, int) -> Value {
        using namespace std::chrono;
        auto now = steady_clock::now().time_since_epoch();
        return Value::make_float(duration<double>(now).count());
    });

    // strftime(fmt, secs=null) → string
    add_fn(m, "strftime", [](Value* a, int n) -> Value {
        if (n < 1) throw ArityError("time.strftime en az expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("time.strftime: format string bekleniyor");
        std::string fmt = a[0].as<PolluxString>()->str();
        std::time_t t;
        if (n >= 2 && !a[1].is_null()) {
            double secs = a[1].is_float() ? a[1].as_float() : static_cast<double>(a[1].to_int64());
            t = static_cast<std::time_t>(secs);
        } else {
            t = std::time(nullptr);
        }
        std::tm* tm_info = std::localtime(&t);
        char buf[256];
        std::strftime(buf, sizeof(buf), fmt.c_str(), tm_info);
        return PolluxString::make(buf);
    });

    return mv;
}

// ── json ─────────────────────────────────────────────────────────────────────

// İleri bildirim
static std::string json_encode(const Value& v, int depth = 0);
static Value json_decode(const std::string& s, std::size_t& pos);

static std::string json_encode(const Value& v, int depth) {
    if (depth > 64) throw ValueError("json.dumps: max nesting depth exceeded");
    if (v.is_null())  return "null";
    if (v.is_bool())  return v.as_bool() ? "true" : "false";
    if (v.is_int())   return std::to_string(v.as_int48());
    if (v.is_float()) {
        double d = v.as_float();
        if (std::isinf(d) || std::isnan(d))
            throw ValueError("json.dumps: inf/nan JSON'da temsil edilemez");
        std::ostringstream oss;
        oss << std::setprecision(15) << d;
        std::string s = oss.str();
        // Eğer nokta veya e yoksa .0 ekle
        if (s.find('.') == std::string::npos && s.find('e') == std::string::npos)
            s += ".0";
        return s;
    }
    if (v.is_pointer()) {
        auto* p = v.as_pointer();
        if (p->kind() == RefCounted::Kind::String) {
            const std::string& str = v.as<PolluxString>()->str();
            std::string out = "\"";
            for (char c : str) {
                switch (c) {
                case '"':  out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (static_cast<uint8_t>(c) < 0x20) {
                        char esc[8]; std::snprintf(esc, sizeof(esc), "\\u%04x", (uint8_t)c);
                        out += esc;
                    } else out += c;
                }
            }
            out += '"';
            return out;
        }
        if (p->kind() == RefCounted::Kind::List) {
            auto* lst = v.as<PolluxList>();
            std::string out = "[";
            for (std::size_t i = 0; i < lst->size(); i++) {
                if (i > 0) out += ", ";
                out += json_encode(lst->get(i), depth + 1);
            }
            return out + "]";
        }
        if (p->kind() == RefCounted::Kind::Map) {
            auto* map = v.as<PolluxMap>();
            std::string out = "{";
            bool first = true;
            for (auto& [k, vh] : map->entries()) {
                if (!first) out += ", ";
                first = false;
                out += "\"" + k + "\": ";
                out += json_encode(vh.get(), depth + 1);
            }
            return out + "}";
        }
    }
    throw TypeError(std::string("json.dumps: desteklenmeyen tip: ") + v.type_name());
}

static void json_skip_ws(const std::string& s, std::size_t& pos) {
    while (pos < s.size() && (s[pos]==' '||s[pos]=='\t'||s[pos]=='\n'||s[pos]=='\r'))
        ++pos;
}

static Value json_decode(const std::string& s, std::size_t& pos) {
    json_skip_ws(s, pos);
    if (pos >= s.size()) throw ValueError("json.loads: unexpected end of input");
    char c = s[pos];
    // null
    if (s.compare(pos, 4, "null") == 0) { pos += 4; return Value::make_null(); }
    // true / false
    if (s.compare(pos, 4, "true") == 0)  { pos += 4; return Value::make_bool(true); }
    if (s.compare(pos, 5, "false") == 0) { pos += 5; return Value::make_bool(false); }
    // string
    if (c == '"') {
        ++pos;
        std::string out;
        while (pos < s.size() && s[pos] != '"') {
            if (s[pos] == '\\' && pos + 1 < s.size()) {
                ++pos;
                switch (s[pos]) {
                case '"':  out += '"';  break;
                case '\\': out += '\\'; break;
                case '/':  out += '/';  break;
                case 'n':  out += '\n'; break;
                case 'r':  out += '\r'; break;
                case 't':  out += '\t'; break;
                case 'b':  out += '\b'; break;
                case 'f':  out += '\f'; break;
                default:   out += s[pos]; break;
                }
            } else {
                out += s[pos];
            }
            ++pos;
        }
        if (pos >= s.size()) throw ValueError("json.loads: unterminated string");
        ++pos; // closing "
        return PolluxString::make(out);
    }
    // array
    if (c == '[') {
        ++pos;
        auto* lst = new PolluxList();
        json_skip_ws(s, pos);
        if (pos < s.size() && s[pos] == ']') { ++pos; return Value::make_pointer(lst); }
        while (true) {
            lst->push_back(json_decode(s, pos));
            json_skip_ws(s, pos);
            if (pos >= s.size()) { lst->release(); throw ValueError("json.loads: unterminated array"); }
            if (s[pos] == ']') { ++pos; break; }
            if (s[pos] != ',') { lst->release(); throw ValueError("json.loads: ',' bekleniyor"); }
            ++pos;
        }
        return Value::make_pointer(lst);
    }
    // object
    if (c == '{') {
        ++pos;
        auto* map = new PolluxMap();
        json_skip_ws(s, pos);
        if (pos < s.size() && s[pos] == '}') { ++pos; return Value::make_pointer(map); }
        while (true) {
            json_skip_ws(s, pos);
            if (pos >= s.size() || s[pos] != '"') {
                map->release();
                throw ValueError("json.loads: string key bekleniyor");
            }
            Value key_v = json_decode(s, pos);
            std::string key = key_v.as<PolluxString>()->str();
            json_skip_ws(s, pos);
            if (pos >= s.size() || s[pos] != ':') {
                map->release(); throw ValueError("json.loads: ':' bekleniyor");
            }
            ++pos;
            Value val = json_decode(s, pos);
            map->set(PolluxString::make(key), val);
            json_skip_ws(s, pos);
            if (pos >= s.size()) { map->release(); throw ValueError("json.loads: unterminated object"); }
            if (s[pos] == '}') { ++pos; break; }
            if (s[pos] != ',') { map->release(); throw ValueError("json.loads: ',' bekleniyor"); }
            ++pos;
        }
        return Value::make_pointer(map);
    }
    // number
    if (c == '-' || (c >= '0' && c <= '9')) {
        std::size_t start = pos;
        bool is_float = false;
        if (s[pos] == '-') ++pos;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
        if (pos < s.size() && s[pos] == '.') { is_float = true; ++pos;
            while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos; }
        if (pos < s.size() && (s[pos] == 'e' || s[pos] == 'E')) { is_float = true; ++pos;
            if (pos < s.size() && (s[pos]=='+' || s[pos]=='-')) ++pos;
            while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos; }
        std::string num_str = s.substr(start, pos - start);
        if (is_float) return Value::make_float(std::stod(num_str));
        return Value::make_int(std::stoll(num_str));
    }
    throw ValueError(std::string("json.loads: unexpected character: ") + c);
}

static Value make_json_module() {
    Value mv = PolluxModule::make("json");
    auto* m  = mv.as<PolluxModule>();

    // dumps(obj) → string
    add_fn(m, "dumps", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("json.dumps expects 1 argument");
        return PolluxString::make(json_encode(a[0]));
    });

    // loads(str) → value
    add_fn(m, "loads", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("json.loads expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("json.loads: string expected");
        const std::string& s = a[0].as<PolluxString>()->str();
        std::size_t pos = 0;
        Value result = json_decode(s, pos);
        json_skip_ws(s, pos);
        if (pos != s.size()) throw ValueError("json.loads: trailing characters after value");
        return result;
    });

    // dump(obj, filename) → null  (dosyaya yaz)
    add_fn(m, "dump", [](Value* a, int n) -> Value {
        if (n != 2) throw ArityError("json.dump expects 2 arguments");
        if (!a[1].is_pointer() || a[1].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("json.dump: second argument must be a filename (string)");
        std::string encoded = json_encode(a[0]);
        std::ofstream f(a[1].as<PolluxString>()->str());
        if (!f) throw PolluxError("json.dump: cannot open file: " + a[1].as<PolluxString>()->str());
        f << encoded;
        return Value::make_null();
    });

    // load(filename) → value  (dosyadan oku)
    add_fn(m, "load", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("json.load expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::String)
            throw TypeError("json.load: filename (string) expected");
        std::ifstream f(a[0].as<PolluxString>()->str());
        if (!f) throw PolluxError("json.load: cannot open file: " + a[0].as<PolluxString>()->str());
        std::string content((std::istreambuf_iterator<char>(f)),
                             std::istreambuf_iterator<char>());
        std::size_t pos = 0;
        return json_decode(content, pos);
    });

    return mv;
}

void VM::register_builtins() {
    // Stdlib modules are registered as lazy builders — constructed on first import.
    // This reduces startup from ~7ms to ~1ms for programs that don't use all modules.
    lazy_modules_["math"]   = make_math_module;
    lazy_modules_["io"]     = make_io_module;
    lazy_modules_["random"] = make_random_module;
    lazy_modules_["os"]     = make_os_module;
    lazy_modules_["time"]   = make_time_module;
    lazy_modules_["json"]   = make_json_module;

    // ── Global built-in fonksiyonlar ──────────────────────────────────────────
    auto gfn = [&](const char* name, NativeFn::RawFn fn) {
        set_global_by_name(name, NativeFn::make(name, std::move(fn)));
    };

    // type(x) → string
    gfn("type", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("type() expects 1 argument");
        return PolluxString::make(a[0].type_name());
    });

    // len(x) → int
    gfn("len", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("len() expects 1 argument");
        if (!a[0].is_pointer()) throw TypeError("len(): string, list or map expected");
        auto* p = a[0].as_pointer();
        if (p->kind() == RefCounted::Kind::String)
            return Value::make_int((int64_t)a[0].as<PolluxString>()->str().size());
        if (p->kind() == RefCounted::Kind::List)
            return Value::make_int((int64_t)a[0].as<PolluxList>()->size());
        if (p->kind() == RefCounted::Kind::Map)
            return Value::make_int((int64_t)a[0].as<PolluxMap>()->size());
        throw TypeError("len(): string, list or map expected");
    });

    // str(x) → string
    gfn("str", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("str() expects 1 argument");
        return PolluxString::make(value_to_string(a[0]));
    });

    // int(x) → int
    gfn("int", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("int() expects 1 argument");
        if (a[0].is_int())   return a[0];
        if (a[0].is_float()) return Value::make_int((int64_t)a[0].as_float());
        if (a[0].is_bool())  return Value::make_int(a[0].as_bool() ? 1 : 0);
        if (a[0].is_pointer() && a[0].as_pointer()->kind() == RefCounted::Kind::String) {
            try { return Value::make_int(std::stoll(a[0].as<PolluxString>()->str())); }
            catch (...) { throw ValueError("int(): invalid string: " + a[0].as<PolluxString>()->str()); }
        }
        throw TypeError(std::string("int(): cannot convert type: ") + a[0].type_name());
    });

    // float(x) → float
    gfn("float", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("float() expects 1 argument");
        if (a[0].is_float())   return a[0];
        if (a[0].is_any_int()) return Value::make_float((double)a[0].to_int64());
        if (a[0].is_bool())    return Value::make_float(a[0].as_bool() ? 1.0 : 0.0);
        if (a[0].is_pointer() && a[0].as_pointer()->kind() == RefCounted::Kind::String) {
            try { return Value::make_float(std::stod(a[0].as<PolluxString>()->str())); }
            catch (...) { throw ValueError("float(): invalid string: " + a[0].as<PolluxString>()->str()); }
        }
        throw TypeError(std::string("float(): cannot convert type: ") + a[0].type_name());
    });

    // bool(x) → bool
    gfn("bool", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("bool() expects 1 argument");
        if (a[0].is_null())  return Value::make_bool(false);
        if (a[0].is_bool())  return a[0];
        if (a[0].is_int())   return Value::make_bool(a[0].as_int48() != 0);
        if (a[0].is_float()) return Value::make_bool(a[0].as_float() != 0.0);
        if (a[0].is_pointer()) {
            auto* p = a[0].as_pointer();
            if (p->kind() == RefCounted::Kind::String)
                return Value::make_bool(!a[0].as<PolluxString>()->str().empty());
            if (p->kind() == RefCounted::Kind::List)
                return Value::make_bool(a[0].as<PolluxList>()->size() > 0);
            if (p->kind() == RefCounted::Kind::Map)
                return Value::make_bool(a[0].as<PolluxMap>()->size() > 0);
            return Value::make_bool(true);
        }
        return Value::make_bool(true);
    });

    // abs(x) → int veya float
    gfn("abs", [](Value* a, int n) -> Value {
        if (n != 1) throw ArityError("abs() expects 1 argument");
        if (a[0].is_int())     return Value::make_int(std::abs(a[0].as_int48()));
        if (a[0].is_any_int()) return Value::make_int(std::abs(a[0].to_int64()));
        if (a[0].is_float())   return Value::make_float(std::fabs(a[0].as_float()));
        throw TypeError("abs(): numeric argument expected");
    });

    // min(a, b, ...) veya min(list)
    gfn("min", [](Value* a, int n) -> Value {
        if (n == 0) throw ArityError("min() en az expects 1 argument");
        if (n == 1 && a[0].is_pointer() && a[0].as_pointer()->kind() == RefCounted::Kind::List) {
            auto* lst = a[0].as<PolluxList>();
            if (lst->size() == 0) throw ValueError("min(): empty list");
            Value m = lst->get(0);
            for (std::size_t i = 1; i < lst->size(); i++)
                if (lst->get(i).compare(m) < 0) m = lst->get(i);
            return m;
        }
        Value m = a[0];
        for (int i = 1; i < n; i++)
            if (a[i].compare(m) < 0) m = a[i];
        return m;
    });

    // max(a, b, ...) veya max(list)
    gfn("max", [](Value* a, int n) -> Value {
        if (n == 0) throw ArityError("max() en az expects 1 argument");
        if (n == 1 && a[0].is_pointer() && a[0].as_pointer()->kind() == RefCounted::Kind::List) {
            auto* lst = a[0].as<PolluxList>();
            if (lst->size() == 0) throw ValueError("max(): empty list");
            Value m = lst->get(0);
            for (std::size_t i = 1; i < lst->size(); i++)
                if (lst->get(i).compare(m) > 0) m = lst->get(i);
            return m;
        }
        Value m = a[0];
        for (int i = 1; i < n; i++)
            if (a[i].compare(m) > 0) m = a[i];
        return m;
    });

    // range(stop) / range(start,stop) / range(start,stop,step) → list
    gfn("range", [](Value* a, int n) -> Value {
        if (n < 1 || n > 3) throw ArityError("range() expects 1-3 arguments");
        int64_t start=0, stop=0, step=1;
        if (n == 1) { stop  = a[0].to_int64(); }
        if (n >= 2) { start = a[0].to_int64(); stop = a[1].to_int64(); }
        if (n == 3) { step  = a[2].to_int64(); }
        if (step == 0) throw ValueError("range(): step cannot be zero");
        // Return a lazy RangeIter — O(1) memory, same as for .. syntax
        return RangeIter::make(start, stop, step, /*inclusive=*/false);
    });

    // input(prompt="") → string
    gfn("input", [](Value* a, int n) -> Value {
        if (n >= 1) std::printf("%s", value_to_string(a[0]).c_str());
        std::string line;
        if (!std::getline(std::cin, line)) return Value::make_null();
        return PolluxString::make(line);
    });

    // zip(list1, list2, ...) → [[a1,b1,...], ...]
    gfn("zip", [](Value* a, int n) -> Value {
        if (n < 2) throw ArityError("zip() expects at least 2 arguments");
        for (int i = 0; i < n; i++)
            if (!a[i].is_pointer() || a[i].as_pointer()->kind() != RefCounted::Kind::List)
                throw TypeError("zip(): all arguments must be lists");
        std::size_t min_len = a[0].as<PolluxList>()->size();
        for (int i = 1; i < n; i++)
            min_len = std::min(min_len, a[i].as<PolluxList>()->size());
        auto* result = new PolluxList();
        for (std::size_t i = 0; i < min_len; i++) {
            auto* pair = new PolluxList();
            for (int j = 0; j < n; j++) pair->push_back(a[j].as<PolluxList>()->get(i));
            result->push_back(Value::make_pointer(pair));
            pair->release();
        }
        return Value::make_pointer(result);
    });

    // enumerate(list, start=0) → [[0,v0], [1,v1], ...]
    gfn("enumerate", [](Value* a, int n) -> Value {
        if (n < 1) throw ArityError("enumerate() en az expects 1 argument");
        if (!a[0].is_pointer() || a[0].as_pointer()->kind() != RefCounted::Kind::List)
            throw TypeError("enumerate(): list expected");
        int64_t start = (n >= 2) ? a[1].to_int64() : 0;
        auto* src    = a[0].as<PolluxList>();
        auto* result = new PolluxList();
        for (std::size_t i = 0; i < src->size(); i++) {
            auto* pair = new PolluxList();
            pair->push_back(Value::make_int(start + (int64_t)i));
            pair->push_back(src->get(i));
            result->push_back(Value::make_pointer(pair));
            pair->release();
        }
        return Value::make_pointer(result);
    });

    // ── Built-in exception type constructors ──────────────────────────────────
    // ValueError("msg"), TypeError("msg") etc. → create PolluxException objects
    // The BoundFn receives cap=null; type name is embedded in the NativeFn's name field.
    {
        NativeFn::BoundFn exc_ctor = [](Value /*cap*/, Value* /*a*/, int /*n*/) -> Value {
            // This lambda can't access its name — use cap to carry the type name
            // Actually cap IS the type name string (PolluxString)
            // But we set cap=null here... 
            // Instead, each is registered separately via a helper:
            return Value::make_null(); // placeholder, not called
        };
        (void)exc_ctor;
        // Register each exception type with its name captured via a separate NativeFn name
        auto reg_exc = [&](const char* tname) {
            // Use the NativeFn's own name as the type name (accessed via _cap which is a string)
            Value cap_str = PolluxString::make(tname);
            NativeFn::BoundFn fn = [](Value _cap, Value* a, int n) -> Value {
                const std::string& type_name = _cap.as<PolluxString>()->str();
                std::string msg = (n >= 1 && a[0].is_pointer() &&
                                   a[0].as_pointer()->kind() == RefCounted::Kind::String)
                                  ? a[0].as<PolluxString>()->str() : "";
                return PolluxException::make(type_name, msg);
            };
            Value nfv = NativeFn::make_bound(tname, fn, cap_str);
            // make_bound retains cap_str (ref=2); PolluxString::make gave ref=1.
            // Release the extra ref we hold (cap_str is raw Value, no RAII):
            if (cap_str.is_pointer()) cap_str.as_pointer()->release();
            set_global_by_name(tname, nfv);
            if (nfv.is_pointer()) nfv.as_pointer()->release(); // set_global retained it
        };
        for (const char* ename : {"ValueError", "TypeError", "NameError",
                                   "KeyError", "IndexError", "AttributeError",
                                   "ArityError", "ZeroDivisionError",
                                   "RecursionError", "StopIteration",
                                   "NotImplementedError", "RuntimeError",
                                   "IOError", "ImportError", "Exception"})
            reg_exc(ename);
    }
}


// ══════════════════════════════════════════════════════════════════════════════
// Register VM — exec_register (Faz B)
//
// Mimari:
//   · regs_: global register bankası (ValueHandle), frame bazlı offset ile erişim
//   · frame.reg_base: bu frame'in ilk register'ının bankadaki indeksi
//   · Instruction fetch: rinstructions[ip++]  (32-bit uint32_t)
//   · Dispatch: computed goto (stack VM ile aynı teknik)
//
// RC kuralı:
//   regs_pool_[reg_base + r] = ValueHandle — sahip, RC otomatik
//   Okurken: regs_pool_[r] → Value (direct)
// ══════════════════════════════════════════════════════════════════════════════

// RSET: ValueHandle assignment — RC otomatik (operator= retain+release yapar)
#define RSET(base, r, v) \
    regs_pool_[(base) + (r)] = (v)

// RSET_PRIM: primitive write, old value may be any type.
#define RSET_PRIM(base, r, v)     regs_pool_[(base) + (r)].set_prim(v)

// RSET_PRIM_FAST: ultra-fast primitive write — old slot MUST be primitive too.
// Use only for arithmetic/comparison results where dest register never held heap objects.
// (RSET_PRIM defined above)

// RGET: Value borrow — sıfır maliyet
#define RGET(base, r) \
    regs_pool_[(base) + (r)].get()

// RSET_OWN: RSET for newly heap-allocated Values (ref=1 from new).
// RSET retains to ref=2; then we release to bring back to ref=1.
// For primitives: is_pointer()=false → no release → zero overhead.
#define RSET_OWN(base, r, v) do {     Value _own_v = (v);     regs_pool_[(base) + (r)] = _own_v;     if (__builtin_expect(_own_v.is_pointer(), 0)) _own_v.as_pointer()->release(); } while(0)

Value VM::exec_register(CodeObject* entry) {
    // ── Frame ve register bankası hazırlığı ──────────────────────────────────
    int rb = static_cast<int>(regs_size());

    int n_regs = entry->n_regs > 0 ? entry->n_regs : 256;
    regs_resize(rb + n_regs);

    CallFrame root_frame(entry, nullptr, 0, 0, entry->name);
    root_frame.reg_base = rb;
    call_stack_.push_back(root_frame);

    std::size_t target_depth = call_stack_.size() - 1;

    // Frame temizleyici: pointer değerlerin RC'sini serbest bırak
    auto cleanup_frame = [&](int frame_rb, int /*frame_n_regs*/, bool has_ptrs) {
        if (static_cast<int>(regs_size()) > frame_rb) {
            if (has_ptrs) {
                regs_resize(frame_rb);  // full RC release scan
            } else {
                regs_top_ = frame_rb;   // O(1) — no pointers, skip destructors
            }
        }
    };

    // ── Dispatch döngüsü ─────────────────────────────────────────────────────
    while (call_stack_.size() > target_depth) {
        CallFrame& frame    = call_stack_.back();
        CodeObject* co      = frame.code;
        const int   fbase   = frame.reg_base;
        const auto& rins    = co->rinstructions;
        const auto& rln     = co->rlines;
        const int   n_instr = static_cast<int>(rins.size());

        if (frame.ip >= n_instr) {
            // Implicit return null
            int ret_rb = frame.reg_base;
            int ret_nr = co->n_regs > 0 ? co->n_regs : 256;
            call_stack_.pop_back();
            cleanup_frame(ret_rb, ret_nr, call_stack_.empty() ? true : call_stack_.back().code->has_pointer_regs);
            if (call_stack_.size() == target_depth) return Value::make_null();
            // Dönüş değeri null olarak bir üst frame'in beklenene yazılacak
            // (CALL'ın rA'sına) — sonraki instruction bu değeri kullanır.
            continue;
        }

        int line = 0;
        uint32_t ins = 0;
        uint8_t rA = 0, rB = 0, rC = 0;
        try {

#ifdef __GNUC__
#define DISPATCH() do { \
    if (__builtin_expect(frame.ip >= n_instr, 0)) goto L_DISPATCH_END; \
    ins = rins[static_cast<std::size_t>(frame.ip)]; \
    frame.ip++; \
    ++instr_count_; \
    rA = rins_rA(ins); rB = rins_rB(ins); rC = rins_rC(ins); \
    if (__builtin_expect(trace_exec_, 0)) { \
        std::fprintf(stderr, "  [%-12s:%3d] %4d %-14s r%d", \
            co->name.c_str(), \
            (frame.ip>1&&static_cast<std::size_t>(frame.ip-2)<rln.size())?rln[frame.ip-2]:0, \
            frame.ip-1, rop_name(rins_op(ins)), rA); \
        if (rB||rC) std::fprintf(stderr, ", r%d, r%d", rB, rC); \
        std::fprintf(stderr, "\n"); \
    } \
    goto *cg_dispatch_table[static_cast<uint8_t>(rins_op(ins))]; \
} while(0)

        static void* cg_dispatch_table[256];
        static bool cg_initialized = false;
        if (__builtin_expect(!cg_initialized, 0)) {
            for (int _i=0;_i<256;_i++) cg_dispatch_table[_i]=&&L_CG_DEFAULT;
            cg_initialized=true;
        }
        // Hot opcodes
        #define R(op) cg_dispatch_table[static_cast<uint8_t>(ROp::op)] = &&L_##op
        R(LOAD_K);R(LOAD_NULL);R(LOAD_BOOL);R(MOVE);R(LOAD_GLOBAL);R(STORE_GLOBAL);
        R(ADD);R(SUB);R(MUL);R(DIV);R(MOD);R(IDIV);R(NEG);
        R(EQ);R(NEQ);R(LT);R(GT);R(LTE);R(GTE);
        R(JUMP);R(JUMP_IF_FALSE);R(JUMP_IF_TRUE);
        R(CALL);R(RETURN);R(RETURN_NULL);R(PRINT);
        R(LOAD_ATTR);R(STORE_ATTR);R(LOAD_INDEX);R(STORE_INDEX);
        R(BUILD_LIST);R(BUILD_MAP);R(MAKE_FN);R(MAKE_CLOSURE);
        R(MAKE_ITER);R(ITER_NEXT);R(MAKE_RANGE);R(SETUP_EXCEPT);R(POP_EXCEPT);R(RAISE);
        R(NOT);R(BAND);R(BOR);R(BXOR);R(BLSH);R(BRSH);R(BINV);
        R(FORMAT_STR);R(IMPORT);R(IMPORT_FROM);
        R(LOAD_UPVAL);R(STORE_UPVAL);R(CAPTURE);R(MAKE_CELL);R(CELL_GET);R(CELL_SET);
        R(TAIL_CALL);R(SELF_TAIL_CALL);R(NOP);
        R(ADD_K);R(SUB_K);R(LT_K);R(LTE_K);
        #undef R

        // Initial fetch and dispatch
        if (frame.ip >= n_instr) goto L_DISPATCH_END;
        ins = rins[static_cast<std::size_t>(frame.ip)];
        frame.ip++;
        ++instr_count_;
        rA=rins_rA(ins); rB=rins_rB(ins); rC=rins_rC(ins);
        goto *cg_dispatch_table[static_cast<uint8_t>(rins_op(ins))];

        // ── Computed goto handlers ────────────────────────────────────────────
        // Outer while(false) so that "break" exits to L_DISPATCH_END
        while(false) { switch(static_cast<ROp>(0)){default:break;} } // dummy
        // real handlers use goto labels; "break" replaced by DISPATCH()
        // We keep the switch() structure but convert case labels to goto targets

#define CASE(op) goto L_END_CG; L_##op: { ROp __dummy_op = ROp::op; (void)__dummy_op;
#define END_CASE } DISPATCH(); goto L_END_CG; L_END_CG:

        // The following is the actual handler code, refactored as goto labels.
        // For compilers without GCC extensions, fall through to switch below.
        goto L_CG_BEGIN;
        L_CG_DEFAULT:
        L_CG_BEGIN:
        {
#endif // __GNUC__

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-label"
        while (frame.ip < n_instr) {
            ins  = rins[static_cast<std::size_t>(frame.ip)];
            frame.ip++;

            ROp op = rins_op(ins);
            rA = rins_rA(ins);
            rB = rins_rB(ins);
            rC = rins_rC(ins);

            switch (op) {

            // ── Yükleme ──────────────────────────────────────────────────────
            L_LOAD_K: case ROp::LOAD_K: {
                uint16_t Kx = rins_Bx(ins);
                RSET(fbase, rA, co->constants[Kx].get());
                DISPATCH();
            }
            L_LOAD_NULL: case ROp::LOAD_NULL:
                RSET(fbase, rA, Value::make_null());  // use RSET: register may hold pointer
                DISPATCH();

            L_LOAD_BOOL: case ROp::LOAD_BOOL:
                RSET(fbase, rA, Value::make_bool(rB != 0));  // use RSET: register may hold pointer
                if (rC) frame.ip++;
                DISPATCH();

            L_MOVE: case ROp::MOVE:
                RSET(fbase, rA, RGET(fbase, rB));
                DISPATCH();

            // ── Globals ──────────────────────────────────────────────────────
            L_LOAD_GLOBAL: case ROp::LOAD_GLOBAL: {
                // IC fast path: cached global_vec_ index — no string lookup
                std::size_t ci_g = static_cast<std::size_t>(frame.ip - 1);
                if (__builtin_expect(ci_g < co->global_ic_.size() &&
                                     co->global_ic_[ci_g] >= 0, 1)) {
                    std::size_t gi = static_cast<std::size_t>(co->global_ic_[ci_g]);
                    RSET(fbase, rA, globals_vec_[gi].get());
                    DISPATCH();
                }
                // IC miss: resolve via string_pool → globals_idx_
                uint16_t sp_idx = rins_Bx(ins);
                const std::string& nm = co->string_pool[static_cast<std::size_t>(sp_idx)];
                auto git = globals_idx_.find(nm);
                if (__builtin_expect(git == globals_idx_.end(), 0))
                    throw NameError("'" + nm + "' is not defined");
                std::size_t gi = static_cast<std::size_t>(git->second);
                if (__builtin_expect(gi >= globals_vec_.size() ||
                    globals_vec_[gi].get().is_null(), 0))
                    throw NameError("'" + nm + "' is not defined");
                // Cache the index
                if (ci_g >= co->global_ic_.size())
                    co->global_ic_.resize(ci_g + 1, -1);
                co->global_ic_[ci_g] = static_cast<int32_t>(gi);
                RSET(fbase, rA, globals_vec_[gi].get());
                DISPATCH();
            }
            L_STORE_GLOBAL: case ROp::STORE_GLOBAL: {
                uint16_t sp_idx = rins_Bx(ins);
                const std::string& nm = co->string_pool[static_cast<std::size_t>(sp_idx)];
                int gidx = global_idx(nm);
                std::size_t gi = static_cast<std::size_t>(gidx);
                if (gi >= globals_vec_.size()) globals_vec_.resize(gi + 1);
                globals_vec_[gi] = RGET(fbase, rA);
                DISPATCH();
            }

            // ── Upvalues ─────────────────────────────────────────────────────
            L_LOAD_UPVAL: case ROp::LOAD_UPVAL:
                // rA = dest, rB = upvalue_index
                if (!frame.closure)
                    throw PolluxError(std::string("LOAD_UPVAL: no closure in fn '") + co->name + "'");
                if (static_cast<std::size_t>(rB) >= frame.closure->upvalues.size())
                    throw PolluxError("LOAD_UPVAL: upvalue index " + std::to_string((int)rB) + " OOB");
                {
                    Value cell = frame.closure->upvalues[rB].get();
                    if (cell.is_pointer() &&
                        cell.as_pointer()->kind() == RefCounted::Kind::UpvalueCell) {
                        RSET(fbase, rA, cell.as<UpvalueCell>()->value.get());
                    } else {
                        // Backward compat: immutable capture (raw value)
                        RSET(fbase, rA, cell);
                    }
                }
                DISPATCH();

            L_STORE_UPVAL: case ROp::STORE_UPVAL:
                if (!frame.closure)
                    throw PolluxError("STORE_UPVAL: not in a closure frame");
                if (static_cast<std::size_t>(rB) >= frame.closure->upvalues.size())
                    throw PolluxError("STORE_UPVAL: upvalue index out of bounds");
                {
                    Value cell = frame.closure->upvalues[rB].get();
                    if (cell.is_pointer() &&
                        cell.as_pointer()->kind() == RefCounted::Kind::UpvalueCell) {
                        cell.as<UpvalueCell>()->value = RGET(fbase, rA);
                    } else {
                        // Immutable upvalue — yazmaya izin verme (ya da sessizce yoksay)
                        throw PolluxError("immutable upvalue'a yazma");
                    }
                }
                DISPATCH();

            // ── Aritmetik — int fast path ─────────────────────────────────────
            L_ADD: case ROp::ADD: {
                Value a = RGET(fbase, rB), b = RGET(fbase, rC);
                if (__builtin_expect(a.is_int() && b.is_int(), 1))
                    RSET_PRIM(fbase, rA, Value::make_int(a.as_int48() + b.as_int48()));
                else RSET_OWN(fbase, rA, arith_add(a, b));
                DISPATCH();
            }
            L_SUB: case ROp::SUB: {
                Value a = RGET(fbase, rB), b = RGET(fbase, rC);
                if (__builtin_expect(a.is_int() && b.is_int(), 1))
                    RSET_PRIM(fbase, rA, Value::make_int(a.as_int48() - b.as_int48()));
                else RSET_OWN(fbase, rA, arith_sub(a, b));
                DISPATCH();
            }
            L_MUL: case ROp::MUL: {
                Value a = RGET(fbase, rB), b = RGET(fbase, rC);
                if (__builtin_expect(a.is_int() && b.is_int(), 1))
                    RSET_PRIM(fbase, rA, Value::make_int(a.as_int48() * b.as_int48()));
                else RSET_OWN(fbase, rA, arith_mul(a, b));
                DISPATCH();
            }
            L_DIV: case ROp::DIV: {
                Value _da=RGET(fbase,rB), _db=RGET(fbase,rC);
                if (__builtin_expect(_da.is_int()&&_db.is_int(),1)) {
                    int64_t ib=_db.as_int48();
                    if (__builtin_expect(ib==0,0)) throw ZeroDivisionError("division by zero");
                    RSET(fbase, rA, Value::make_float((double)_da.as_int48()/(double)ib));
                } else RSET(fbase, rA, arith_div(_da, _db));
                DISPATCH();
            }
            L_MOD: case ROp::MOD: {
                Value _ma=RGET(fbase,rB), _mb=RGET(fbase,rC);
                if (__builtin_expect(_ma.is_int()&&_mb.is_int(),1)) {
                    int64_t ia=_ma.as_int48(), ib=_mb.as_int48();
                    if (__builtin_expect(ib==0,0)) throw ZeroDivisionError("modulo division by zero");
                    int64_t r=ia%ib; if (r!=0&&(r^ib)<0) r+=ib;
                    RSET_PRIM(fbase, rA, Value::make_int(r));
                } else RSET(fbase, rA, arith_mod(_ma, _mb));
                DISPATCH();
            }
            L_IDIV: case ROp::IDIV: {
                Value _a=RGET(fbase,rB), _b=RGET(fbase,rC);
                if (__builtin_expect(_a.is_any_int()&&_b.is_any_int(),1)) {
                    int64_t ia=_a.to_int64(), ib=_b.to_int64();
                    if (__builtin_expect(ib==0,0)) throw ZeroDivisionError("integer division by zero");
                    int64_t q=ia/ib;
                    if ((ia^ib)<0 && q*ib!=ia) q--;  // floor correction
                    Value res = Value::make_int(q);
                    if (res.is_pointer()) { RSET_OWN(fbase, rA, res); }
                    else                 { RSET_PRIM(fbase, rA, res); }
                } else {
                    if (!_a.is_any_int()&&!_a.is_float()) type_error("//", _a.type_name(), _b.type_name());
                    if (!_b.is_any_int()&&!_b.is_float()) type_error("//", _a.type_name(), _b.type_name());
                    double fa=_a.is_any_int()?(double)_a.to_int64():_a.as_float();
                    double fb=_b.is_any_int()?(double)_b.to_int64():_b.as_float();
                    if (__builtin_expect(fb==0.0,0)) throw ZeroDivisionError("integer division by zero");
                    RSET_PRIM(fbase, rA, Value::make_float(std::floor(fa/fb)));
                }
                DISPATCH();
            }
            L_NEG: case ROp::NEG: {
                Value v = RGET(fbase, rB);
                if (v.is_int())     RSET(fbase, rA, Value::make_int(-v.as_int48()));
                else if (v.is_float()) RSET(fbase, rA, Value::make_float(-v.as_float()));
                else if (v.is_any_int()) RSET(fbase, rA, Value::make_int(-v.to_int64()));
                else type_error("unary -", v.type_name());
                DISPATCH();
            }

            // ── Bitwise ──────────────────────────────────────────────────────
            L_BAND: case ROp::BAND: {
                Value a=RGET(fbase,rB), b=RGET(fbase,rC);
                if (!a.is_any_int()||!b.is_any_int()) type_error("&",a.type_name(),b.type_name());
                RSET(fbase, rA, Value::make_int(a.to_int64()&b.to_int64())); break;
            }
            L_BOR: case ROp::BOR: {
                Value a=RGET(fbase,rB), b=RGET(fbase,rC);
                if (!a.is_any_int()||!b.is_any_int()) type_error("|",a.type_name(),b.type_name());
                RSET(fbase, rA, Value::make_int(a.to_int64()|b.to_int64())); break;
            }
            L_BXOR: case ROp::BXOR: {
                Value a=RGET(fbase,rB), b=RGET(fbase,rC);
                if (!a.is_any_int()||!b.is_any_int()) type_error("^",a.type_name(),b.type_name());
                RSET(fbase, rA, Value::make_int(a.to_int64()^b.to_int64())); break;
            }
            L_BLSH: case ROp::BLSH: {
                Value a=RGET(fbase,rB), b=RGET(fbase,rC);
                if (!a.is_any_int()||!b.is_any_int()) type_error("<<",a.type_name(),b.type_name());
                int64_t sh=b.to_int64();
                if (sh<0||sh>=64) throw ValueError("invalid shift amount");
                RSET(fbase, rA, Value::make_int(a.to_int64()<<sh)); break;
            }
            L_BRSH: case ROp::BRSH: {
                Value a=RGET(fbase,rB), b=RGET(fbase,rC);
                if (!a.is_any_int()||!b.is_any_int()) type_error(">>",a.type_name(),b.type_name());
                int64_t sh=b.to_int64();
                if (sh<0||sh>=64) throw ValueError("invalid shift amount");
                RSET(fbase, rA, Value::make_int(a.to_int64()>>sh)); break;
            }
            L_BINV: case ROp::BINV: {
                Value v=RGET(fbase,rB);
                if (!v.is_any_int()) type_error("~",v.type_name());
                RSET(fbase, rA, Value::make_int(~v.to_int64())); break;
            }

            // ── Karşılaştırma ─────────────────────────────────────────────────
            L_EQ: case ROp::EQ:  RSET_PRIM(fbase,rA, Value::make_bool(RGET(fbase,rB)==RGET(fbase,rC))); break;
            L_NEQ: case ROp::NEQ: RSET_PRIM(fbase,rA, Value::make_bool(RGET(fbase,rB)!=RGET(fbase,rC))); break;
            L_LT: case ROp::LT: {
                Value _ca=RGET(fbase,rB),_cb=RGET(fbase,rC);
                if (__builtin_expect(_ca.is_int()&&_cb.is_int(),1))
                    RSET_PRIM(fbase,rA,Value::make_bool(_ca.as_int48()<_cb.as_int48()));
                else RSET_PRIM(fbase,rA,Value::make_bool(_ca.compare(_cb)<0));
                DISPATCH();
            }
            L_GT: case ROp::GT: {
                Value _ca=RGET(fbase,rB),_cb=RGET(fbase,rC);
                if (__builtin_expect(_ca.is_int()&&_cb.is_int(),1))
                    RSET_PRIM(fbase,rA,Value::make_bool(_ca.as_int48()>_cb.as_int48()));
                else RSET_PRIM(fbase,rA,Value::make_bool(_ca.compare(_cb)>0));
                DISPATCH();
            }
            L_LTE: case ROp::LTE: {
                Value _ca=RGET(fbase,rB),_cb=RGET(fbase,rC);
                if (__builtin_expect(_ca.is_int()&&_cb.is_int(),1))
                    RSET_PRIM(fbase,rA,Value::make_bool(_ca.as_int48()<=_cb.as_int48()));
                else RSET_PRIM(fbase,rA,Value::make_bool(_ca.compare(_cb)<=0));
                DISPATCH();
            }
            L_GTE: case ROp::GTE: {
                Value _ca=RGET(fbase,rB),_cb=RGET(fbase,rC);
                if (__builtin_expect(_ca.is_int()&&_cb.is_int(),1))
                    RSET_PRIM(fbase,rA,Value::make_bool(_ca.as_int48()>=_cb.as_int48()));
                else RSET_PRIM(fbase,rA,Value::make_bool(_ca.compare(_cb)>=0));
                DISPATCH();
            }
            L_NOT: case ROp::NOT: RSET(fbase,rA, Value::make_bool(!RGET(fbase,rB).truthy())); break;

            // ── Kontrol akışı ─────────────────────────────────────────────────
            L_JUMP: case ROp::JUMP:
                frame.ip += rins_sBx(ins);
                DISPATCH();
            L_JUMP_IF_TRUE: case ROp::JUMP_IF_TRUE:
                if (RGET(fbase, rA).truthy()) frame.ip += rins_sBx(ins);
                DISPATCH();
            L_JUMP_IF_FALSE: case ROp::JUMP_IF_FALSE:
                if (!RGET(fbase, rA).truthy()) frame.ip += rins_sBx(ins);
                DISPATCH();

            // ── Fonksiyon çağrısı ─────────────────────────────────────────────
            // CALL rA, rB, rC:
            //   rA = callee
            //   rB = arg base register (regs[fbase+rB..fbase+rB+rC-1] = arglar)
            //   rC = n_args
            //   Sonuç: regs[fbase+rA] ← dönüş değeri
            L_CALL: case ROp::CALL: {
                Value callee = RGET(fbase, rA);
                int n_args = static_cast<int>(rC);
                if (!callee.is_pointer())
                    throw TypeError(std::string("'") + callee.type_name() + "' is not callable");

                // IC PRE-CHECK
                RefCounted* raw_callee = callee.as_pointer();
                
                {
                    std::size_t ci = static_cast<std::size_t>(frame.ip - 1);
                    if (ci < co->call_ic_.size() &&
                                        ci < co->call_ic_nparams_.size() &&
                                        co->call_ic_[ci] == raw_callee) {
                        // IC HIT: cached n_params+n_regs — no CodeObject dereference
                        CodeObject* callee_co = co->call_ico_[ci];
                        Closure*    callee_cl = static_cast<Closure*>(co->call_icl_[ci]);
                        int n_params = co->call_ic_nparams_[ci];
                        if (__builtin_expect(n_args != n_params, 0))
                            throw ArityError("'" + callee_co->name + "' expects " +
                                std::to_string(n_params) + " argument(s), got " +
                                std::to_string(n_args) + " given");
                        if (__builtin_expect(call_stack_.size() >= recursion_limit_, 0))
                            throw PolluxRaise(PolluxException::make("RecursionError",
                                "max recursion depth exceeded (" + std::to_string(recursion_limit_) + ")"));
                        int new_rb = regs_size();
                        regs_resize(new_rb + co->call_ic_nregs_[ci]);
                        for (int i = 0; i < n_args; i++)
                            RSET(new_rb, i, RGET(fbase, rB + i));
                        CallFrame nf(callee_co, callee_cl, 0, 0, callee_co->name);
                        nf.reg_base   = new_rb;
                        nf.stack_base = static_cast<int>(rA);
                        call_stack_.push_back(std::move(nf));
                        goto next_frame_r;
                    }
                }


                // NativeFn — direkt çağır, frame yok
                if (raw_callee->kind() == RefCounted::Kind::NativeFn) {
                    // Argümanları geçici diziye kopyala
                    Value sbuf[16]; Value* args = sbuf;
                    std::vector<Value> heap_args;
                    if (n_args > 16) { heap_args.resize(n_args); args = heap_args.data(); }
                    for (int i = 0; i < n_args; i++)
                        args[i] = RGET(fbase, rB + i);
                    Value result;
                    try {
                        result = callee.as<NativeFn>()->call(args, n_args);
                    } catch (const ValueError& e) {
                        throw PolluxRaise(PolluxException::make("ValueError", e.what()));
                    } catch (const TypeError& e) {
                        throw PolluxRaise(PolluxException::make("TypeError", e.what()));
                    } catch (const ArityError& e) {
                        throw PolluxRaise(PolluxException::make("ArityError", e.what()));
                    } catch (const AttributeError& e) {
                        throw PolluxRaise(PolluxException::make("AttributeError", e.what()));
                    } catch (const KeyError& e) {
                        throw PolluxRaise(PolluxException::make("KeyError", e.what()));
                    } catch (const PolluxError& e) {
                        throw PolluxRaise(PolluxException::make("Error", e.what()));
                    }
                    RSET(fbase, rA, result);
                    DISPATCH();
                }

                // Struct constructor
                if (callee.as_pointer()->kind() == RefCounted::Kind::Struct) {
                    auto* sdef = callee.as<StructDef>();
                    int n_fields = static_cast<int>(sdef->fields.size());
                    if (n_args != n_fields)
                        throw ArityError("'" + sdef->name + "' struct expects " +
                            std::to_string(n_fields) + " alan, " +
                            std::to_string(n_args) + " given");
                    Value sbuf[16]; Value* args = sbuf;
                    std::vector<Value> heap_args;
                    if (n_args > 16) { heap_args.resize(n_args); args = heap_args.data(); }
                    for (int i = 0; i < n_args; i++) args[i] = RGET(fbase, rB + i);
                    RSET_OWN(fbase, rA, StructInstance::make(callee, args, n_args));
                    DISPATCH();
                }

                // NativeFn on IC miss (first IC block only handles IC hit)
                if (callee.as_pointer()->kind() == RefCounted::Kind::NativeFn) {
                    Value sbuf[16]; Value* args = sbuf;
                    std::vector<Value> heap_args;
                    if (n_args > 16) { heap_args.resize(n_args); args = heap_args.data(); }
                    for (int i = 0; i < n_args; i++) args[i] = RGET(fbase, rB + i);
                    Value result;
                    try {
                        result = callee.as<NativeFn>()->call(args, n_args);
                    } catch (const ValueError& e) {
                        throw PolluxRaise(PolluxException::make("ValueError", e.what()));
                    } catch (const TypeError& e) {
                        throw PolluxRaise(PolluxException::make("TypeError", e.what()));
                    } catch (const ArityError& e) {
                        throw PolluxRaise(PolluxException::make("ArityError", e.what()));
                    } catch (const AttributeError& e) {
                        throw PolluxRaise(PolluxException::make("AttributeError", e.what()));
                    } catch (const KeyError& e) {
                        throw PolluxRaise(PolluxException::make("KeyError", e.what()));
                    } catch (const PolluxError& e) {
                        throw PolluxRaise(PolluxException::make("Error", e.what()));
                    }
                    RSET(fbase, rA, result);
                    DISPATCH();
                }

// Pollux fn/closure — Monomorphic Inline Cache
                // IC hit: pointer aynı → kind() çağrısı yok
                CodeObject* callee_co = nullptr;
                Closure*    callee_cl = nullptr;
                {
                    RefCounted* raw = callee.as_pointer();
                    std::size_t ci  = static_cast<std::size_t>(frame.ip - 1);

                    if (__builtin_expect(ci < co->call_ic_.size() &&
                                        co->call_ic_[ci] == raw, 1)) {
                        // IC HIT — kind() çağrısı yok, direkt cached pointer
                        callee_co = co->call_ico_[ci];
                        callee_cl = static_cast<Closure*>(co->call_icl_[ci]);
                    } else {
                        // IC MISS — tam dispatch
auto k = raw->kind();
                        if (k == RefCounted::Kind::Function) {
                            callee_co = callee.as<CodeObject>();
                            callee_cl = nullptr;
                        } else if (k == RefCounted::Kind::Closure) {
                            callee_cl = callee.as<Closure>();
                            callee_co = callee_cl->code();
                        } else throw TypeError(std::string("'") + callee.type_name() + "' is not callable");

                        // Cache yaz: resize ALL vectors to ci+1 if any is too small
                        if (ci >= co->call_ic_.size() ||
                            ci >= co->call_ic_nparams_.size()) {
                            std::size_t new_sz = ci + 1;
                            if (new_sz > co->call_ic_.size())         co->call_ic_.resize(new_sz, nullptr);
                            if (new_sz > co->call_ico_.size())        co->call_ico_.resize(new_sz, nullptr);
                            if (new_sz > co->call_icl_.size())        co->call_icl_.resize(new_sz, nullptr);
                            if (new_sz > co->call_ic_nparams_.size()) co->call_ic_nparams_.resize(new_sz, 0);
                            if (new_sz > co->call_ic_nregs_.size())   co->call_ic_nregs_.resize(new_sz, 256);
                        }
                        co->call_ic_[ci]        = raw;
                        co->call_ico_[ci]       = callee_co;
                        co->call_icl_[ci]       = static_cast<void*>(callee_cl);
                        co->call_ic_nparams_[ci]= static_cast<int16_t>(callee_co->params.size());
                        co->call_ic_nregs_[ci]  = static_cast<int16_t>(callee_co->n_regs > 0 ? callee_co->n_regs : 256);
                    }
                }

                int n_params = static_cast<int>(callee_co->params.size());

                // Struct method convention: LOAD_ATTR obj, "method" → method register
                // obj register = method_reg - 1  (rA - 1 from caller perspective)
                // Compiler MethodCallExpr: method = alloc_temp() → method = obj + 1
                // arg_base = method + 1 = rA + 1 = rB (genellikle)
                // self inject: n_params = n_args + 1 → ilk param "self" olarak obj'yi al
                int effective_n_args = n_args;
                int self_reg = -1;
                if (n_params == n_args + 1 &&
                    !callee_co->params.empty() &&
                    (callee_co->params[0] == "self" || callee_co->params[0] == "this")) {
                    // Self inject: callee_reg - 1 = obj register
                    // Guard: rA must be > 0 to avoid underflow
                    if (static_cast<int>(rA) > 0) {
                        self_reg = static_cast<int>(rA) - 1;
                        effective_n_args = n_params;
                    }
                    // If rA=0 (unusual), fall through to arity error
                }

                if (effective_n_args != n_params)
                    throw ArityError("'" + callee_co->name + "' expects " +
                        std::to_string(n_params) + " argument(s), got " +
                        std::to_string(n_args) + " given");

                // Yeni frame için register alanı aç
                int new_rb = static_cast<int>(regs_size());
                int new_nr = callee_co->n_regs > 0 ? callee_co->n_regs : 256;
                regs_resize(new_rb + new_nr);

                // Argümanları yeni frame'e kopyala
                if (self_reg >= 0) {
                    // r0 = self (obj), r1..rN = user args
                    RSET(new_rb, 0, RGET(fbase, self_reg));
                    for (int i = 0; i < n_args; i++)
                        RSET(new_rb, i + 1, RGET(fbase, rB + i));
                } else {
                    for (int i = 0; i < n_args; i++)
                        RSET(new_rb, i, RGET(fbase, rB + i));
                }

                {
                    current_line_ = (frame.ip>0&&static_cast<std::size_t>(frame.ip-1)<rln.size())?rln[static_cast<std::size_t>(frame.ip-1)]:0;
                current_fn_   = frame.fn_name;
                if (recursion_limit_ > 0 && call_stack_.size() >= recursion_limit_)
                        throw PolluxRaise(PolluxException::make("RecursionError",
                            "max recursion depth exceeded (" + std::to_string(recursion_limit_) + ")"));
                    CallFrame new_frame(callee_co, callee_cl, 0, 0, callee_co->name);
                    new_frame.reg_base = new_rb;
                    new_frame.stack_base = static_cast<int>(rA);
                    call_stack_.push_back(std::move(new_frame));
                }
                goto next_frame_r;
            }

            // ── Dönüş ─────────────────────────────────────────────────────────
            L_RETURN: case ROp::RETURN: {
                current_line_ = line; current_fn_ = frame.fn_name;
                Value ret = RGET(fbase, rA);
                // Retain before cleanup so cleanup_frame doesn't free the return value
                if (ret.is_pointer()) ret.as_pointer()->retain();
                int cur_rb = frame.reg_base;
                int cur_nr = co->n_regs > 0 ? co->n_regs : 256;
                int ret_reg_in_caller = frame.stack_base;
                // OPT-1: snapshot module registers BEFORE cleanup (get_global compat)
                if (call_stack_.size() - 1 == target_depth) {
                    reg_snapshot_.clear();
                    for (const auto& [nm, sl] : co->slot_map)
                        if ((cur_rb + sl) >= 0 && (cur_rb + sl) < regs_size())
                            reg_snapshot_[nm] = regs_pool_[cur_rb + sl];
                }
                call_stack_.pop_back();
                cleanup_frame(cur_rb, cur_nr, co->has_pointer_regs);
                if (call_stack_.size() == target_depth) {
                    // retain() was added before cleanup; caller owns it.
                    // exec() will balance it. exec_retain() caller must release.
                    return ret;
                }
                // RSET retains; release our extra retain
                RSET(call_stack_.back().reg_base, ret_reg_in_caller, ret);
                if (ret.is_pointer()) ret.as_pointer()->release();
                goto next_frame_r;
            }
            L_RETURN_NULL: case ROp::RETURN_NULL: {
                current_line_ = line; current_fn_ = frame.fn_name;
                int cur_rb = frame.reg_base;
                int cur_nr = co->n_regs > 0 ? co->n_regs : 256;
                int ret_reg_in_caller = frame.stack_base;
                // OPT-1: snapshot module registers BEFORE cleanup
                if (call_stack_.size() - 1 == target_depth) {
                    reg_snapshot_.clear();
                    for (const auto& [nm, sl] : co->slot_map)
                        if ((cur_rb + sl) >= 0 && (cur_rb + sl) < regs_size())
                            reg_snapshot_[nm] = regs_pool_[cur_rb + sl];
                }
                call_stack_.pop_back();
                cleanup_frame(cur_rb, cur_nr, co->has_pointer_regs);
                if (call_stack_.size() == target_depth) return Value::make_null();
                RSET(call_stack_.back().reg_base, ret_reg_in_caller, Value::make_null());
                goto next_frame_r;
            }

            // ── Tail call optimizasyonu ───────────────────────────────────────
            // TAIL_CALL rA, rB, rC:
            //   rA = callee, rB = arg_base, rC = n_args
            //
            // Strateji:
            //   1. Callee ve argümanları geçici diziye kopyala (çakışmayı önle)
            //   2. NativeFn → direkt çağır, RETURN gibi davran
            //   3. CodeObject/Closure → mevcut frame'i güncelle, ip=0 yap
            //      Yeni frame PUSH EDİLMEZ — call stack sabit kalır
            L_TAIL_CALL: case ROp::TAIL_CALL: {
                // rA=callee, rB=arg_base, rC=n_args
                // Check tail-call iteration limit (prevents infinite mutual recursion)
                {
                    std::size_t cur = ++tail_call_iter_;
                    if (__builtin_expect(cur >= tail_call_iter_limit_, 0)) {
                        tail_call_iter_ = 0;
                        throw PolluxRaise(PolluxException::make("RecursionError",
                            "tail-call limit exceeded (" + std::to_string(tail_call_iter_limit_) + ")"));
                    }
                }
                Value callee = RGET(fbase, rA);
                int   n_args = static_cast<int>(rC);

                // Argümanları geçici diziye kopyala (çakışmayı önle)
                Value arg_buf[256];
                for (int i = 0; i < n_args; i++)
                    arg_buf[i] = RGET(fbase, rB + i);

                if (!callee.is_pointer())
                    throw TypeError(std::string("'") + callee.type_name() + "' is not callable");

                // NativeFn — direkt çağır, RETURN gibi davran
                if (callee.as_pointer()->kind() == RefCounted::Kind::NativeFn) {
                    Value result;
                    try {
                        result = callee.as<NativeFn>()->call(arg_buf, n_args);
                    } catch (const ValueError& e) {
                        throw PolluxRaise(PolluxException::make("ValueError", e.what()));
                    } catch (const TypeError& e) {
                        throw PolluxRaise(PolluxException::make("TypeError", e.what()));
                    } catch (const ArityError& e) {
                        throw PolluxRaise(PolluxException::make("ArityError", e.what()));
                    } catch (const AttributeError& e) {
                        throw PolluxRaise(PolluxException::make("AttributeError", e.what()));
                    } catch (const KeyError& e) {
                        throw PolluxRaise(PolluxException::make("KeyError", e.what()));
                    } catch (const PolluxError& e) {
                        throw PolluxRaise(PolluxException::make("Error", e.what()));
                    }
                    int cur_rb  = frame.reg_base;
                    int cur_nr  = co->n_regs > 0 ? co->n_regs : 256;
                    int ret_reg = frame.stack_base;
                    if (call_stack_.size() - 1 == target_depth) {
                        reg_snapshot_.clear();
                        for (const auto& [nm, sl] : co->slot_map)
                            if ((cur_rb + sl) >= 0 && (cur_rb + sl) < regs_size())
                                reg_snapshot_[nm] = regs_pool_[cur_rb + sl];
                    }
                    call_stack_.pop_back();
                    cleanup_frame(cur_rb, cur_nr, co->has_pointer_regs);
                    if (call_stack_.size() == target_depth) return result;
                    RSET(call_stack_.back().reg_base, ret_reg, result);
                    goto next_frame_r;
                }

                // Struct constructor
                if (callee.as_pointer()->kind() == RefCounted::Kind::Struct) {
                    auto* sdef = callee.as<StructDef>();
                    if (n_args != static_cast<int>(sdef->fields.size()))
                        throw ArityError("'" + sdef->name + "' struct argument count mismatch");
                    Value result = StructInstance::make(callee, arg_buf, n_args);
                    int cur_rb  = frame.reg_base;
                    int cur_nr  = co->n_regs > 0 ? co->n_regs : 256;
                    int ret_reg = frame.stack_base;
                    if (call_stack_.size() - 1 == target_depth) {
                        reg_snapshot_.clear();
                        for (const auto& [nm, sl] : co->slot_map)
                            if ((cur_rb + sl) >= 0 && (cur_rb + sl) < regs_size())
                                reg_snapshot_[nm] = regs_pool_[cur_rb + sl];
                    }
                    call_stack_.pop_back();
                    cleanup_frame(cur_rb, cur_nr, co->has_pointer_regs);
                    if (call_stack_.size() == target_depth) return result;
                    RSET(call_stack_.back().reg_base, ret_reg, result);
                    goto next_frame_r;
                }

                // Pollux CodeObject / Closure
                {
                    CodeObject* callee_co = nullptr;
                    Closure*    callee_cl = nullptr;
                    if (callee.as_pointer()->kind() == RefCounted::Kind::Function)
                        callee_co = callee.as<CodeObject>();
                    else if (callee.as_pointer()->kind() == RefCounted::Kind::Closure) {
                        callee_cl = callee.as<Closure>();
                        callee_co = callee_cl->code();
                    } else throw TypeError(std::string("'") + callee.type_name() + "' is not callable");

                    int n_params      = static_cast<int>(callee_co->params.size());
                    int callee_n_regs = callee_co->n_regs > 0 ? callee_co->n_regs : 256;
                    int cur_n_regs    = co->n_regs > 0 ? co->n_regs : 256;

                    // Self inject (struct method) — plain tail call değil
                    bool needs_self = (n_params == n_args + 1 &&
                                       !callee_co->params.empty() &&
                                       (callee_co->params[0] == "self" || callee_co->params[0] == "this"));

                    if (!needs_self && n_args != n_params)
                        throw ArityError("'" + callee_co->name + "' " +
                            std::to_string(n_params) + " argument(s), got " +
                            std::to_string(n_args) + " given");

                    if (!needs_self && callee_n_regs <= cur_n_regs) {
                        // ── Tam TCO: mevcut frame'i yeniden kullan ───────────
                        // Register alanı yeterli, yeni frame push yok.
                        frame.code    = callee_co;
                        frame.closure = callee_cl;
                        frame.ip      = 0;
                        frame.fn_name = callee_co->name;
                        // Pointer içeren register'ları temizle.
                        // ÖNEMLİ: `rA` (callee'nin okunduğu register) bu
                        // süpürmeden HARİÇ TUTULMALI. `callee`/`callee_cl`
                        // zaten rA'dan ham (retain edilmemiş) bir kopya aldı;
                        // eğer rA burada bir "eski, artık gereksiz register"
                        // sanılıp release edilirse ve rA bir ÇAĞIRAN-SCOPE
                        // DEĞİŞKENİ ise (ör. `ret c1()` — rA, c1'in kendi
                        // LET-bound register'ı), bu değişkenin ASIL sahip
                        // olduğu closure (tam da şu an çağrılmakta olan
                        // closure'ın kendisi) erkenden release edilir —
                        // use-after-free. (Bulundu: kök neden #6, bkz.
                        // BUG_REPORT.md — SELF_TAIL_CALL'daki [rB,rB+n_args)
                        // hariç tutma fix'iyle AYNI aile.)
                        for (int i = n_params; i < callee_n_regs; i++) {
                            if (i == static_cast<int>(rA)) continue;
                            Value rv = RGET(fbase, i);
                            if (__builtin_expect(rv.is_pointer(), 0))
                                regs_pool_[fbase + i].set_prim(Value::make_null());
                        }
                        // Argümanları yerleştir
                        for (int i = 0; i < n_args; i++)
                            RSET(fbase, i, arg_buf[i]);
                        goto next_frame_r;
                    } else {
                        // ── Yeni alan gerekiyor (veya struct method) ─────────
                        // Eski frame'i pop et → yeni frame push et
                        // Stack depth değişmiyor (net +0)
                        //
                        // ÖNEMLİ SIRALAMA: eski frame'in temizliği (cleanup_frame),
                        // yeni frame için regs_top_ büyütülmeden ÖNCE yapılmalı.
                        // Aksi halde cleanup_frame'in örtük üst sınırı (regs_size())
                        // zaten büyütülmüş top'u görür ve [fbase, ...) süpürmesi
                        // YENİ frame'in alanının içine taşar — bu da çağıranın
                        // (ör. run()'un) hâlâ geçerli olan pointer-tutan local'lerini
                        // (ör. bir closure değişkenini) yanlışlıkla release eder.
                        // (Bulundu: fuzzing + retain/release izleme + kök neden #6,
                        // bkz. BUG_REPORT.md — "iki closure instance'ı + sarmalayıcı
                        // fonksiyon" flaky çökmesi.)
                        int old_ret = frame.stack_base;
                        call_stack_.pop_back();
                        cleanup_frame(fbase, cur_n_regs, co->has_pointer_regs);
                        int new_rb = static_cast<int>(regs_size());
                        regs_resize(new_rb + callee_n_regs);
                        for (int i = 0; i < n_args; i++)
                            RSET(new_rb, i, arg_buf[i]);
                        CallFrame nf(callee_co, callee_cl, 0, 0, callee_co->name);
                        nf.reg_base   = new_rb;
                        nf.stack_base = old_ret;
                        call_stack_.push_back(std::move(nf));
                        goto next_frame_r;
                    }
                }
            }

            // ── Self-recursive tail call ─────────────────────────────────────
            // SELF_TAIL_CALL rA(unused), rB=arg_base, rC=n_args
            // Mevcut frame'i sıfırla: args → r0..n_params-1, ip=0
            // LOAD_GLOBAL ve type dispatch yok — en hızlı recursive loop
            L_SELF_TAIL_CALL: case ROp::SELF_TAIL_CALL: {
                int n_args = static_cast<int>(rC);
                int n_params = static_cast<int>(co->params.size());

                if (n_args != n_params)
                    throw ArityError("'" + std::string(frame.fn_name) + "' " +
                        std::to_string(n_params) + " argument(s), got " +
                        std::to_string(n_args) + " given");

                // Argümanları geçici diziye kopyala (r0'ı overwrite etmeden önce)
                Value arg_buf[256];
                for (int i = 0; i < n_args; i++)
                    arg_buf[i] = RGET(fbase, rB + i);

                // Pointer içeren register'ları temizle (RC leak önlemi)
                // Primitive (int/float/bool) değerler için release gerekmez
                //
                // ÖNEMLİ: [rB, rB+n_args) aralığı (argüman register'ları) BU
                // SÜPÜRMEDEN HARİÇ TUTULMALI. arg_buf yukarıda bu register'ların
                // değerlerini retain YAPMADAN (raw/borrowed) kopyaladı — eğer bu
                // döngü o register'lardan birinde pointer bulup release ederse
                // (ör. acc, int48 sınırını aşıp BoxedInt'e kutulanmışsa), arg_buf
                // artık dangling bir pointer tutar ve az sonra parametreye
                // yazılıp kullanılınca use-after-free/segfault oluşur.
                // (Bulundu: fuzzing + gdb, bkz. BUG_REPORT.md — SELF_TAIL_CALL UAF)
                int cur_nr = co->n_regs > 0 ? co->n_regs : 256;
                int arg_lo = static_cast<int>(rB);
                int arg_hi = arg_lo + n_args;  // [arg_lo, arg_hi) hariç tutulur
                for (int i = n_params; i < cur_nr; i++) {
                    if (i >= arg_lo && i < arg_hi) continue;  // argüman register'ı — dokunma
                    Value rv = RGET(fbase, i);
                    if (__builtin_expect(rv.is_pointer(), 0))
                        regs_pool_[fbase + i].set_prim(Value::make_null());
                }

                // Argümanları r0..n_params-1'e yaz (RSET kendi retain'ini yapar)
                for (int i = 0; i < n_args; i++)
                    RSET(fbase, i, arg_buf[i]);

                // Artık gereksiz kalan eski argüman register'larını temizle.
                // Bu noktada arg_buf'taki değerler RSET ile parametrelere retain
                // edilerek aktarıldı, dolayısıyla eski temp register'ları
                // release etmek artık GÜVENLİ (use-after-free riski yok) —
                // orijinal "RC leak önlemi" niyetini burada tamamlıyoruz.
                for (int i = arg_lo; i < arg_hi; i++) {
                    Value rv = RGET(fbase, i);
                    if (__builtin_expect(rv.is_pointer(), 0))
                        regs_pool_[fbase + i].set_prim(Value::make_null());
                }

                // Iteration limit: VM-level counter (not frame-local)
                if (__builtin_expect(++tail_call_iter_ >= tail_call_iter_limit_, 0)) {
                    tail_call_iter_ = 0;
                    throw PolluxRaise(PolluxException::make("RecursionError",
                        "tail-call limit exceeded (" + std::to_string(tail_call_iter_limit_) + ")"));
                }

                // ip=0: outer while'a dön, frame+co yenile
                frame.ip = 0;
                goto next_frame_r;  // outer while re-evaluates frame, co, fbase, rins
            }

            // ── Koleksiyonlar ─────────────────────────────────────────────────
            L_BUILD_LIST: case ROp::BUILD_LIST: {
                // rA = dest
                if (__builtin_expect(++alloc_count_ >= kGcInterval, 0)) { alloc_count_ = 0; refcounted_collect_cycles(); }
                // rA = dest, rB = base, rC = count
                auto* lst = new PolluxList(static_cast<std::size_t>(rC));
                for (int i = 0; i < static_cast<int>(rC); i++)
                    lst->push_back(RGET(fbase, rB + i));
                RSET_OWN(fbase, rA, Value::make_pointer(lst));
                DISPATCH();
            }
            L_BUILD_MAP: case ROp::BUILD_MAP: {
                if (__builtin_expect(++alloc_count_ >= kGcInterval, 0)) { alloc_count_ = 0; refcounted_collect_cycles(); }

                // rB = base (pairs: key, val, key, val...), rC = n_pairs
                auto* map = new PolluxMap(static_cast<std::size_t>(rC));
                for (int i = 0; i < static_cast<int>(rC); i++) {
                    Value k = RGET(fbase, rB + i*2);
                    Value v = RGET(fbase, rB + i*2 + 1);
                    map->set(k, v);
                }
                RSET(fbase, rA, Value::make_pointer(map));
                DISPATCH();
            }

            // ── İndeksleme ────────────────────────────────────────────────────
            L_LOAD_INDEX: case ROp::LOAD_INDEX: {
                Value obj = RGET(fbase, rB), key = RGET(fbase, rC);
                if (!obj.is_pointer())
                    throw TypeError(std::string("'") + obj.type_name() + "' is not subscriptable");
                if (obj.as_pointer()->kind() == RefCounted::Kind::String) {
                    // s[i] → tek karakter string
                    if (!key.is_int() && !key.is_any_int()) throw TypeError("string index must be an integer");
                    const std::string& s = obj.as<PolluxString>()->str();
                    int64_t i = key.to_int64(), sz = static_cast<int64_t>(s.size());
                    if (i < 0) i += sz;
                    if (i < 0 || i >= sz) throw ValueError("string index out of range");
                    RSET(fbase, rA, PolluxString::make(std::string(1, s[static_cast<std::size_t>(i)])));
                } else if (obj.as_pointer()->kind() == RefCounted::Kind::List) {
                    auto* lst = obj.as<PolluxList>();
                    if (!key.is_int() && !key.is_any_int()) throw TypeError("list index must be an integer");
                    int64_t i = key.to_int64(), sz = static_cast<int64_t>(lst->size());
                    if (i < 0) i += sz;
                    if (i < 0 || i >= sz) throw ValueError("list index out of range");
                    RSET(fbase, rA, lst->get(static_cast<std::size_t>(i)));
                } else if (obj.as_pointer()->kind() == RefCounted::Kind::Map) {
                    auto* map = obj.as<PolluxMap>();
                    if (!map->has(key))
                        throw KeyError(std::string("'") + PolluxMap::key_str(key) + "'");
                    RSET(fbase, rA, map->get(key));
                } else throw TypeError(std::string("'") + obj.type_name() + "' is not subscriptable");
                DISPATCH();
            }
            L_STORE_INDEX: case ROp::STORE_INDEX: {
                // rA[rB] = rC
                Value obj = RGET(fbase, rA), key = RGET(fbase, rB), val = RGET(fbase, rC);
                if (!obj.is_pointer())
                    throw TypeError(std::string("'") + obj.type_name() + "' does not support index assignment");
                if (obj.as_pointer()->kind() == RefCounted::Kind::List) {
                    auto* lst = obj.as<PolluxList>();
                    int64_t i = key.to_int64(), sz = static_cast<int64_t>(lst->size());
                    if (i < 0) i += sz;
                    if (i < 0 || i >= sz) throw ValueError("list assignment index out of range");
                    lst->set(static_cast<std::size_t>(i), val);
                } else if (obj.as_pointer()->kind() == RefCounted::Kind::Map) {
                    obj.as<PolluxMap>()->set(key, val);
                } else throw TypeError(std::string("'") + obj.type_name() + "' does not support index assignment");
                DISPATCH();
            }

            // ── Alan erişimi ──────────────────────────────────────────────────
            L_LOAD_ATTR: case ROp::LOAD_ATTR: {
                // ABC: rA=dest, rB=obj, rC=attr_pool_idx
                // rC her zaman attr_pool_idx — rC=0 ise attr_idx=0.
                // ABx fallback sadece rB=0 ve rC=0 olduğunda: Bx=attr_idx.
                int attr_idx;
                int obj_reg;
                // Always use ABC encoding: rB=obj_reg, rC=attr_pool_idx
                // Legacy ABx path (rB=0 && rC=0 with Bx>0) kept for test_rvm.cpp compat
                if (rB == 0 && rC == 0 && rins_Bx(ins) > 0) {
                    // ABx: backward compat (hand-written bytecode only)
                    attr_idx = static_cast<int>(rins_Bx(ins));
                    obj_reg  = 0;
                } else {
                    attr_idx = static_cast<int>(rC);
                    obj_reg  = static_cast<int>(rB);
                }
                const std::string& attr = co->string_pool[static_cast<std::size_t>(attr_idx)];
                Value obj = RGET(fbase, obj_reg);
                if (!obj.is_pointer())
                    throw AttributeError(std::string("'") + obj.type_name() + "' object has no attributes");

                switch (obj.as_pointer()->kind()) {
                case RefCounted::Kind::Module: {
                    Value sym = obj.as<PolluxModule>()->get_export(attr);
                    if (sym.is_null()) throw AttributeError("'" + attr + "' not found in module");
                    RSET(fbase, rA, sym);
                    break;
                }
                case RefCounted::Kind::Exception: {
                    auto* exc = obj.as<PolluxException>();
                    if (attr == "type" || attr == "exc_type")
                        RSET(fbase, rA, PolluxString::make(exc->exc_type));
                    else if (attr == "message" || attr == "msg")
                        RSET(fbase, rA, PolluxString::make(exc->message));
                    else if (attr == "traceback") {
                        auto* lst = new PolluxList();
                        for (const auto& frame : exc->traceback)
                            lst->push_back(PolluxString::make(frame));
                        RSET(fbase, rA, Value::make_pointer(lst));
                    }
                    else
                        throw AttributeError("exception has no attribute '" + attr + "'");
                    break;
                }
                case RefCounted::Kind::StructInstance: {
                    auto* inst = obj.as<StructInstance>();
                    int fidx = inst->def()->get_field_idx(attr);
                    if (fidx >= 0) { RSET(fbase, rA, inst->get_slot(fidx)); break; }
                    Value m = inst->def()->get_method(attr);
                    if (m.is_null()) {
                        // Lazy: globals["StructName.method"]
                        std::string gk = inst->def()->name + "." + attr;
                        Value gm = get_global_by_name(gk);
                        if (!gm.is_null()) {
                            m = gm;
                            inst->def()->add_method(attr, m);
                        }
                    }
                    if (m.is_null())
                        throw AttributeError("'" + inst->def()->name + "' object has no attribute '" + attr + "'");
                    RSET(fbase, rA, m);
                    break;
                }
                // ── Native koleksiyon metotları ──────────────────────────────
                // Method call için bound NativeFn: obj capture edilir, CALL ile obj+args gelir
                // rcompiler: CALL(method, [self, arg0, arg1...], n+1)
                case RefCounted::Kind::String: {
                    Value nfn = Value::make_null();
                    if (attr == "len")
                        nfn = NativeFn::make_bound("len", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            return Value::make_int((int64_t)obj_cap.as<PolluxString>()->str().size());}, obj);
                    else if (attr == "upper")
                        nfn = NativeFn::make_bound("upper", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            std::string s=obj_cap.as<PolluxString>()->str();
                            for(auto& c:s) c=(char)toupper(c);
                            return PolluxString::make(s);}, obj);
                    else if (attr == "lower")
                        nfn = NativeFn::make_bound("lower", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            std::string s=obj_cap.as<PolluxString>()->str();
                            for(auto& c:s) c=(char)tolower(c);
                            return PolluxString::make(s);}, obj);
                    else if (attr == "trim" || attr == "strip")
                        nfn = NativeFn::make_bound("trim", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            std::string s=obj_cap.as<PolluxString>()->str();
                            size_t a=s.find_first_not_of(" \t\n\r"),b=s.find_last_not_of(" \t\n\r");
                            return PolluxString::make(a==std::string::npos?"":s.substr(a,b-a+1));}, obj);
                    else if (attr == "lstrip")
                        nfn = NativeFn::make_bound("lstrip", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            std::string s=obj_cap.as<PolluxString>()->str();
                            size_t a=s.find_first_not_of(" \t\n\r");
                            return PolluxString::make(a==std::string::npos?"":s.substr(a));}, obj);
                    else if (attr == "rstrip")
                        nfn = NativeFn::make_bound("rstrip", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            std::string s=obj_cap.as<PolluxString>()->str();
                            size_t b=s.find_last_not_of(" \t\n\r");
                            return PolluxString::make(b==std::string::npos?"":s.substr(0,b+1));}, obj);
                    else if (attr == "split")
                        nfn = NativeFn::make_bound("split", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            std::string s=obj_cap.as<PolluxString>()->str();
                            std::string sep=n>=1&&args[0].is_pointer()&&args[0].as_pointer()->kind()==RefCounted::Kind::String?args[0].as<PolluxString>()->str():" ";
                            auto* lst=new PolluxList(4);
                            if (sep.empty()) {
                                // split("") → list of characters
                                for (char c : s) lst->push_back(PolluxString::make(std::string(1,c)));
                            } else {
                                size_t p=0,q;
                                while((q=s.find(sep,p))!=std::string::npos){lst->push_back(PolluxString::make(s.substr(p,q-p)));p=q+sep.size();}
                                lst->push_back(PolluxString::make(s.substr(p)));
                            }
                            return Value::make_pointer(lst);}, obj);
                    else if (attr == "contains")
                        nfn = NativeFn::make_bound("contains", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1||!args[0].is_pointer()) return Value::make_bool(false);
                            return Value::make_bool(obj_cap.as<PolluxString>()->str().find(args[0].as<PolluxString>()->str())!=std::string::npos);}, obj);
                    else if (attr == "startswith")
                        nfn = NativeFn::make_bound("startswith", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1) return Value::make_bool(false);
                            const std::string& s=obj_cap.as<PolluxString>()->str();
                            const std::string& p=args[0].as<PolluxString>()->str();
                            return Value::make_bool(s.size()>=p.size()&&s.substr(0,p.size())==p);}, obj);
                    else if (attr == "endswith")
                        nfn = NativeFn::make_bound("endswith", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1) return Value::make_bool(false);
                            const std::string& s=obj_cap.as<PolluxString>()->str();
                            const std::string& p=args[0].as<PolluxString>()->str();
                            return Value::make_bool(s.size()>=p.size()&&s.substr(s.size()-p.size())==p);}, obj);
                    else if (attr == "replace")
                        nfn = NativeFn::make_bound("replace", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<2) throw ArityError("str.replace expects 2 arguments");
                            std::string s=obj_cap.as<PolluxString>()->str();
                            std::string from=args[0].as<PolluxString>()->str();
                            std::string to=args[1].as<PolluxString>()->str();
                            size_t p=0;
                            while((p=s.find(from,p))!=std::string::npos){s.replace(p,from.size(),to);p+=to.size();}
                            return PolluxString::make(s);}, obj);
                    else if (attr == "index" || attr == "find")
                        if (attr == "find")
                            nfn = NativeFn::make_bound("find", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                                if(n<1) throw ArityError("str.find expects 1 argument");
                                const std::string& s=obj_cap.as<PolluxString>()->str();
                                const std::string& q=args[0].as<PolluxString>()->str();
                                size_t pos=s.find(q);
                                return Value::make_int(pos==std::string::npos?-1:(int64_t)pos);}, obj);
                        else
                            nfn = NativeFn::make_bound("index", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                                if(n<1) throw ArityError("str.index expects 1 argument");
                                const std::string& s=obj_cap.as<PolluxString>()->str();
                                const std::string& q=args[0].as<PolluxString>()->str();
                                size_t pos=s.find(q);
                                if(pos==std::string::npos) throw ValueError("str.index: substring not found");
                                return Value::make_int((int64_t)pos);}, obj);
                    else if (attr == "count")
                        nfn = NativeFn::make_bound("count", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1) throw ArityError("str.count expects 1 argument");
                            const std::string& s=obj_cap.as<PolluxString>()->str();
                            const std::string& q=args[0].as<PolluxString>()->str();
                            int64_t cnt=0; size_t p=0;
                            while((p=s.find(q,p))!=std::string::npos){cnt++;p+=q.size();}
                            return Value::make_int(cnt);}, obj);
                    else if (attr == "isdigit")
                        nfn = NativeFn::make_bound("isdigit", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            const std::string& s=obj_cap.as<PolluxString>()->str();
                            if(s.empty()) return Value::make_bool(false);
                            for(char c:s) if(!isdigit(c)) return Value::make_bool(false);
                            return Value::make_bool(true);}, obj);
                    else if (attr == "isalpha")
                        nfn = NativeFn::make_bound("isalpha", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            const std::string& s=obj_cap.as<PolluxString>()->str();
                            if(s.empty()) return Value::make_bool(false);
                            for(char c:s) if(!isalpha(c)) return Value::make_bool(false);
                            return Value::make_bool(true);}, obj);
                    else if (attr == "isspace")
                        nfn = NativeFn::make_bound("isspace", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            const std::string& s=obj_cap.as<PolluxString>()->str();
                            if(s.empty()) return Value::make_bool(false);
                            for(char c:s) if(!isspace(c)) return Value::make_bool(false);
                            return Value::make_bool(true);}, obj);
                    else if (attr == "repeat")
                        nfn = NativeFn::make_bound("repeat", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1) throw ArityError("str.repeat expects 1 argument");
                            int64_t times=args[0].to_int64();
                            if(times<=0) return PolluxString::make("");
                            std::string s=obj_cap.as<PolluxString>()->str(),res;
                            res.reserve(s.size()*times);
                            for(int64_t i=0;i<times;i++) res+=s;
                            return PolluxString::make(res);}, obj);
                    else if (attr == "join")
                        nfn = NativeFn::make_bound("join", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            // "sep".join(list) — Python semantics
                            if(n<1||!args[0].is_pointer()||
                               args[0].as_pointer()->kind()!=RefCounted::Kind::List)
                                throw TypeError("str.join: list argument expected");
                            const std::string& sep=obj_cap.as<PolluxString>()->str();
                            auto* lst=args[0].as<PolluxList>();
                            std::string res;
                            for(size_t i=0;i<lst->size();i++){
                                if(i>0) res+=sep;
                                Value v=lst->get(i);
                                if(v.is_pointer()&&v.as_pointer()->kind()==RefCounted::Kind::String)
                                    res+=v.as<PolluxString>()->str();
                                else
                                    res+=value_to_string(v);
                            }
                            return PolluxString::make(res);}, obj);
                    if (nfn.is_null()) throw AttributeError("'str' object has no attribute '" + attr + "'");
                    RSET_OWN(fbase, rA, nfn);
                    break;
                }
                case RefCounted::Kind::List: {
                    Value nfn = Value::make_null();
                    if (attr == "len")
                        nfn = NativeFn::make_bound("len", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            return Value::make_int((int64_t)obj_cap.as<PolluxList>()->size());}, obj);
                    else if (attr == "push" || attr == "append")
                        nfn = NativeFn::make_bound("push", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n>=1) obj_cap.as<PolluxList>()->push_back(args[0]);
                            return Value::make_null();}, obj);
                    else if (attr == "pop")
                        nfn = NativeFn::make_bound("pop", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            auto* l=obj_cap.as<PolluxList>();
                            if(l->size()==0) throw ValueError("pop from empty list");
                            if(n>=1){
                                int64_t idx=args[0].to_int64();
                                if(idx<0) idx+=(int64_t)l->size();
                                if(idx<0||(size_t)idx>=l->size()) throw ValueError("list.pop: index out of range");
                                Value v=l->get((size_t)idx);
                                for(size_t i=(size_t)idx;i+1<l->size();i++) l->set(i,l->get(i+1));
                                l->pop_back(); return v;
                            }
                            Value v=l->get(l->size()-1); l->pop_back(); return v;}, obj);
                    else if (attr == "contains")
                        nfn = NativeFn::make_bound("contains", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1) return Value::make_bool(false);
                            auto* l=obj_cap.as<PolluxList>();
                            for(size_t i=0;i<l->size();i++) if(l->get(i)==args[0]) return Value::make_bool(true);
                            return Value::make_bool(false);}, obj);
                    else if (attr == "join")
                        nfn = NativeFn::make_bound("join", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            std::string sep=n>=1&&args[0].is_pointer()?args[0].as<PolluxString>()->str():"";
                            auto* l=obj_cap.as<PolluxList>(); std::string res;
                            for(size_t i=0;i<l->size();i++){if(i>0)res+=sep;res+=value_to_string(l->get(i));}
                            return PolluxString::make(res);}, obj);
                    else if (attr == "find")
                        nfn = NativeFn::make_bound("find", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1) throw ArityError("list.find expects 1 argument");
                            auto* l=obj_cap.as<PolluxList>();
                            for(size_t i=0;i<l->size();i++) if(l->get(i)==args[0]) return Value::make_int((int64_t)i);
                            return Value::make_int(-1);}, obj);
                    else if (attr == "index")
                        nfn = NativeFn::make_bound("index", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1) throw ArityError("list.index expects 1 argument");
                            auto* l=obj_cap.as<PolluxList>();
                            for(size_t i=0;i<l->size();i++) if(l->get(i)==args[0]) return Value::make_int((int64_t)i);
                            throw ValueError("list.index: element not found");}, obj);
                    else if (attr == "count")
                        nfn = NativeFn::make_bound("count", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1) throw ArityError("list.count expects 1 argument");
                            auto* l=obj_cap.as<PolluxList>();
                            int64_t cnt=0;
                            for(size_t i=0;i<l->size();i++) if(l->get(i)==args[0]) cnt++;
                            return Value::make_int(cnt);}, obj);
                    else if (attr == "remove")
                        nfn = NativeFn::make_bound("remove", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1) throw ArityError("list.remove expects 1 argument");
                            auto* l=obj_cap.as<PolluxList>();
                            for(size_t i=0;i<l->size();i++){
                                if(l->get(i)==args[0]){
                                    for(size_t j=i;j+1<l->size();j++) l->set(j,l->get(j+1));
                                    l->pop_back(); return Value::make_null();
                                }
                            }
                            throw ValueError("list.remove: element not found");}, obj);
                    else if (attr == "insert")
                        nfn = NativeFn::make_bound("insert", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<2) throw ArityError("list.insert expects 2 arguments (index, value)");
                            auto* l=obj_cap.as<PolluxList>();
                            int64_t idx=args[0].to_int64();
                            if(idx<0) idx+=(int64_t)l->size();
                            if(idx<0) idx=0;
                            if((size_t)idx>=l->size()){l->push_back(args[1]);return Value::make_null();}
                            l->push_back(l->get(l->size()-1));
                            for(size_t i=l->size()-1;i>(size_t)idx;i--) l->set(i,l->get(i-1));
                            l->set((size_t)idx,args[1]);
                            return Value::make_null();}, obj);
                    else if (attr == "extend")
                        nfn = NativeFn::make_bound("extend", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1||!args[0].is_pointer()||args[0].as_pointer()->kind()!=RefCounted::Kind::List)
                                throw TypeError("list.extend: list argument expected");
                            auto* l=obj_cap.as<PolluxList>();
                            auto* other=args[0].as<PolluxList>();
                            for(size_t i=0;i<other->size();i++) l->push_back(other->get(i));
                            return Value::make_null();}, obj);
                    else if (attr == "clear")
                        nfn = NativeFn::make_bound("clear", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            auto* l=obj_cap.as<PolluxList>();
                            while(l->size()>0) l->pop_back();
                            return Value::make_null();}, obj);
                    else if (attr == "copy")
                        nfn = NativeFn::make_bound("copy", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            auto* src=obj_cap.as<PolluxList>();
                            auto* dst=new PolluxList((int)src->size());
                            for(size_t i=0;i<src->size();i++) dst->push_back(src->get(i));
                            return Value::make_pointer(dst);}, obj);
                    else if (attr == "reverse")
                        nfn = NativeFn::make_bound("reverse", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            auto* l=obj_cap.as<PolluxList>();
                            if (l->size() > 1) {
                                for(size_t i=0,j=l->size()-1;i<j;i++,j--){
                                    Value tmp=l->get(i); l->set(i,l->get(j)); l->set(j,tmp);
                                }
                            }
                            return Value::make_null();}, obj);
                    else if (attr == "sort")
                        nfn = NativeFn::make_bound("sort", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            auto* l=obj_cap.as<PolluxList>();
                            std::vector<Value> items;
                            items.reserve(l->size());
                            for(size_t i=0;i<l->size();i++) items.push_back(l->get(i));
                            bool rev=(n>=1&&args[0].is_bool()&&args[0].as_bool());
                            auto cmp=[](const Value& a,const Value& b)->bool{
                                // string comparison
                                if(a.is_pointer()&&b.is_pointer()&&
                                   a.as_pointer()->kind()==RefCounted::Kind::String&&
                                   b.as_pointer()->kind()==RefCounted::Kind::String)
                                    return a.as<PolluxString>()->str()<b.as<PolluxString>()->str();
                                return a.compare(b)<0;
                            };
                            std::sort(items.begin(),items.end(),cmp);
                            if(rev) std::reverse(items.begin(),items.end());
                            for(size_t i=0;i<items.size();i++) l->set(i,items[i]);
                            return Value::make_null();}, obj);
                    else if (attr == "slice")
                        nfn = NativeFn::make_bound("slice", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            auto* l=obj_cap.as<PolluxList>();
                            int64_t sz=(int64_t)l->size();
                            int64_t start=0,stop=sz;
                            if(n>=1){start=args[0].to_int64();if(start<0)start+=sz;start=std::max((int64_t)0,std::min(start,sz));}
                            if(n>=2){stop=args[1].to_int64();if(stop<0)stop+=sz;stop=std::max((int64_t)0,std::min(stop,sz));}
                            auto* dst=new PolluxList();
                            for(int64_t i=start;i<stop;i++) dst->push_back(l->get((size_t)i));
                            return Value::make_pointer(dst);}, obj);
                    if (nfn.is_null()) throw AttributeError("'list' object has no attribute '" + attr + "'");
                    RSET_OWN(fbase, rA, nfn);
                    break;
                }
                case RefCounted::Kind::Map: {
                    Value nfn = Value::make_null();
                    if (attr == "len")   nfn = NativeFn::make_bound("len", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                        return Value::make_int(static_cast<int64_t>(obj_cap.as<PolluxMap>()->size()));}, obj);
                    else if (attr == "has")
                        nfn = NativeFn::make_bound("has", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1) return Value::make_bool(false);
                            return Value::make_bool(!obj_cap.as<PolluxMap>()->get(args[0]).is_null());}, obj);
                    else if (attr == "get")
                        nfn = NativeFn::make_bound("get", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1) throw ArityError("map.get expects 1-2 arguments");
                            Value v=obj_cap.as<PolluxMap>()->get(args[0]);
                            if(v.is_null()&&n>=2) return args[1];
                            return v;}, obj);
                    else if (attr == "del" || attr == "remove")
                        nfn = NativeFn::make_bound("del", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1) throw ArityError("map.del expects 1 argument");
                            return Value::make_bool(obj_cap.as<PolluxMap>()->del(args[0]));}, obj);
                    else if (attr == "items")
                        nfn = NativeFn::make_bound("items", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            auto* result=new PolluxList();
                            for(auto& [k,vh]:obj_cap.as<PolluxMap>()->entries()){
                                auto* pair=new PolluxList();
                                pair->push_back(PolluxString::make(k));
                                pair->push_back(vh.get());
                                result->push_back(Value::make_pointer(pair));
                                pair->release();
                            }
                            return Value::make_pointer(result);}, obj);
                    else if (attr == "clear")
                        nfn = NativeFn::make_bound("clear", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            // Tüm key'leri sil
                            auto* m=obj_cap.as<PolluxMap>();
                            std::vector<std::string> ks;
                            for(auto& [k,vh]:m->entries()) ks.push_back(k);
                            for(auto& k:ks) m->del(PolluxString::make(k));
                            return Value::make_null();}, obj);
                    else if (attr == "keys")  nfn = NativeFn::make_bound("keys", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                        auto& e = obj_cap.as<PolluxMap>()->entries();
                        auto* lst = new PolluxList(e.size());
                        for (auto& kv : e) lst->push_back(PolluxString::make(kv.first));
                        return Value::make_pointer(lst);}, obj);
                    else if (attr == "values") nfn = NativeFn::make_bound("values", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                        auto& e = obj_cap.as<PolluxMap>()->entries();
                        auto* lst = new PolluxList(e.size());
                        for (auto& kv : e) lst->push_back(kv.second.get());
                        return Value::make_pointer(lst);}, obj);
                    else if (attr == "update")
                        nfn = NativeFn::make_bound("update", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1||!args[0].is_pointer()||args[0].as_pointer()->kind()!=RefCounted::Kind::Map)
                                throw TypeError("map.update: map expected");
                            auto* other=args[0].as<PolluxMap>();
                            for(auto& [k,vh]:other->entries())
                                obj_cap.as<PolluxMap>()->set_by_str(k, vh.get());
                            return Value::make_null();}, obj);
                    else if (attr == "pop")
                        nfn = NativeFn::make_bound("pop", [](Value _cap_, Value* args, int n)->Value{ Value obj_cap=_cap_;
                            if(n<1) throw ArityError("map.pop expects 1 argument");
                            Value v = obj_cap.as<PolluxMap>()->get(args[0]);
                            if(v.is_null() && n<2) throw ValueError("map.pop: key not found");
                            if(v.is_null()) return args[1];
                            obj_cap.as<PolluxMap>()->del(args[0]);
                            return v;}, obj);
                    else if (attr == "copy")
                        nfn = NativeFn::make_bound("copy", [](Value _cap_, Value*, int)->Value{ Value obj_cap=_cap_;
                            auto* m2=new PolluxMap();
                            for(auto& [k,vh]:obj_cap.as<PolluxMap>()->entries())
                                m2->set_by_str(k, vh.get());
                            return Value::make_pointer(m2);}, obj);
                    if (nfn.is_null()) throw AttributeError("'map' object has no attribute '" + attr + "'");
                    RSET_OWN(fbase, rA, nfn);
                    break;
                }
                default:
                    throw AttributeError(std::string("'") + obj.type_name() + "' object has no attribute '" + attr + "'");
                }
                DISPATCH();
            }
            L_STORE_ATTR: case ROp::STORE_ATTR: {
                // ABC encoding: rA=obj, rB=val, rC=attr_pool_idx
                // rC her zaman attr_pool_idx — rC=0 ise attr_idx=0 (Bx'e bakma!)
                // Not: LOAD_ATTR'dan farklı — rC=0 ambiguity'si yok çünkü
                // AssignStmt emitter her zaman ABC kullanıyor.
                int attr_idx = static_cast<int>(rC);
                const std::string& attr = co->string_pool[static_cast<std::size_t>(attr_idx)];
                Value obj = RGET(fbase, rA), val = RGET(fbase, rB);
                if (!obj.is_pointer() || obj.as_pointer()->kind() != RefCounted::Kind::StructInstance)
                    throw AttributeError("no writable attribute");
                auto* inst = obj.as<StructInstance>();
                int idx = inst->def()->get_field_idx(attr);
                if (idx < 0) throw AttributeError("'" + attr + "' attribute not found");
                inst->set_slot(idx, val);
                DISPATCH();
            }

            // ── Closure / Fonksiyon ───────────────────────────────────────────
            L_MAKE_FN: case ROp::MAKE_FN: {
                uint16_t Kx = rins_Bx(ins);
                RSET(fbase, rA, co->constants[Kx].get());
                DISPATCH();
            }
            L_MAKE_CLOSURE: case ROp::MAKE_CLOSURE: {
                if (__builtin_expect(++alloc_count_ >= kGcInterval, 0)) { alloc_count_ = 0; refcounted_collect_cycles(); }

                uint16_t Kx = rins_Bx(ins);
                Value code_val = co->constants[Kx].get();
                if (!code_val.is_pointer() ||
                    code_val.as_pointer()->kind() != RefCounted::Kind::Function)
                    throw TypeError("MAKE_CLOSURE: constant must be a CodeObject");
                auto* clos = new Closure(code_val);
                CodeObject* mco = code_val.as<CodeObject>();
                clos->upvalues.resize(mco->freevars.size());
                RSET_OWN(fbase, rA, Value::make_pointer(clos));
                DISPATCH();
            }

            // CAPTURE rA=closure, rB=src, rC=upvalue_idx
            // src, bir UpvalueCell register'ıdır (MAKE_CELL ile oluşturulmuş).
            // Closure'a hücrenin pointer'ını ver — değeri kopyalama.
            L_CAPTURE: case ROp::CAPTURE: {
                Value clos_val = RGET(fbase, rA);
                if (!clos_val.is_pointer() ||
                    clos_val.as_pointer()->kind() != RefCounted::Kind::Closure)
                    throw PolluxError("CAPTURE: not in a closure frame");
                auto* clos = clos_val.as<Closure>();
                if (static_cast<int>(rC) >= static_cast<int>(clos->upvalues.size()))
                    clos->upvalues.resize(static_cast<std::size_t>(rC) + 1);
                // rB: UpvalueCell pointer veya raw value
                clos->upvalues[static_cast<std::size_t>(rC)] = RGET(fbase, rB);
                DISPATCH();
            }

            // ── UpvalueCell opcode'ları ───────────────────────────────────────
            // MAKE_CELL rA, rB → rA = new UpvalueCell(regs[rB])
            L_MAKE_CELL: case ROp::MAKE_CELL: {
                if (__builtin_expect(++alloc_count_ >= kGcInterval, 0)) { alloc_count_ = 0; refcounted_collect_cycles(); }

                RSET_OWN(fbase, rA, UpvalueCell::make(RGET(fbase, rB)));
                DISPATCH();
            }

            // CELL_GET rA, rB → rA = regs[rB].cell.value
            L_CELL_GET: case ROp::CELL_GET: {
                Value cell = RGET(fbase, rB);
                if (!cell.is_pointer() ||
                    cell.as_pointer()->kind() != RefCounted::Kind::UpvalueCell)
                    throw PolluxError("CELL_GET: not an UpvalueCell");
                RSET(fbase, rA, cell.as<UpvalueCell>()->value.get());
                DISPATCH();
            }

            // CELL_SET rA, rB → regs[rA].cell.value = regs[rB]
            L_CELL_SET: case ROp::CELL_SET: {
                Value cell = RGET(fbase, rA);
                if (!cell.is_pointer() ||
                    cell.as_pointer()->kind() != RefCounted::Kind::UpvalueCell)
                    throw PolluxError("CELL_SET: not an UpvalueCell");
                cell.as<UpvalueCell>()->value = RGET(fbase, rB);
                DISPATCH();
            }

            // ── İterasyon ────────────────────────────────────────────────────
            L_MAKE_ITER: case ROp::MAKE_ITER: {
                Value obj = RGET(fbase, rB);
                if (!obj.is_pointer())
                    throw TypeError(std::string("'") + obj.type_name() + "' object is not iterable");
                if (obj.as_pointer()->kind() == RefCounted::Kind::List) {
                    RSET_OWN(fbase, rA, PolluxList::make_iterator(obj));
                } else if (obj.as_pointer()->kind() == RefCounted::Kind::Map) {
                    RSET_OWN(fbase, rA, PolluxMap::make_iterator(obj));
                } else if (obj.as_pointer()->kind() == RefCounted::Kind::RangeIter) {
                    RSET(fbase, rA, obj);  // retain (ref→2), iter_src release→ref→1
                } else {
                    throw TypeError(std::string("'") + obj.type_name() + "' object is not iterable");
                }
                DISPATCH();
            }
            L_MAKE_RANGE: case ROp::MAKE_RANGE: {
                uint8_t end_reg = rC & 0x7Fu;
                bool inclusive  = (rC & 0x80u) != 0;
                Value sv = RGET(fbase, rB);
                Value ev = RGET(fbase, end_reg);
                Value stv= RGET(fbase, end_reg + 1);
                int64_t s = sv.is_any_int() ? sv.to_int64() : (int64_t)sv.as_float();
                int64_t e = ev.is_any_int() ? ev.to_int64() : (int64_t)ev.as_float();
                int64_t st= stv.is_any_int()? stv.to_int64(): (int64_t)stv.as_float();
                if (st == 0) throw ValueError("range step cannot be zero");
                RSET_OWN(fbase, rA, RangeIter::make(s, e, st, inclusive));
                DISPATCH();
            }
            L_ITER_NEXT: case ROp::ITER_NEXT: {
                // ABC formatı: rA=iter, rB=var_reg, rC=exit_offset
                // Eğer iterasyon bitti → ip += rC (küçük ileri atlama)
                // Eğer devam → rB = next value
                Value iter = RGET(fbase, rA);
                if (!iter.is_pointer()) throw TypeError("ITER_NEXT: not an iterator");
                bool done = false;
                Value nxt;
                if (iter.as_pointer()->kind() == RefCounted::Kind::ListIter) {
                    done = !iter.as<PolluxList::Iterator>()->has_next();
                    if (!done) nxt = iter.as<PolluxList::Iterator>()->next();
                } else if (iter.as_pointer()->kind() == RefCounted::Kind::MapIter) {
                    done = !iter.as<PolluxMap::Iterator>()->has_next();
                    if (!done) nxt = iter.as<PolluxMap::Iterator>()->next();
                } else if (iter.as_pointer()->kind() == RefCounted::Kind::RangeIter) {
                    auto* ri = iter.as<RangeIter>();
                    done = !ri->has_next();
                    if (!done) nxt = Value::make_int(ri->next());
                } else throw TypeError("ITER_NEXT: not an iterator");
                if (done) frame.ip += static_cast<int>(rC);
                else RSET(fbase, rB, nxt);
                DISPATCH();
            }

            // ── İstisna yönetimi ──────────────────────────────────────────────
            L_SETUP_EXCEPT: case ROp::SETUP_EXCEPT: {
                int catch_ip = frame.ip + rins_sBx(ins);
                frame.push_handler({catch_ip, 0});  // stack_depth unused in reg VM
                DISPATCH();
            }
            L_POP_EXCEPT: case ROp::POP_EXCEPT:
                if (!frame.handlers_empty()) frame.pop_handler();
                DISPATCH();
            L_RAISE: case ROp::RAISE: {
                Value exc = RGET(fbase, rA);
                if (!exc.is_pointer() || exc.as_pointer()->kind() != RefCounted::Kind::Exception)
                    exc = PolluxException::make("Exception", value_to_string(exc));
                throw PolluxRaise(exc);
            }

            // ── G/Ç ──────────────────────────────────────────────────────────
            L_PRINT: case ROp::PRINT:
                std::printf("%s\n", value_to_string(RGET(fbase, rA)).c_str());
                DISPATCH();

            // ── String ───────────────────────────────────────────────────────
            L_FORMAT_STR: case ROp::FORMAT_STR: {
                // rA = dest, rB = base, rC = n_parts
                std::string res;
                for (int i = static_cast<int>(rC)-1; i >= 0; i--)
                    res = value_to_string(RGET(fbase, rB + i)) + res;
                RSET(fbase, rA, PolluxString::make(res));
                DISPATCH();
            }

            // ── Import ───────────────────────────────────────────────────────
            L_IMPORT: case ROp::IMPORT: {
                uint16_t Kx = rins_Bx(ins);
                const std::string& mod_name = co->string_pool[Kx];
                RSET(fbase, rA, import_module(mod_name));
                DISPATCH();
            }
            L_IMPORT_FROM: case ROp::IMPORT_FROM: {
                // rA = dest, rB = module_reg, Bx = symbol_name_pool_idx
                // (Encoding: ABx'te Bx = symbol pool idx; obj = rB)
                // Gerçek decoding: üst 8 bit rB (obj), alt 8 bit Kx_lo; Bx kullan
                uint16_t Kx = rins_Bx(ins);
                Value mod = RGET(fbase, rB);
                if (!mod.is_pointer() || mod.as_pointer()->kind() != RefCounted::Kind::Module)
                    throw PolluxError("IMPORT_FROM: not a module");
                const std::string& sym = co->string_pool[Kx];
                Value v = mod.as<PolluxModule>()->get_export(sym);
                if (v.is_null()) throw PolluxError("ImportError: '" + sym + "' not found");
                RSET(fbase, rA, v);
                DISPATCH();
            }


            L_NOP: case ROp::NOP: DISPATCH();

            // ── Immediate constant ops ────────────────────────────────────────
            // LOAD_K rT, Kx; ADD rA, rB, rT  → ADD_K rA, rB, Kx (rC=pool index)
            L_ADD_K: case ROp::ADD_K: {
                Value b = RGET(fbase, rB);
                Value k = co->constants[rC].get();
                if (__builtin_expect(b.is_int() && k.is_int(), 1)) {
                    int64_t r = b.as_int48() + k.as_int48();
                    if (__builtin_expect(r >= Value::kInt48Min && r <= Value::kInt48Max, 1))
                        RSET_PRIM(fbase, rA, Value::make_int48(r));
                    else
                        RSET(fbase, rA, Value::make_int(r));
                } else {
                    RSET(fbase, rA, arith_add(b, k));
                }
                DISPATCH();
            }
            L_SUB_K: case ROp::SUB_K: {
                Value b = RGET(fbase, rB);
                Value k = co->constants[rC].get();
                if (__builtin_expect(b.is_int() && k.is_int(), 1)) {
                    int64_t r = b.as_int48() - k.as_int48();
                    if (__builtin_expect(r >= Value::kInt48Min && r <= Value::kInt48Max, 1))
                        RSET_PRIM(fbase, rA, Value::make_int48(r));
                    else
                        RSET(fbase, rA, Value::make_int(r));
                } else {
                    RSET(fbase, rA, arith_sub(b, k));
                }
                DISPATCH();
            }
            L_LT_K: case ROp::LT_K: {
                Value b = RGET(fbase, rB);
                Value k = co->constants[rC].get();
                if (__builtin_expect(b.is_int() && k.is_int(), 1))
                    RSET_PRIM(fbase, rA, Value::make_bool(b.as_int48() < k.as_int48()));
                else
                    RSET_PRIM(fbase, rA, Value::make_bool(b.compare(k) < 0));
                DISPATCH();
            }
            L_LTE_K: case ROp::LTE_K: {
                Value b = RGET(fbase, rB);
                Value k = co->constants[rC].get();
                if (__builtin_expect(b.is_int() && k.is_int(), 1))
                    RSET_PRIM(fbase, rA, Value::make_bool(b.as_int48() <= k.as_int48()));
                else
                    RSET_PRIM(fbase, rA, Value::make_bool(b.compare(k) <= 0));
                DISPATCH();
            }

            default: {
                std::string msg = "bilinmeyen register opcode: ";
                msg += rop_name(op);
                msg += " (ip="; msg += std::to_string(frame.ip-1); msg += ')';
                throw PolluxError(msg);
            }
            } // switch
        } // inner while
        L_DISPATCH_END: (void)0;
#ifdef __GNUC__
        } // end L_CG_BEGIN block
#endif
        next_frame_r:;

        } catch (PolluxRaise& ex) {
            line=(frame.ip>0&&static_cast<std::size_t>(frame.ip-1)<rln.size())?rln[static_cast<std::size_t>(frame.ip-1)]:0; current_line_=line; current_fn_=frame.fn_name;
            // Exception unwinding — register VM
            ValueHandle exc_owner(ex.exc);
            Value exc_val = exc_owner.get();
            bool caught = false;

            while (call_stack_.size() > target_depth) {
                CallFrame& f = call_stack_.back();
                if (!f.handlers_empty()) {
                    ExceptHandler h = f.pop_handler();
                    f.ip = h.catch_ip;
                    // Exception değerini bir register'a yaz — r255 (null sentinel) yerine
                    // err_var için compiler bir register ayırır; şimdilik r(n_locals) kullanalım
                    int err_reg = f.code->n_locals;
                    RSET(f.reg_base, err_reg, exc_val);
                    caught = true;
                    break;
                }
                // Handler yok — traceback ekle, frame'i temizle
                if (exc_val.is_pointer() &&
                    exc_val.as_pointer()->kind() == RefCounted::Kind::Exception) {
                    int ln = (f.ip > 0 && f.ip <= static_cast<int>(f.code->rinstructions.size()))
                             ? (f.code->rlines.size() > static_cast<std::size_t>(f.ip-1)
                                ? f.code->rlines[static_cast<std::size_t>(f.ip-1)] : 0)
                             : 0;
                    exc_val.as<PolluxException>()->add_frame(std::string(f.fn_name), ln);
                }
                int dead_rb = f.reg_base;
                int dead_nr = f.code->n_regs > 0 ? f.code->n_regs : 256;
                call_stack_.pop_back();
                cleanup_frame(dead_rb, dead_nr, true);
            }
            if (caught) continue;
            throw;

        } catch (const ZeroDivisionError& e) {
            line=(frame.ip>0&&static_cast<std::size_t>(frame.ip-1)<rln.size())?rln[static_cast<std::size_t>(frame.ip-1)]:0; current_line_=line; current_fn_=frame.fn_name;
            if (!has_active_handler()) throw;
            Value exc2_val = PolluxException::make("ZeroDivisionError", e.what());
            
                // ── Inline PolluxRaise handler (converted from C++ exception) ──
                {
                    bool caught2 = false;
                    while (call_stack_.size() > target_depth) {
                        CallFrame& f2 = call_stack_.back();
                        if (!f2.handlers_empty()) {
                            ExceptHandler h2 = f2.pop_handler();
                            f2.ip = h2.catch_ip;
                            int er2 = f2.code->n_locals;
                            RSET(f2.reg_base, er2, exc2_val);
                            caught2 = true;
                            break;
                        }
                        if (exc2_val.is_pointer() &&
                            exc2_val.as_pointer()->kind() == RefCounted::Kind::Exception) {
                            int ln2 = (f2.ip > 0) ? (f2.code->rlines.size() > (size_t)(f2.ip-1)
                                      ? f2.code->rlines[f2.ip-1] : 0) : 0;
                            exc2_val.as<PolluxException>()->add_frame(std::string(f2.fn_name), ln2);
                        }
                        int d_rb = f2.reg_base;
                        int d_nr = f2.code->n_regs > 0 ? f2.code->n_regs : 256;
                        call_stack_.pop_back();
                        cleanup_frame(d_rb, d_nr, true);
                    }
                    if (!caught2) throw PolluxRaise(exc2_val);
                }
                } catch (const TypeError& e) {
            line=(frame.ip>0&&static_cast<std::size_t>(frame.ip-1)<rln.size())?rln[static_cast<std::size_t>(frame.ip-1)]:0; current_line_=line; current_fn_=frame.fn_name;
            if (!has_active_handler()) throw;
            Value exc2_val = PolluxException::make("TypeError", e.what());
            
                // ── Inline PolluxRaise handler (converted from C++ exception) ──
                {
                    bool caught2 = false;
                    while (call_stack_.size() > target_depth) {
                        CallFrame& f2 = call_stack_.back();
                        if (!f2.handlers_empty()) {
                            ExceptHandler h2 = f2.pop_handler();
                            f2.ip = h2.catch_ip;
                            int er2 = f2.code->n_locals;
                            RSET(f2.reg_base, er2, exc2_val);
                            caught2 = true;
                            break;
                        }
                        if (exc2_val.is_pointer() &&
                            exc2_val.as_pointer()->kind() == RefCounted::Kind::Exception) {
                            int ln2 = (f2.ip > 0) ? (f2.code->rlines.size() > (size_t)(f2.ip-1)
                                      ? f2.code->rlines[f2.ip-1] : 0) : 0;
                            exc2_val.as<PolluxException>()->add_frame(std::string(f2.fn_name), ln2);
                        }
                        int d_rb = f2.reg_base;
                        int d_nr = f2.code->n_regs > 0 ? f2.code->n_regs : 256;
                        call_stack_.pop_back();
                        cleanup_frame(d_rb, d_nr, true);
                    }
                    if (!caught2) throw PolluxRaise(exc2_val);
                }
                } catch (const NameError& e) {
            line=(frame.ip>0&&static_cast<std::size_t>(frame.ip-1)<rln.size())?rln[static_cast<std::size_t>(frame.ip-1)]:0; current_line_=line; current_fn_=frame.fn_name;
            if (!has_active_handler()) throw;
            Value exc2_val = PolluxException::make("NameError", e.what());
            
                // ── Inline PolluxRaise handler (converted from C++ exception) ──
                {
                    bool caught2 = false;
                    while (call_stack_.size() > target_depth) {
                        CallFrame& f2 = call_stack_.back();
                        if (!f2.handlers_empty()) {
                            ExceptHandler h2 = f2.pop_handler();
                            f2.ip = h2.catch_ip;
                            int er2 = f2.code->n_locals;
                            RSET(f2.reg_base, er2, exc2_val);
                            caught2 = true;
                            break;
                        }
                        if (exc2_val.is_pointer() &&
                            exc2_val.as_pointer()->kind() == RefCounted::Kind::Exception) {
                            int ln2 = (f2.ip > 0) ? (f2.code->rlines.size() > (size_t)(f2.ip-1)
                                      ? f2.code->rlines[f2.ip-1] : 0) : 0;
                            exc2_val.as<PolluxException>()->add_frame(std::string(f2.fn_name), ln2);
                        }
                        int d_rb = f2.reg_base;
                        int d_nr = f2.code->n_regs > 0 ? f2.code->n_regs : 256;
                        call_stack_.pop_back();
                        cleanup_frame(d_rb, d_nr, true);
                    }
                    if (!caught2) throw PolluxRaise(exc2_val);
                }
                } catch (const ValueError& e) {
            line=(frame.ip>0&&static_cast<std::size_t>(frame.ip-1)<rln.size())?rln[static_cast<std::size_t>(frame.ip-1)]:0; current_line_=line; current_fn_=frame.fn_name;
            if (!has_active_handler()) throw;
            Value exc2_val = PolluxException::make("ValueError", e.what());
            
                // ── Inline PolluxRaise handler (converted from C++ exception) ──
                {
                    bool caught2 = false;
                    while (call_stack_.size() > target_depth) {
                        CallFrame& f2 = call_stack_.back();
                        if (!f2.handlers_empty()) {
                            ExceptHandler h2 = f2.pop_handler();
                            f2.ip = h2.catch_ip;
                            int er2 = f2.code->n_locals;
                            RSET(f2.reg_base, er2, exc2_val);
                            caught2 = true;
                            break;
                        }
                        if (exc2_val.is_pointer() &&
                            exc2_val.as_pointer()->kind() == RefCounted::Kind::Exception) {
                            int ln2 = (f2.ip > 0) ? (f2.code->rlines.size() > (size_t)(f2.ip-1)
                                      ? f2.code->rlines[f2.ip-1] : 0) : 0;
                            exc2_val.as<PolluxException>()->add_frame(std::string(f2.fn_name), ln2);
                        }
                        int d_rb = f2.reg_base;
                        int d_nr = f2.code->n_regs > 0 ? f2.code->n_regs : 256;
                        call_stack_.pop_back();
                        cleanup_frame(d_rb, d_nr, true);
                    }
                    if (!caught2) throw PolluxRaise(exc2_val);
                }
                } catch (const ArityError& e) {
            line=(frame.ip>0&&static_cast<std::size_t>(frame.ip-1)<rln.size())?rln[static_cast<std::size_t>(frame.ip-1)]:0; current_line_=line; current_fn_=frame.fn_name;
            if (!has_active_handler()) throw;
            Value exc2_val = PolluxException::make("ArityError", e.what());
            
                // ── Inline PolluxRaise handler (converted from C++ exception) ──
                {
                    bool caught2 = false;
                    while (call_stack_.size() > target_depth) {
                        CallFrame& f2 = call_stack_.back();
                        if (!f2.handlers_empty()) {
                            ExceptHandler h2 = f2.pop_handler();
                            f2.ip = h2.catch_ip;
                            int er2 = f2.code->n_locals;
                            RSET(f2.reg_base, er2, exc2_val);
                            caught2 = true;
                            break;
                        }
                        if (exc2_val.is_pointer() &&
                            exc2_val.as_pointer()->kind() == RefCounted::Kind::Exception) {
                            int ln2 = (f2.ip > 0) ? (f2.code->rlines.size() > (size_t)(f2.ip-1)
                                      ? f2.code->rlines[f2.ip-1] : 0) : 0;
                            exc2_val.as<PolluxException>()->add_frame(std::string(f2.fn_name), ln2);
                        }
                        int d_rb = f2.reg_base;
                        int d_nr = f2.code->n_regs > 0 ? f2.code->n_regs : 256;
                        call_stack_.pop_back();
                        cleanup_frame(d_rb, d_nr, true);
                    }
                    if (!caught2) throw PolluxRaise(exc2_val);
                }
                } catch (const AttributeError& e) {
            line=(frame.ip>0&&static_cast<std::size_t>(frame.ip-1)<rln.size())?rln[static_cast<std::size_t>(frame.ip-1)]:0; current_line_=line; current_fn_=frame.fn_name;
            if (!has_active_handler()) throw;
            Value exc2_val = PolluxException::make("AttributeError", e.what());
            
                // ── Inline PolluxRaise handler (converted from C++ exception) ──
                {
                    bool caught2 = false;
                    while (call_stack_.size() > target_depth) {
                        CallFrame& f2 = call_stack_.back();
                        if (!f2.handlers_empty()) {
                            ExceptHandler h2 = f2.pop_handler();
                            f2.ip = h2.catch_ip;
                            int er2 = f2.code->n_locals;
                            RSET(f2.reg_base, er2, exc2_val);
                            caught2 = true;
                            break;
                        }
                        if (exc2_val.is_pointer() &&
                            exc2_val.as_pointer()->kind() == RefCounted::Kind::Exception) {
                            int ln2 = (f2.ip > 0) ? (f2.code->rlines.size() > (size_t)(f2.ip-1)
                                      ? f2.code->rlines[f2.ip-1] : 0) : 0;
                            exc2_val.as<PolluxException>()->add_frame(std::string(f2.fn_name), ln2);
                        }
                        int d_rb = f2.reg_base;
                        int d_nr = f2.code->n_regs > 0 ? f2.code->n_regs : 256;
                        call_stack_.pop_back();
                        cleanup_frame(d_rb, d_nr, true);
                    }
                    if (!caught2) throw PolluxRaise(exc2_val);
                }
        } catch (const KeyError& e) {
            line=(frame.ip>0&&static_cast<std::size_t>(frame.ip-1)<rln.size())?rln[static_cast<std::size_t>(frame.ip-1)]:0; current_line_=line; current_fn_=frame.fn_name;
            if (!has_active_handler()) throw;
            Value exc2_val = PolluxException::make("KeyError", e.what());

                // ── Inline PolluxRaise handler (converted from C++ exception) ──
                {
                    bool caught2 = false;
                    while (call_stack_.size() > target_depth) {
                        CallFrame& f2 = call_stack_.back();
                        if (!f2.handlers_empty()) {
                            ExceptHandler h2 = f2.pop_handler();
                            f2.ip = h2.catch_ip;
                            int er2 = f2.code->n_locals;
                            RSET(f2.reg_base, er2, exc2_val);
                            caught2 = true;
                            break;
                        }
                        if (exc2_val.is_pointer() &&
                            exc2_val.as_pointer()->kind() == RefCounted::Kind::Exception) {
                            int ln2 = (f2.ip > 0) ? (f2.code->rlines.size() > (size_t)(f2.ip-1)
                                      ? f2.code->rlines[f2.ip-1] : 0) : 0;
                            exc2_val.as<PolluxException>()->add_frame(std::string(f2.fn_name), ln2);
                        }
                        int d_rb = f2.reg_base;
                        int d_nr = f2.code->n_regs > 0 ? f2.code->n_regs : 256;
                        call_stack_.pop_back();
                        cleanup_frame(d_rb, d_nr, true);
                    }
                    if (!caught2) throw PolluxRaise(exc2_val);
                }
        }
    } // outer while

    return Value::make_null();
}

#undef RSET
#undef RGET


// ── Module system ─────────────────────────────────────────────────────────────

static bool read_file(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return false;
    auto sz = f.tellg(); f.seekg(0);
    out.resize(static_cast<std::size_t>(sz));
    f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz));
    return static_cast<std::streamsize>(out.size()) == sz;
}

Value VM::import_module(const std::string& module_name) {
    // 1. Cache hit (placeholder or completed module)
    auto it = module_cache_.find(module_name);
    if (it != module_cache_.end()) return it->second.get();

    // 1b. Lazy stdlib module — build on first import
    auto lit = lazy_modules_.find(module_name);
    if (lit != lazy_modules_.end()) {
        Value mod_val = lit->second();          // call builder
        module_cache_[module_name] = mod_val;   // cache it
        return mod_val;
    }

    // 2. Dosyayı bul
    std::string pxc_found;
    std::vector<std::string> dirs = search_paths_;
    dirs.push_back("."); dirs.push_back("test_modules");
    for (const auto& dir : dirs) {
        std::string c = dir + "/" + module_name + ".pxc";
        if (std::ifstream(c, std::ios::binary).is_open()) { pxc_found = c; break; }
        c = module_name + ".pxc";
        if (std::ifstream(c, std::ios::binary).is_open()) { pxc_found = c; break; }
    }
    if (pxc_found.empty()) {
        for (const auto& dir : dirs) {
            std::string c = dir + "/" + module_name + ".px";
            if (std::ifstream(c, std::ios::binary).is_open())
                throw PolluxError("ImportError: '" + module_name +
                    ".px' found but C++ VM cannot compile — run `pollux --compile` first");
        }
        throw PolluxError("ImportError: '" + module_name + "' module not found (missing .pxc)");
    }

    // 3. Deserialize
    std::vector<uint8_t> bytes;
    if (!read_file(pxc_found, bytes))
        throw PolluxError("ImportError: '" + pxc_found + "' cannot be read");
    CodeObject* mod_co = nullptr;
    try { mod_co = pxc_deserialize_rvm(bytes); }
    catch (const DeserializeError& e) { throw PolluxError(std::string("ImportError: ") + e.what()); }

    // 4. Circular import koruması: placeholder'ı ÖNCE cache'e ekle
    Value mod_val = PolluxModule::make(module_name);
    module_cache_[module_name] = mod_val;

    // 5. Aynı VM'de izole exec (globals'ı yedekle/temizle/geri yükle)
    auto saved_globals_idx  = std::move(globals_idx_);
    auto saved_globals_vec  = std::move(globals_vec_);
    auto saved_source_file  = std::move(source_file_);
    auto saved_source_lines = std::move(source_lines_);
    auto saved_reg_snapshot = std::move(reg_snapshot_);
    globals_idx_.clear();
    globals_vec_.clear();
    reg_snapshot_.clear();
    source_file_ = pxc_found; source_lines_.clear();

    auto restore = [&]() {
        globals_idx_   = std::move(saved_globals_idx);
        globals_vec_   = std::move(saved_globals_vec);
        source_file_   = std::move(saved_source_file);
        source_lines_  = std::move(saved_source_lines);
        reg_snapshot_  = std::move(saved_reg_snapshot);
    };

    try { exec(mod_co); }
    catch (const PolluxRaise& ex) {
        restore(); mod_co->release();
        std::string msg = "ImportError: '" + module_name + "' import edilirken hata";
        if (ex.exc.is_pointer() && ex.exc.as_pointer()->kind() == RefCounted::Kind::Exception)
            msg += ": " + ex.exc.as<PolluxException>()->format();
        throw PolluxError(msg);
    } catch (...) { restore(); mod_co->release(); throw; }
    mod_co->release();

    // 6. Global'leri modül export'larına aktar
    auto* mod_obj = mod_val.as<PolluxModule>();
    for_each_global([&](const std::string& nm, Value v){ mod_obj->set_export(nm, v); });
    for (const auto& [nm, vh] : reg_snapshot_) {
        if (mod_obj->get_export(nm).is_null())
            mod_obj->set_export(nm, vh.get());
    }

    restore();
    return mod_val;
}

Value VM::resolve_import(const ImportDesc* id) {
    Value mod_val = import_module(id->module_name);
    if (!id->is_from) return mod_val;
    auto* mod = mod_val.as<PolluxModule>();
    Value sym  = mod->get_export(id->symbol);
    if (sym.is_null())
        throw PolluxError("ImportError: '" + id->symbol +
            "' name '" + id->module_name + "' not found in module");
    return sym;
}

// ── StructInstance alan erişimi ───────────────────────────────────────────────

Value StructInstance::get_field(const std::string& field_name) const {
    int idx = def()->get_field_idx(field_name);
    if (idx < 0) throw AttributeError("'" + def()->name + "' object has no attribute '" + field_name + "'");
    return fields[static_cast<std::size_t>(idx)].get();
}
void StructInstance::set_field(const std::string& field_name, Value v) {
    int idx = def()->get_field_idx(field_name);
    if (idx < 0) throw AttributeError("'" + def()->name + "' object has no attribute '" + field_name + "'");
    fields[static_cast<std::size_t>(idx)] = v;
}

// ── Aritmetik yardımcılar ─────────────────────────────────────────────────────

Value VM::arith_add(Value a, Value b) {
    if (a.is_int() && b.is_int()) return Value::make_int(a.as_int48()+b.as_int48());
    if (a.is_any_int() && b.is_any_int()) return Value::make_int(a.to_int64()+b.to_int64());
    if ((a.is_float()||a.is_any_int())&&(b.is_float()||b.is_any_int()))
        return Value::make_float(a.to_float()+b.to_float());
    if (a.is_pointer()&&b.is_pointer()&&
        a.as_pointer()->kind()==RefCounted::Kind::String&&
        b.as_pointer()->kind()==RefCounted::Kind::String)
        return Value::make_pointer(PolluxString::concat(*a.as<PolluxString>(),*b.as<PolluxString>()));
    // list + list → new list with all elements
    if (a.is_pointer()&&b.is_pointer()&&
        a.as_pointer()->kind()==RefCounted::Kind::List&&
        b.as_pointer()->kind()==RefCounted::Kind::List) {
        auto* la = a.as<PolluxList>();
        auto* lb = b.as<PolluxList>();
        auto* res = new PolluxList(la->size() + lb->size());
        for (size_t i = 0; i < la->size(); i++) res->push_back(la->get(i));
        for (size_t i = 0; i < lb->size(); i++) res->push_back(lb->get(i));
        return Value::make_pointer(res);
    }
    type_error("+", a.type_name(), b.type_name());
}
Value VM::arith_sub(Value a, Value b) {
    if (a.is_int()&&b.is_int()) return Value::make_int(a.as_int48()-b.as_int48());
    if (a.is_any_int()&&b.is_any_int()) return Value::make_int(a.to_int64()-b.to_int64());
    if ((a.is_float()||a.is_any_int())&&(b.is_float()||b.is_any_int()))
        return Value::make_float(a.to_float()-b.to_float());
    type_error("-", a.type_name(), b.type_name());
}
Value VM::arith_mul(Value a, Value b) {
    if (a.is_int()&&b.is_int()) return Value::make_int(a.as_int48()*b.as_int48());
    if (a.is_any_int()&&b.is_any_int()) return Value::make_int(a.to_int64()*b.to_int64());
    if ((a.is_float()||a.is_any_int())&&(b.is_float()||b.is_any_int()))
        return Value::make_float(a.to_float()*b.to_float());
    // "abc" * 3  veya  3 * "abc"
    auto repeat_str = [](const std::string& s, int64_t n) -> Value {
        if (n <= 0) return PolluxString::make("");
        std::string res; res.reserve(s.size() * static_cast<std::size_t>(n));
        for (int64_t i = 0; i < n; i++) res += s;
        return PolluxString::make(res);
    };
    if (a.is_pointer() && a.as_pointer()->kind() == RefCounted::Kind::String && b.is_any_int())
        return repeat_str(a.as<PolluxString>()->str(), b.to_int64());
    if (b.is_pointer() && b.as_pointer()->kind() == RefCounted::Kind::String && a.is_any_int())
        return repeat_str(b.as<PolluxString>()->str(), a.to_int64());
    // [x] * 3  veya  3 * [x]
    auto repeat_list = [](PolluxList* src, int64_t n) -> Value {
        auto* dst = new PolluxList();
        for (int64_t i = 0; i < n; i++)
            for (std::size_t j = 0; j < src->size(); j++) dst->push_back(src->get(j));
        return Value::make_pointer(dst);
    };
    if (a.is_pointer() && a.as_pointer()->kind() == RefCounted::Kind::List && b.is_any_int())
        return repeat_list(a.as<PolluxList>(), b.to_int64());
    if (b.is_pointer() && b.as_pointer()->kind() == RefCounted::Kind::List && a.is_any_int())
        return repeat_list(b.as<PolluxList>(), a.to_int64());
    type_error("*", a.type_name(), b.type_name());
}
Value VM::arith_div(Value a, Value b) {
    if (!a.is_float()&&!a.is_any_int()) type_error("/", a.type_name(), b.type_name());
    if (!b.is_float()&&!b.is_any_int()) type_error("/", a.type_name(), b.type_name());
    // int / 0  → ZeroDivisionError; float / 0.0 → inf (IEEE 754)
    if (a.is_any_int() && b.is_any_int()) {
        if (b.to_int64() == 0) throw ZeroDivisionError("division by zero");
        // integer division returns float
        return Value::make_float((double)a.to_int64() / (double)b.to_int64());
    }
    double fa = a.is_any_int() ? (double)a.to_int64() : a.as_float();
    double fb = b.is_any_int() ? (double)b.to_int64() : b.as_float();
    // float / 0.0 → inf / -inf / nan per IEEE 754, no exception
    return Value::make_float(fa/fb);
}
Value VM::arith_mod(Value a, Value b) {
    if (a.is_any_int()&&b.is_any_int()) {
        int64_t ia=a.to_int64(), ib=b.to_int64();
        if (ib==0) throw ZeroDivisionError("modulo division by zero");
        int64_t r=ia%ib; if (r!=0&&(r^ib)<0) r+=ib;
        return Value::make_int(r);
    }
    if ((a.is_float()||a.is_any_int())&&(b.is_float()||b.is_any_int()))
        return Value::make_float(std::fmod(a.to_float(),b.to_float()));
    type_error("%", a.type_name(), b.type_name());
}

// ── set_source_file / format_error ───────────────────────────────────────────

void VM::set_source_file(const std::string& px_path) {
    source_file_ = px_path; source_lines_.clear();
    std::ifstream f(px_path);
    if (!f.is_open()) return;
    std::string line;
    while (std::getline(f, line)) source_lines_.push_back(line);
}

std::string VM::format_error(const std::string& exc_type, const std::string& msg) const {
    std::ostringstream out;
    out << exc_type << ": " << msg << '\n';
    const std::string& file = source_file_.empty() ? "<unknown>" : source_file_;
    out << "  --> " << file << ':' << current_line_;
    if (!current_fn_.empty() && current_fn_ != "<module>") out << "  fn " << current_fn_;
    out << '\n';
    if (current_line_ > 0 && current_line_ <= static_cast<int>(source_lines_.size())) {
        const std::string& src = source_lines_[static_cast<std::size_t>(current_line_-1)];
        std::string ln = std::to_string(current_line_);
        std::string pad(ln.size(), ' ');
        out << "   " << pad << " |\n";
        out << "   " << ln  << " |  " << src << '\n';
        std::size_t f2 = src.find_first_not_of(" \t"), l2 = src.find_last_not_of(" \t");
        if (f2 != std::string::npos)
            out << "   " << pad << " |" << std::string(f2+5+ln.size(),' ')
                << std::string(l2-f2+1,'~') << '\n';
    }
    if (!call_stack_.empty()) {
        out << '\n' << "  Traceback (most recent call last):\n";
        for (const auto& fr : call_stack_) {
            int ln = 0;
            if (fr.ip>0 && fr.ip<=static_cast<int>(fr.code->rlines.size()))
                ln = fr.code->rlines[static_cast<std::size_t>(fr.ip-1)];
            std::string nm = fr.fn_name.empty() ? "<module>" : std::string(fr.fn_name);
            if (nm.size()<20) nm.resize(20,' ');
            out << "    fn " << nm << " (" << file << ':' << ln << ")\n";
        }
    }
    return out.str();
}

// ── Error helpers ─────────────────────────────────────────────────────────────

void VM::type_error(const char* op, const char* got_a, const char* got_b) {
    std::string msg = "'"; msg += op; msg += "' operator not supported for '"; msg += got_a; msg += '\'';
    if (got_b) { msg += " and '"; msg += got_b; msg += "'"; }
    throw TypeError(msg);
}

std::string VM::traceback() const {
    std::ostringstream ss;
    ss << "Traceback:\n";
    for (auto it = call_stack_.rbegin(); it != call_stack_.rend(); ++it) {
        ss << "  in " << it->fn_name;
        if (it->ip>0 && it->ip<=static_cast<int>(it->code->rlines.size()))
            ss << " (line " << it->code->rlines[static_cast<std::size_t>(it->ip-1)] << ')';
        ss << '\n';
    }
    return ss.str();
}

// ── CodeObject::disassemble ───────────────────────────────────────────────────

void CodeObject::disassemble(int indent) const {
    std::string pad(static_cast<std::size_t>(indent*2),' ');
    if (is_register_vm) {
        std::printf("%s<fn '%s'  params=%d  locals=%d  n_regs=%d  consts=%zu  instrs=%zu>\n",
            pad.c_str(), name.c_str(), (int)params.size(), n_locals, n_regs,
            constants.size(), rinstructions.size());
        for (int i = 0; i < (int)rinstructions.size(); i++) {
            uint32_t ins = rinstructions[static_cast<std::size_t>(i)];
            ROp op = rins_op(ins);
            uint8_t rA = rins_rA(ins), rB = rins_rB(ins), rC = rins_rC(ins);
            std::printf("%s  %4d  %-16s  r%d", pad.c_str(), i, rop_name(op), rA);
            switch (op) {
            case ROp::LOAD_K: {
                uint16_t Kx = rins_Bx(ins);
                std::printf(", K%d", Kx);
                if (Kx < constants.size())
                    std::printf("  ; %s", constants[Kx].get().debug_str().c_str());
                break;
            }
            case ROp::LOAD_GLOBAL: case ROp::STORE_GLOBAL: {
                uint16_t sx = rins_Bx(ins);
                if (sx < string_pool.size())
                    std::printf(", '%s'", string_pool[sx].c_str());
                break;
            }
            case ROp::JUMP: case ROp::JUMP_IF_FALSE: case ROp::JUMP_IF_TRUE:
            case ROp::SETUP_EXCEPT:
                std::printf("  → ip%d", i + 1 + rins_sBx(ins));
                break;
            case ROp::CALL: case ROp::TAIL_CALL:
                std::printf(", r%d..r%d  (%d args)", rB, rB+rC-1, rC);
                break;
            case ROp::SELF_TAIL_CALL:
                std::printf("  (%d args)", rC);
                break;
            case ROp::ADD: case ROp::SUB: case ROp::MUL: case ROp::DIV:
            case ROp::LT:  case ROp::GT:  case ROp::LTE: case ROp::GTE:
            case ROp::EQ:  case ROp::NEQ: case ROp::MOD:
                std::printf(", r%d, r%d", rB, rC);
                break;
            case ROp::ADD_K: case ROp::SUB_K: case ROp::LT_K: case ROp::LTE_K:
                if (rC < string_pool.size())
                    std::printf(", r%d, K%d", rB, rC);
                else
                    std::printf(", r%d, K%d", rB, rC);
                break;
            case ROp::MOVE: case ROp::LOAD_UPVAL: case ROp::CELL_GET:
            case ROp::NEG:  case ROp::NOT: case ROp::BINV:
                std::printf(", r%d", rB);
                break;
            default:
                if (rB || rC) std::printf(", r%d, r%d", rB, rC);
                break;
            }
            std::printf("\n");
        }
        // Nested functions
        for (auto& vh : constants) {
            Value v = vh.get();
            if (v.is_pointer() && v.as_pointer()->kind() == RefCounted::Kind::Function)
                v.as<CodeObject>()->disassemble(indent + 1);
        }
    } else {
        std::printf("%s<CodeObject '%s' [stack VM — not in register format]>\n",
            pad.c_str(), name.c_str());
    }
}
