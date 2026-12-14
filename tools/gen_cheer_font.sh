#!/usr/bin/env bash
# gen_cheer_font.sh - thin wrapper: regenerate main/cheer_font.c via the
# cross-platform generator (runs it with bun when available, node otherwise;
# the generator spawns no shell itself, but npm's npx still starts the
# converter through cmd.exe on Windows - see the .mjs; the glyph coverage
# check run afterwards guards the result. The card library in
# cheer_cards.c is the single source of truth for the glyph subset).
set -euo pipefail
repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
runner=node
command -v bun >/dev/null 2>&1 && runner=bun
exec "${BUN_BIN:-$runner}" "$repo_root/tools/gen_cheer_font.mjs"
