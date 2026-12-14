// gen_cheer_font.mjs - regenerate main/cheer_font.c from main/cheer_cards.c.
// Cross-platform; the card library is the single source of truth for
// the glyph subset. Usage: node tools/gen_cheer_font.mjs (or bun).
// The generator itself spawns no shell: `bunx --bun lv_font_conv` when bun
// is on PATH, otherwise node against npm's own npx-cli.js with
// --no-install (package-manager installs fall back to plain npx; offline
// npm-cache hit, never network). One Windows caveat: npm's npx still
// starts the converter binary through cmd.exe - the glyph coverage check
// run afterwards guards the result.
import { readFileSync } from "node:fs";
import { resolve, dirname } from "node:path";
import { fileURLToPath } from "node:url";
import { spawnSync } from "node:child_process";
import { existsSync } from "node:fs";

const root = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const cardsPath = resolve(root, "main/cheer_cards.c");
const outRel = "main/cheer_font.c";   // relative -o: no absolute path lands in the generated header
const fontArg = process.env.CHEER_FONT_SRC || "C:/Windows/Fonts/NotoSansSC-VF.ttf";
const fontPx = process.env.CHEER_FONT_SIZE || "28";

const src = readFileSync(cardsPath, "utf8");
const texts = [...src.matchAll(/\{ "([^"]+)"/g)].map((m) => m[1]);
if (texts.length === 0) throw new Error("no card texts parsed from cheer_cards.c");
const subset = new Set(texts.join("") + "0123456789!?~·—…、 ");
const chars = [...subset].filter((c) => c.charCodeAt(0) > 0x7f || /[0-9!?~]/.test(c)).sort().join("");
console.log(`gen_cheer_font: ${chars.length} unique glyphs from ${texts.length} cards`);
if (!existsSync(fontArg)) throw new Error(`font not found: ${fontArg} (set CHEER_FONT_SRC)`);

const convArgs = [
  "lv_font_conv",
  "--font", fontArg,
  "--size", fontPx, "--bpp", "4",
  "--format", "lvgl",
  "--lv-include", "lvgl.h",
  "--lv-font-name", "cheer_font",
  "--no-compress", "--no-prefilter",
  "--symbols", chars,
  "--range", "0x20-0x3F",
  "-o", outRel,
];
const spawnOpts = { stdio: ["ignore", "inherit", "inherit"], cwd: root };
let p;
if (spawnSync("bun", ["--version"], { stdio: "ignore" }).status === 0) {
  p = spawnSync("bunx", ["--bun", ...convArgs], spawnOpts);
} else {
  // Windows npm shims are .cmd files CreateProcess cannot launch; call
  // npm's npx entry script with this node directly instead. POSIX
  // package-manager installs have no npx-cli.js next to node: the last
  // resort is plain npx (still spawned without a shell).
  const npxCli = resolve(dirname(process.execPath),
                         "node_modules/npm/bin/npx-cli.js");
  if (existsSync(npxCli)) {
    p = spawnSync(process.execPath, [npxCli, "--no-install", ...convArgs],
                  spawnOpts);
  } else {
    p = spawnSync("npx", ["--no-install", ...convArgs], spawnOpts);
  }
}
if (p.error) throw p.error;
if (p.status !== 0) throw new Error(`lv_font_conv failed (exit ${p.status})`);

const generated = readFileSync(resolve(root, outRel), "utf8");
if (!generated.includes("cheer_font")) throw new Error("output lacks cheer_font symbol");
console.log(`gen_cheer_font: wrote ${outRel} (${generated.length} bytes)`);

// Real coverage check: what matters is the generated font's cmap against
// every bundled string literal, so run the repo's own gate (same
// invocation as tools/validate.sh) and fail with it.
let check = spawnSync("python3", ["tools/check_glyphs.py"],
                      { stdio: "inherit", cwd: root });
if (check.error && check.error.code === "ENOENT") {
  // Windows often ships only "python" on PATH.
  check = spawnSync("python", ["tools/check_glyphs.py"],
                    { stdio: "inherit", cwd: root });
}
if (check.error) throw check.error;
if (check.status !== 0) {
  throw new Error(`glyph coverage check failed (exit ${check.status})`);
}
console.log("gen_cheer_font: coverage OK (tools/check_glyphs.py)");
