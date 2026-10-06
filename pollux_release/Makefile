# ══════════════════════════════════════════════════════════════════════════════
# Pollux v5.3 — Makefile
#
# Kullanım:
#   make              → pollux derle
#   make test         → tüm testleri çalıştır
#   make install      → /usr/local/bin'e kur
#   make install-user → ~/.local/bin'e kur
#   make clean        → ara dosyaları temizle
# ══════════════════════════════════════════════════════════════════════════════

CXX      := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra
LDFLAGS  :=

# Kaynak dosyaları
SRCS     := value.cpp opcode.cpp vm.cpp
OBJS     := $(SRCS:.cpp=.o)
MAIN     := pollux_main.cpp
TARGET   := pollux

# Test dosyaları
TEST_VM_R := test_vm_r.cpp
TEST_VALUE := test_value.cpp
TEST_RVM   := test_rvm.cpp

# ── Ana hedef ─────────────────────────────────────────────────────────────────
.PHONY: all
all: $(TARGET)

$(TARGET): $(OBJS) $(MAIN)
	$(CXX) $(CXXFLAGS) $(OBJS) $(MAIN) -o $@ $(LDFLAGS)
	@echo "✓ $(TARGET) derlendi"

# ── Object dosyaları ──────────────────────────────────────────────────────────
%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

# ── Testler ───────────────────────────────────────────────────────────────────
.PHONY: test
test: $(OBJS)
	@echo "══════════════════════════════════════════════════"
	@echo " Pollux v5.3 — Test Koşusu"
	@echo "══════════════════════════════════════════════════"
	@$(CXX) $(CXXFLAGS) $(OBJS) $(TEST_VALUE) -o _t && ./_t 2>&1 | grep -E "SONUÇ|passed" && rm -f _t
	@$(CXX) $(CXXFLAGS) $(OBJS) $(TEST_VM_R)  -o _t && ./_t 2>&1 | grep -E "SONUÇ|passed" && rm -f _t
	@$(CXX) $(CXXFLAGS) $(OBJS) $(TEST_RVM)   -o _t && ./_t 2>&1 | grep -E "SONUÇ|passed" && rm -f _t
	@echo "══════════════════════════════════════════════════"

# ── Kurulum ───────────────────────────────────────────────────────────────────
.PHONY: install install-user uninstall
install: $(TARGET)
	install -m 755 $(TARGET) /usr/local/bin/pollux
	@echo "✓ /usr/local/bin/pollux"

install-user: $(TARGET)
	@mkdir -p $(HOME)/.local/bin
	install -m 755 $(TARGET) $(HOME)/.local/bin/pollux
	@echo "✓ $(HOME)/.local/bin/pollux"

uninstall:
	rm -f /usr/local/bin/pollux $(HOME)/.local/bin/pollux

# ── Temizleme ─────────────────────────────────────────────────────────────────
.PHONY: clean distclean
clean:
	rm -f $(OBJS) _t

distclean: clean
	rm -f $(TARGET)

# ── Bağımlılıklar ─────────────────────────────────────────────────────────────
value.o:  value.cpp value.h
opcode.o: opcode.cpp opcode.h
vm.o:     vm.cpp vm.h object.h code_object.h rcompiler.h rop.h
