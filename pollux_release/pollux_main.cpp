// ══════════════════════════════════════════════════════════════════════════════
// pollux_main.cpp — Pollux v4.9 Unified CLI
//
// Python bağımlılığı olmadan .px dosyasını doğrudan çalıştırır.
//
// Kullanım:
//   pollux_cpp program.px           → derle + çalıştır
//   pollux_cpp program.pxc          → çalıştır (.pxc)
//   pollux_cpp --check   program.px → sadece tip denetimi
//   pollux_cpp --compile program.px → .pxc üret, çalıştırma
//   pollux_cpp --run     program.pxc→ .pxc çalıştır
//   pollux_cpp --dis     program.px → bytecode göster
//   pollux_cpp --version            → sürüm
//   pollux_cpp --help               → yardım
//
// Çıkış kodları:
//   0  Başarılı
//   1  Çalışma zamanı hatası
//   2  Dosya / I/O hatası
//   3  Derleme / parse hatası
//   4  Tip hatası (--check)
// ══════════════════════════════════════════════════════════════════════════════
#include "code_object.h"
#include "value.h"
#include "opcode.h"
#include "object.h"
#include "deserializer.h"
#include "vm.h"
#include "lexer.h"
#include "ast.h"
#include "parser.h"
#include "typechecker.h"
#include "rcompiler.h"
#include "serializer.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
#include <algorithm>

static constexpr const char* VERSION = "5.4";

// ── Dosya yardımcıları ────────────────────────────────────────────────────────

static std::string read_text_file(const std::string& path) {
    std::ifstream f(path);
    if (!f.is_open()) return "";
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static std::vector<uint8_t> read_binary_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return {};
    auto size = f.tellg(); f.seekg(0);
    std::vector<uint8_t> buf(static_cast<std::size_t>(size));
    f.read(reinterpret_cast<char*>(buf.data()),
           static_cast<std::streamsize>(size));
    return buf;
}

static std::string dir_of(const std::string& path) {
    auto sep = path.find_last_of("/\\");
    return sep != std::string::npos ? path.substr(0, sep) : ".";
}

static std::string stem(const std::string& path) {
    auto sep = path.find_last_of("/\\");
    std::string fn = sep != std::string::npos ? path.substr(sep+1) : path;
    auto dot = fn.rfind('.');
    return dot != std::string::npos ? fn.substr(0, dot) : fn;
}

static bool ends_with(const std::string& s, const std::string& suf) {
    return s.size() >= suf.size() &&
           s.substr(s.size() - suf.size()) == suf;
}

// ── Kaynak satırlarını oku ────────────────────────────────────────────────────

static std::vector<std::string> split_lines(const std::string& src) {
    std::vector<std::string> lines;
    std::istringstream ss(src);
    std::string line;
    while (std::getline(ss, line)) lines.push_back(line);
    return lines;
}

// ── Hata gösterimi ────────────────────────────────────────────────────────────

static void print_location_error(const std::string& path,
                                  const std::vector<std::string>& lines,
                                  int line_no,
                                  const std::string& exc_type,
                                  const std::string& msg) {
    std::fprintf(stderr, "\n%s: %s\n", exc_type.c_str(), msg.c_str());
    std::fprintf(stderr, "  --> %s:%d\n", path.c_str(), line_no);
    if (line_no > 0 && line_no <= static_cast<int>(lines.size())) {
        const auto& src = lines[static_cast<std::size_t>(line_no - 1)];
        std::string ln_str = std::to_string(line_no);
        std::string pad(ln_str.size(), ' ');
        std::fprintf(stderr, "   %s |\n", pad.c_str());
        std::fprintf(stderr, "   %s |  %s\n", ln_str.c_str(), src.c_str());
        auto first = src.find_first_not_of(" \t");
        auto last  = src.find_last_not_of(" \t");
        if (first != std::string::npos) {
            std::string squig(last - first + 1, '~');
            std::fprintf(stderr, "   %s |%s%s\n",
                pad.c_str(),
                std::string(first + 5 + ln_str.size(), ' ').c_str(),
                squig.c_str());
        }
    }
    std::fprintf(stderr, "\n");
}

// ── Çalıştır ─────────────────────────────────────────────────────────────────

static int run_code(CodeObject* co,
                    const std::string& path,
                    const std::string& source_path,
                    std::size_t rlimit = 10000,
                    std::size_t tclimit = 1000000000ULL,
                    bool trace = false, bool dbg = false) {
    VM vm;
    vm.add_search_path(dir_of(path));
    vm.add_search_path(".");
    vm.set_source_file(source_path);
    vm.set_recursion_limit(rlimit);
    vm.set_tail_call_limit(tclimit);
    vm.set_trace(trace);
    vm.set_debug(dbg);

    int exit_code = 0;
    try {
        vm.exec(co);
    } catch (const PolluxRaise& ex) {
        if (ex.exc.is_pointer() &&
            ex.exc.as_pointer()->kind() == RefCounted::Kind::Exception) {
            std::fprintf(stderr, "\n%s\n",
                         ex.exc.as<PolluxException>()->format().c_str());
        } else {
            std::fprintf(stderr, "\nError: %s\n",
                         value_to_string(ex.exc).c_str());
        }
        exit_code = 1;
    } catch (const TypeError& e) {
        std::fprintf(stderr, "\n%s\n",
                     vm.format_error("TypeError", e.what()).c_str());
        exit_code = 1;
    } catch (const NameError& e) {
        std::fprintf(stderr, "\n%s\n",
                     vm.format_error("NameError", e.what()).c_str());
        exit_code = 1;
    } catch (const ZeroDivisionError& e) {
        std::fprintf(stderr, "\n%s\n",
                     vm.format_error("ZeroDivisionError", e.what()).c_str());
        exit_code = 1;
    } catch (const ArityError& e) {
        std::fprintf(stderr, "\n%s\n",
                     vm.format_error("ArityError", e.what()).c_str());
        exit_code = 1;
    } catch (const AttributeError& e) {
        std::fprintf(stderr, "\n%s\n",
                     vm.format_error("AttributeError", e.what()).c_str());
        exit_code = 1;
    } catch (const KeyError& e) {
        std::fprintf(stderr, "\n%s\n",
                     vm.format_error("KeyError", e.what()).c_str());
        exit_code = 1;
    } catch (const ValueError& e) {
        std::fprintf(stderr, "\n%s\n",
                     vm.format_error("ValueError", e.what()).c_str());
        exit_code = 1;
    } catch (const PolluxError& e) {
        std::string msg = e.what();
        std::string etype = "Error";
        auto colon = msg.find(": ");
        if (colon != std::string::npos) {
            etype = msg.substr(0, colon);
            msg   = msg.substr(colon + 2);
        }
        std::fprintf(stderr, "\n%s\n",
                     vm.format_error(etype, msg).c_str());
        exit_code = 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "\nInternal VM error: %s\n", e.what());
        std::fprintf(stderr, "Please report this bug.\n");
        exit_code = 1;
    } catch (...) {
        std::fprintf(stderr, "\nInternal VM error: unknown exception\n");
        exit_code = 1;
    }
    if (dbg) {
        std::fprintf(stderr, "[DEBUG] instructions executed: %zu\n", vm.instr_count());
    }
    return exit_code;
}

// ── print_usage ───────────────────────────────────────────────────────────────

static void print_usage(const char* prog) {
    std::fprintf(stderr,
        "Pollux v%s — C++ VM + Frontend\n\n"
        "Usage:\n"
        "  %s program.px           Compile and run\n"
        "  %s program.pxc          Run .pxc file\n"
        "  %s --check   program.px Type check only\n"
        "  %s --compile program.px Compile to .pxc\n"
        "  %s --run     program.pxc Run .pxc (bare .pxc ile aynı)\n"
        "  %s --dis     program.px Show bytecode\n"
               "     --trace   program.px Trace every instruction\n"
               "     --debug   program.px Enable debug output (verbose diagnostics)\n"
        "  %s --recursion-limit N  Set max call depth (default: 10000)  [-R N]\n"
        "  %s --tail-call-limit N  Set max TCO iterations (default: 1B)\n"
        "  %s --version            Show version                         [-V]\n"
        "  %s --help               Show this help                       [-h]\n",
        VERSION, prog, prog, prog, prog, prog, prog, prog, prog, prog, prog);
}

// ═════════════════════════════════════════════════════════════════════════════
// main
// ═════════════════════════════════════════════════════════════════════════════

// Last-resort handler: catches any uncaught exception and prints it
static void pollux_terminate_handler() {
    try {
        auto eptr = std::current_exception();
        if (eptr) {
            std::rethrow_exception(eptr);
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "\nFatal: unhandled exception: %s\n", e.what());
    } catch (...) {
        std::fprintf(stderr, "\nFatal: unknown unhandled exception\n");
    }
    std::_Exit(3);  // use _Exit to avoid double-free in destructors
}

int main(int argc, char* argv[]) {
    std::set_terminate(pollux_terminate_handler);
    if (argc < 2) { print_usage(argv[0]); return 2; }

    std::string mode;   // "", "--check", "--compile", "--run", "--dis"
    std::string file;
    std::size_t recursion_limit = 10000;      // --recursion-limit N
    std::size_t tail_call_limit = 10000000;     // --tail-call-limit N (default 1M)
    bool        trace_mode      = false;
    bool        debug_mode_flag = false;

    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--trace")  { trace_mode = true; continue; }
        if (a == "--debug")  { debug_mode_flag = true; continue; }
        if (a == "--version" || a == "-V") {
            std::printf("pollux v%s (C++ frontend + Register VM)\n", VERSION);
            return 0;
        }
        if (a == "--help" || a == "-h") {
            print_usage(argv[0]); return 0;
        }
        if (a == "--recursion-limit" || a == "-R") {
            if (++i >= argc) { std::fprintf(stderr, "Error: --recursion-limit requires a value\n"); return 2; }
            recursion_limit = static_cast<std::size_t>(std::stoul(argv[i]));
        } else if (a == "--tail-call-limit") {
            if (++i >= argc) { std::fprintf(stderr, "Error: --tail-call-limit requires a value\n"); return 2; }
            tail_call_limit = static_cast<std::size_t>(std::stoul(argv[i]));
        } else if (a == "--check" || a == "--compile" ||
            a == "--run"   || a == "--dis") {
            mode = a;
        } else if (a[0] != '-') {
            file = a;
        }
    }

    if (file.empty()) {
        std::fprintf(stderr, "Error: filename required\n");
        print_usage(argv[0]); return 2;
    }

    // ── .pxc doğrudan çalıştır ────────────────────────────────────────────────
    if (ends_with(file, ".pxc") || mode == "--run") {
        auto bytes = read_binary_file(file);
        if (bytes.empty()) {
            std::fprintf(stderr, "Error: cannot open '%s'\n", file.c_str());
            return 2;
        }
        CodeObject* co = nullptr;
        try {
            co = pxc_deserialize_rvm(bytes);
        } catch (const DeserializeError& e) {
            std::fprintf(stderr, "Format error: %s\n", e.what());
            std::fprintf(stderr, "Note: v5.4 .pxc format required. Recompile old files: pollux --compile program.px\n");
            return 1;
        }
        std::string px = ends_with(file, ".pxc")
            ? file.substr(0, file.size()-4) + ".px" : file;
        int rc = run_code(co, file, px, recursion_limit, tail_call_limit, trace_mode, debug_mode_flag);
        co->release();
        return rc;
    }

    // ── .px kaynak yükle ──────────────────────────────────────────────────────
    std::string source = read_text_file(file);
    if (source.empty()) {
        // Dosya yok mu, yoksa gerçekten boş mu?
        std::ifstream probe(file);
        if (!probe.is_open()) {
            std::fprintf(stderr, "Error: '%s' not found\n", file.c_str());
            return 2;
        }
    }
    auto lines = split_lines(source);

    // ── --check ───────────────────────────────────────────────────────────────
    if (mode == "--check") {
        std::vector<Token> tokens;
        try { tokens = Lexer(source).tokenize(); }
        catch (const LexerError& e) {
            print_location_error(file, lines, e.line, "LexerError", e.what());
            return 1;
        }
        Program prog;
        try { prog = Parser(std::move(tokens), lines).parse(); }
        catch (const ParseError& e) {
            print_location_error(file, lines, e.line, "ParseError", e.what());
            return 1;
        }
        auto errs = typecheck(prog);
        if (errs.empty()) {
            std::printf("✓ %s — no type errors\n", file.c_str());
            return 0;
        }
        for (const auto& err : errs)
            print_location_error(file, lines, err.line, "TypeError", err.msg);
        std::fprintf(stderr, "%zu type error(s) found.\n", errs.size());
        return 4;
    }

    // ── --dis ─────────────────────────────────────────────────────────────────
    if (mode == "--dis") {
        CodeObject* co = nullptr;
        try { co = RCompiler::compile_source(source); }
        catch (const std::exception& e) {
            std::fprintf(stderr, "CompileError: %s\n", e.what()); return 3;
        }
        co->disassemble(0);
        co->release();
        return 0;
    }

    // ── --compile ─────────────────────────────────────────────────────────────
    if (mode == "--compile") {
        CodeObject* co = nullptr;
        try { co = RCompiler::compile_source(source); }
        catch (const std::exception& e) {
            std::fprintf(stderr, "CompileError: %s\n", e.what()); return 3;
        }
        std::string out = dir_of(file) + "/" + stem(file) + ".pxc";
        auto bytes = pxc_serialize_rvm(co);
        std::ofstream ofs(out, std::ios::binary);
        if (!ofs) {
            std::fprintf(stderr, "Error: cannot write '%s'\n", out.c_str());
            co->release(); return 2;
        }
        ofs.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
        std::printf("✓ %s → %s  (%zu byte)\n",
                    file.c_str(), out.c_str(), bytes.size());
        co->release();
        return 0;
    }

    // ── Varsayılan: RCompiler ile derle + çalıştır (Aşama E) ─────────────────
    // use_rvm artık opsiyonel — her zaman register VM kullanılır.
    // Stack VM compiler (compile_px) kaldırıldı.
    {
        CodeObject* co = nullptr;
        try { co = RCompiler::compile_source(source); }
        catch (const std::exception& e) {
            std::fprintf(stderr, "CompileError: %s\n", e.what()); return 3;
        }
        int rc = run_code(co, file, file, recursion_limit, tail_call_limit, trace_mode, debug_mode_flag);
        co->release();
        return rc;
    }
}
