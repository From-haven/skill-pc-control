#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${ROOT_DIR}/build"
BIN_DEST="${HOME}/.local/bin/pc-control"

if command -v nproc >/dev/null 2>&1; then
    JOBS="$(nproc)"
elif command -v sysctl >/dev/null 2>&1; then
    JOBS="$(sysctl -n hw.ncpu)"
else
    JOBS=4
fi

echo "[1/3] Building pc-control (Release C++23 native binary)..."
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release
cmake --build "${BUILD_DIR}" -j"${JOBS}"

echo "[2/3] Installing binary to ${BIN_DEST}..."
mkdir -p "${HOME}/.local/bin"
install -m 755 "${BUILD_DIR}/pc-control" "${BIN_DEST}"

echo "[3/3] Installing SKILL.md into agent skill directories..."
for dir in \
    "${HOME}/.agents/skills/pc-control" \
    "${HOME}/.codex/skills/pc-control" \
    "${HOME}/.claude/skills/pc-control" \
    "${HOME}/.gemini/config/skills/pc-control"; do
    parent="$(dirname "${dir}")"
    if [ -d "${parent}" ] || [ "${dir}" = "${HOME}/.agents/skills/pc-control" ]; then
        mkdir -p "${dir}"
        cp "${ROOT_DIR}/skill/SKILL.md" "${dir}/SKILL.md"
        echo "  -> Installed skill to ${dir}/SKILL.md"
    fi
done

echo ""
echo "Done! Verify with:"
echo "  ${BIN_DEST} doctor"
echo ""
echo "Ensure ~/.local/bin is in your PATH, then add an MCP config from ${ROOT_DIR}/configs/."
