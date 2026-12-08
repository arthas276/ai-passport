// tools/gen_otp_font.mjs - generate the OTP app's LVGL bitmap font tiers with
// node + lv_font_conv (no bun/bunx). Requires node >= 18 and a local
// lv_font_conv checkout; its entry script is passed via --lvfc and run with
// process.execPath through spawnSync, so the symbol list never goes through a
// shell. Converter parameters are fixed to match the existing assets:
// --bpp 4 --no-compress --format lvgl --lv-include lvgl.h.
//
// Usage (from the repository root):
//   node tools/gen_otp_font.mjs <tier> [tier...] --font /path/to/LXGWWenKai-Regular.ttf \
//        --lvfc /path/to/lv_font_conv/lv_font_conv.js
//   e.g. node tools/gen_otp_font.mjs 20 --font ... --lvfc ...
//        node tools/gen_otp_font.mjs 36 40 --font ... --lvfc ...
//
// Tiers (each positional argument is one of 20 / 36 / 40 / 48):
//   20        full UI subset from tools/otp_font_symbols.txt -> main/otp_font_20.c
//   36/40/48  numeric subset "0"-"9", space, U+2022 bullet   -> main/otp_font_<n>.c
//             (if the font has no U+2022 glyph, "*" is generated in its place)
//
// Self-check: after conversion the script re-reads each artifact and requires
// every requested code point to appear as a glyph comment ("/* U+XXXX */"),
// which lv_font_conv emits only for glyphs it actually generated; the header
// "Opts:" line is ignored because it repeats the requested symbol list
// verbatim. Any missing code point fails the run with a non-zero exit.
import { spawnSync } from "node:child_process";
import { readFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, "..");
const BULLET = "\u2022";

const USAGE = `usage:
  node tools/gen_otp_font.mjs <tier> [tier...] --font <LXGWWenKai-Regular.ttf> --lvfc <lv_font_conv.js>

options:
  <tier>             one or more of 20 36 40 48:
                     20        UI subset -> main/otp_font_20.c
                     36/40/48  digits -> main/otp_font_<n>.c
  --font <path>      source TTF/OTF with the required glyphs
  --lvfc <path>      path to lv_font_conv's lv_font_conv.js entry script
  -h, --help         show this help`;

const args = process.argv.slice(2);
if (args.includes("--help") || args.includes("-h")) {
  console.log(USAGE);
  process.exit(0);
}

const flag = (name) => (args.includes(name) ? args[args.indexOf(name) + 1] : undefined);
const font = flag("--font");
const lvfc = flag("--lvfc");

function fail(message) {
  console.error(message);
  process.exit(2);
}

// Numeric tiers share the same glyph set, only the pixel size differs.
function numericTier(size) {
  return {
    size,
    output: `main/otp_font_${size}.c`,
    fontName: `otp_font_${size}`,
    symbols: () => `0123456789 ${BULLET}`,
    numeric: true,
  };
}

const TIERS = {
  20: {
    size: 20,
    output: "main/otp_font_20.c",
    fontName: "otp_font_20",
    symbols: () => readFileSync(join(HERE, "otp_font_symbols.txt"), "utf8").replace(/[\r\n]+/g, ""),
  },
  36: numericTier(36),
  40: numericTier(40),
  48: numericTier(48),
};

// Positional arguments are the ones that are neither a flag nor a flag value.
const positional = [];
for (let i = 0; i < args.length; i++) {
  if (args[i] === "--font" || args[i] === "--lvfc") i++;
  else positional.push(args[i]);
}
if (positional.length < 1 || positional.some((tier) => !(tier in TIERS))) {
  fail(`${USAGE}\nerror: pass one or more tiers: 20, 36, 40, or 48`);
}
if (!font) fail(`${USAGE}\nerror: --font is required`);
if (!lvfc) fail(`${USAGE}\nerror: --lvfc is required`);

function runConverter(tier, symbols) {
  const outputPath = resolve(ROOT, tier.output);
  const result = spawnSync(process.execPath, [
    lvfc,
    "--size", String(tier.size),
    "--bpp", "4",
    "--no-compress",
    "--format", "lvgl",
    "--lv-font-name", tier.fontName,
    "--lv-include", "lvgl.h",
    "--font", font,
    "--symbols", symbols,
    "-o", outputPath,
  ]);
  if (result.error) fail(`cannot run lv_font_conv: ${result.error.message}`);
  if (result.status !== 0) {
    console.error(result.stdout ? result.stdout.toString() : "",
      result.stderr ? result.stderr.toString() : "");
    process.exit(result.status ?? 1);
  }
  return readFileSync(outputPath, "utf8");
}

// Code points absent from the generated artifact, as glyph-comment markers.
function missingGlyphs(generated, symbols) {
  return [...new Set(symbols)].filter((char) => {
    const hex = char.codePointAt(0).toString(16).toUpperCase().padStart(4, "0");
    return !generated.includes(`/* U+${hex}`);
  });
}

function describeMissing(char) {
  return `U+${char.codePointAt(0).toString(16).toUpperCase().padStart(4, "0")} '${char}'`;
}

function generateTier(key) {
  const tier = TIERS[key];
  let symbols = tier.symbols();
  console.log(`glyphs: ${new Set(symbols).size} (otp_font_${key})`);
  let generated = runConverter(tier, symbols);
  let missing = missingGlyphs(generated, symbols);

  // Numeric tiers fall back from U+2022 to "*" once, when the font lacks it.
  if (TIERS[key].numeric && missing.length === 1 && missing[0] === BULLET) {
    const fallback = "*";
    console.warn(`font has no ${describeMissing(BULLET)} glyph; using '${fallback}' instead`);
    symbols = symbols.replace(BULLET, fallback);
    generated = runConverter(tier, symbols);
    missing = missingGlyphs(generated, symbols);
  }

  if (missing.length) {
    console.error(`glyph audit FAILED for main/otp_font_${key}.c, missing:`,
      missing.map(describeMissing).join(" "));
    process.exit(3);
  }
  console.log(`glyph audit ok, wrote ${tier.output}`);
}

for (const key of positional) {
  generateTier(key);
}
