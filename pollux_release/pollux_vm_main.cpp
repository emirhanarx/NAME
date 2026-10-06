// ══════════════════════════════════════════════════════════════════════════════
// pollux_vm_main.cpp — Pollux C++ VM giriş noktası
//
// Kullanım:
//   pollux_vm <program.pxc> [args...]
//
// Çıkış kodları:
//   0   Başarılı
//   1   Çalışma zamanı hatası (PolluxRaise / PolluxError)
//   2   Dosya bulunamadı / okuma hatası
//   3   .pxc format hatası (DeserializeError)
// ══════════════════════════════════════════════════════════════════════════════
#include "vm.h"
#include "object.h"
#include "deserializer.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>
#include <string>

static constexpr const char* VERSION = "4.6";

static void print_usage(const char* prog) {
    std::fprintf(stderr,
        "Kullanim: %s <program.pxc>\n"
        "  .pxc dosyasi pollux_compiler.py ile uretilir.\n"
        "  'pollux program.px' komutu her ikisini otomatik calistirir.\n",
        prog);
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        print_usage(argv[0]);
        return 2;
    }

    const std::string arg1 = argv[1];

    if (arg1 == "--version" || arg1 == "-V") {
        std::printf("pollux_vm v%s\n", VERSION);
        return 0;
    }
    if (arg1 == "--help" || arg1 == "-h") {
        print_usage(argv[0]);
        return 0;
    }

    const std::string pxc_path = arg1;

    // ── Dosyayı oku ───────────────────────────────────────────────────────────
    std::ifstream f(pxc_path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        std::fprintf(stderr, "pollux_vm: hata: '%s' acilamadi\n",
                     pxc_path.c_str());
        return 2;
    }

    auto size = f.tellg();
    f.seekg(0);
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    f.read(reinterpret_cast<char*>(bytes.data()),
           static_cast<std::streamsize>(size));
    if (!f) {
        std::fprintf(stderr, "pollux_vm: hata: '%s' okunamadi\n",
                     pxc_path.c_str());
        return 2;
    }

    // ── Deserialize ───────────────────────────────────────────────────────────
    CodeObject* co = nullptr;
    try {
        co = pxc_deserialize(bytes);
    } catch (const DeserializeError& e) {
        std::fprintf(stderr, "pollux_vm: format hatasi: %s\n", e.what());
        return 3;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "pollux_vm: beklenmeyen hata: %s\n", e.what());
        return 3;
    }

    // ── VM'de çalıştır ────────────────────────────────────────────────────────
    VM vm;
    // .pxc dosyasının bulunduğu dizini modül arama yoluna ekle
    {
        std::string dir = pxc_path;
        auto sep = dir.find_last_of("/\\");
        dir = (sep != std::string::npos) ? dir.substr(0, sep) : ".";
        vm.add_search_path(dir);
        vm.add_search_path(".");
    }

    // Kaynak .px dosyasını yükle (pxc ile aynı isim, .px uzantısı).
    // Bulunamazsa format_error() sadece konum bilgisi gösterir; hata vermez.
    {
        std::string px_path = pxc_path;
        if (px_path.size() > 4 &&
            px_path.substr(px_path.size() - 4) == ".pxc") {
            px_path = px_path.substr(0, px_path.size() - 4) + ".px";
        }
        vm.set_source_file(px_path);
    }

    int exit_code = 0;
    try {
        vm.exec(co);
    } catch (const PolluxRaise& ex) {
        // Yakalanmamış Pollux try/catch exception
        if (ex.exc.is_pointer() &&
            ex.exc.as_pointer()->kind() == RefCounted::Kind::Exception)
        {
            std::fprintf(stderr, "\n%s\n",
                         ex.exc.as<PolluxException>()->format().c_str());
        } else {
            std::fprintf(stderr, "\nHata: %s\n",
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
    } catch (const ValueError& e) {
        std::fprintf(stderr, "\n%s\n",
                     vm.format_error("ValueError", e.what()).c_str());
        exit_code = 1;
    } catch (const PolluxError& e) {
        // ImportError ve diğer genel hatalar
        std::string msg = e.what();
        // "ImportError: ..." gibi prefix'i ayır
        std::string etype = "Hata";
        std::string emsg  = msg;
        auto colon = msg.find(": ");
        if (colon != std::string::npos) {
            etype = msg.substr(0, colon);
            emsg  = msg.substr(colon + 2);
        }
        std::fprintf(stderr, "\n%s\n",
                     vm.format_error(etype, emsg).c_str());
        exit_code = 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "\npollux_vm: dahili hata: %s\n", e.what());
        exit_code = 1;
    }

    co->release();
    return exit_code;
}
