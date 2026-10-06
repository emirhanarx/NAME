#!/usr/bin/env bash
# ══════════════════════════════════════════════════════════════════════════════
# install.sh — Pollux v5.3 kurulum scripti
#
# Kullanım:
#   ./install.sh              → /usr/local/bin'e kur
#   ./install.sh --user       → ~/.local/bin'e kur
#   ./install.sh --prefix DIR → özel dizin
#   ./install.sh --uninstall  → kaldır
# ══════════════════════════════════════════════════════════════════════════════
set -euo pipefail

POLLUX_VERSION="5.3"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET="$SCRIPT_DIR/pollux"

# ── Renkler ───────────────────────────────────────────────────────────────────
if [[ -t 1 ]] && command -v tput &>/dev/null; then
    GRN="$(tput setaf 2)" RED="$(tput setaf 1)"
    YLW="$(tput setaf 3)" BLD="$(tput bold)" RST="$(tput sgr0)"
else
    GRN="" RED="" YLW="" BLD="" RST=""
fi
info() { echo "${GRN}✓${RST}  $*"; }
warn() { echo "${YLW}!${RST}  $*"; }
die()  { echo "${RED}✗${RST}  $*" >&2; exit 1; }

# ── Argümanlar ────────────────────────────────────────────────────────────────
PREFIX="/usr/local"
UNINSTALL=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --user)      PREFIX="$HOME/.local"; shift ;;
        --prefix)    PREFIX="$2"; shift 2 ;;
        --uninstall) UNINSTALL=1; shift ;;
        -h|--help)
            echo "Kullanım: ./install.sh [--user] [--prefix DIR] [--uninstall]"
            exit 0 ;;
        *) die "Bilinmeyen argüman: $1" ;;
    esac
done

BIN_DIR="$PREFIX/bin"

# ── Kaldırma ─────────────────────────────────────────────────────────────────
if [[ "$UNINSTALL" -eq 1 ]]; then
    rm -f "$BIN_DIR/pollux" && info "Silindi: $BIN_DIR/pollux" || warn "Bulunamadı: $BIN_DIR/pollux"
    echo "Pollux kaldırıldı."
    exit 0
fi

# ── Derleme ───────────────────────────────────────────────────────────────────
echo ""
echo "${BLD}Pollux v${POLLUX_VERSION} kurulumu${RST}"
echo "  Hedef: $BIN_DIR/pollux"
echo ""

# Binary yoksa derle
if [[ ! -f "$TARGET" ]]; then
    echo "── Binary derleniyor..."
    if ! command -v g++ &>/dev/null && ! command -v clang++ &>/dev/null; then
        die "C++ derleyicisi bulunamadı. g++ veya clang++ yükleyin."
    fi
    CXX="${CXX:-g++}"
    (cd "$SCRIPT_DIR" && $CXX -std=c++17 -O2 \
        value.cpp opcode.cpp vm.cpp pollux_main.cpp -o pollux) \
        || die "Derleme başarısız."
    info "pollux derlendi"
fi

# ── Kurulum ───────────────────────────────────────────────────────────────────
mkdir -p "$BIN_DIR" || die "Oluşturulamadı: $BIN_DIR (sudo gerekebilir)"
install -m 755 "$TARGET" "$BIN_DIR/pollux"
info "Kuruldu: $BIN_DIR/pollux"

# ── PATH kontrolü ─────────────────────────────────────────────────────────────
if ! echo ":${PATH}:" | grep -q ":${BIN_DIR}:"; then
    warn "$BIN_DIR PATH'te değil"
    SHELL_NAME="$(basename "${SHELL:-bash}")"
    case "$SHELL_NAME" in
        zsh)  CFG="~/.zshrc" ;;
        fish) CFG="~/.config/fish/config.fish" ;;
        *)    CFG="~/.bashrc" ;;
    esac
    echo ""
    echo "  Ekleyin: ${BLD}export PATH=\"${BIN_DIR}:\$PATH\"${RST}  # ${CFG}"
fi

# ── Tamamlandı ────────────────────────────────────────────────────────────────
echo ""
echo "${GRN}${BLD}✓ Pollux v${POLLUX_VERSION} kuruldu!${RST}"
echo ""
echo "  pollux program.px            # çalıştır"
echo "  pollux --compile program.px  # .pxc üret"
echo "  pollux --version"
echo ""
