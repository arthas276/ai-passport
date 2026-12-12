#!/usr/bin/env node
// Behaviour tests for tools/pwcard_ble.html: the page script is loaded
// into a node:vm context with minimal DOM / Web Bluetooth stubs, and the
// real handlers (btn-list/export/card/add/set/del/restore/connect) are
// driven end to end over a stubbed NUS characteristic pair.
//
// Covered here (review items M1/M2/M3/M5/L8/L9 and the print view):
//   - request serialization: a second command while busy is rejected and
//     never written; state recovers when the reply arrives
//   - disconnect: in-flight request rejected, lastCrc / export box /
//     site list / buttons reset
//   - OK LINK OPEN banner drops rows collected before it
//   - mismatched terminators (leftover replies) are errors, not success
//   - export validation failure branches: bad CRC, count mismatch,
//     illegal SITE parameters
//   - restore: LIST preflight picks SET for stored names, stops at the
//     first ERR with a progress line, masks the seed in the log
//   - card print validation: incomplete CARD never calls window.print()
//   - footer CRC is only shown when fresh (cleared on disconnect and
//     after a SEED change)
//   - seed masking: full line, truncated line, error messages
//   - site names containing "<script>" are escaped in the table, and
//     such names are rejected by the parser
//   - v1.3 pairing wait: the device rejects startNotifications on an
//     unencrypted link; pairing is set up by the central after the
//     refusal (the device never initiates pairing itself), so the page
//     only logs the rejection and retries about once a second for up to
//     20 s without writing anything to the device, keeps every command
//     button disabled meanwhile, and either recovers once the link is
//     encrypted or gives up with guidance and disconnects.  The stub
//     simulates this deterministically by attempt count (encryptedAfter),
//     never by real time.
//   - stale pairing waits: if the device drops mid-wait (with or without
//     a quick reconnect), the old flow exits via the connection generation
//     counter — it never logs 连接失败, never times out, and never
//     disconnects the new link (W1)
//   - NotSupportedError / NotFoundError from startNotifications fail fast
//     with a reason instead of waiting out the pairing window
//   - two consecutive connect failures log a recovery hint (delete and
//     re-pair in the system Bluetooth settings); a successful connection
//     clears the failure counter, and cancelling the device chooser is
//     not counted as a connect failure
//   - serial (Web Serial) transport: the button only shows when
//     navigator.serial exists, connect opens the port at 115200, one write
//     carries the whole line, firmware log lines (I/W/E/D/V) are dropped
//     before the log panel, the OK LINK OPEN banner works like on
//     Bluetooth, an active disconnect drops RTS before DTR before close,
//     passive drops (read done or read error) clean up like a Bluetooth
//     disconnect, the two transports are mutually exclusive, and
//     cancelling the port chooser is not a failure either
//   - while a chooser/handshake is pending (bluetooth or serial) both
//     connect buttons are disabled and recover after success or cancel;
//     the serial read loop ignores the bluetooth connection generation;
//     an open-time NotFoundError is a connect failure, not a cancel
//   - serial: an OK LINK CLOSE while connected disables commands and
//     invalidates the crc, export box and site list until OK LINK OPEN;
//     open() asks for unasserted DTR/RTS; cleanup tolerates every step
//     throwing and bounds a writer.close that never settles; a stale
//     bluetooth flow never clears a newer flow's connecting flag; the
//     disconnect button aborts the pairing wait
//   - windows: the first Bluetooth click on a page that has not connected
//     yet only shows the in-page hint bar (no requestDevice, no failure
//     count, buttons stay enabled); the 已配对，继续连接 button in the bar
//     starts requestDevice synchronously inside the click handler (a
//     fresh user gesture - a sync dialog would burn the 5 s gesture
//     window requestDevice needs); after one successful connection the
//     gate is skipped; the first subscription refusal stops retrying with
//     guidance covering the forgotten-pairing case, never logs 连接失败
//     and is not counted, so the recovery hint never fires on this path;
//     real failures after a refusal still count toward the recovery hint;
//     the go button is disabled whenever a transport is connected or a
//     connect flow is pending; the resident hint and the hint bar only
//     exist on Windows; the serial button is placed before the bluetooth
//     button when serial exists
//   - windows extras: a cancelled chooser keeps the hint bar and the
//     two-step gate usable; after one confirmed connection a refusal is
//     entered directly and still stops after a single attempt; a serial
//     round trip does not latch the gate; the go button is disabled while
//     the serial chooser is open; both disconnect paths hide the hint bar;
//     a user abort silences the later subscription refusal whatever the
//     event order (userAbortGen), while a peer-side drop still guides;
//     pair-hint carries the
//     hidden attribute and sits between the connect row and the site
//     table; the forgotten-pairing copy says storage rebuild, not a wipe;
//     every forced click is bounded by a timer so a regressed guard fails
//     the run instead of hanging it

import { readFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import path from "node:path";
import vm from "node:vm";

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), "..");
const HTML_PATH = path.join(ROOT, "tools", "pwcard_ble.html");
const html = readFileSync(HTML_PATH, "utf-8");
const match = /<script>([\s\S]*)<\/script>/.exec(html);
if (!match) {
  console.error("FATAL: no <script> block found in", HTML_PATH);
  process.exit(1);
}
const src = match[1];

const RX_UUID = "6e400002-b5a3-f393-e0a9-e50e24dcca9e";
const TX_UUID = "6e400003-b5a3-f393-e0a9-e50e24dcca9e";

const SEED_HEX = "0011223344556677889aabbccddeeff0";
// 8 rows of 10 characters, all inside the 55-character card alphabet
const CARD_ROWS = [
  "abcdefghjk", "mnpqrstuvw", "xyzABCDEFG", "HJKLMNPQRS",
  "TUVWXYZ234", "56789abcde", "fghjkmnpqr", "stuvwxyzAB",
];

// independent CRC-8 oracle (poly 0x07, init 0, not reflected)
function crc8(bytes) {
  let crc = 0;
  for (const b of bytes) {
    crc ^= b;
    for (let i = 0; i < 8; i++) {
      crc = (crc & 0x80) ? ((crc << 1) ^ 0x07) & 0xff : (crc << 1) & 0xff;
    }
  }
  return crc;
}
const CRC = crc8(Buffer.from(SEED_HEX, "hex")).toString(16).padStart(2, "0");
const SEED_LINE = "SEED " + SEED_HEX + " " + CRC;

// ---------- DOM / Bluetooth stubs ----------

function makeTextNode() {
  const node = { _text: "", _children: [], style: {} };
  Object.defineProperty(node, "textContent", {
    get() { return node._text; },
    set(v) { node._text = String(v); },
  });
  Object.defineProperty(node, "innerHTML", {
    get() {
      return node._text.replace(/&/g, "&amp;").replace(/</g, "&lt;")
        .replace(/>/g, "&gt;");
    },
  });
  node.appendChild = c => node._children.push(c);
  return node;
}

function makeEl(id) {
  const classes = new Set();
  return {
    id,
    disabled: false,
    textContent: "",
    value: "",
    hidden: id === "sites-wrap" || id === "print-area",
    innerHTML: "",
    min: 4,
    max: 16,
    style: {},
    scrollTop: 0,
    scrollHeight: 0,
    children: [],
    classList: {
      add: c => classes.add(c),
      remove: c => classes.delete(c),
      contains: c => classes.has(c),
    },
    listeners: new Map(),
    addEventListener(type, fn) { this.listeners.set(type, fn); },
    removeEventListener(type, fn) {
      if (this.listeners.get(type) === fn) this.listeners.delete(type);
    },
    appendChild(c) { this.children.push(c); },
    before(el) { this.beforeArg = el && el.id; },
    scrollIntoView() {},
  };
}

function makeHarness(opts = {}) {
  const els = new Map();
  const el = id => {
    if (!els.has(id)) els.set(id, makeEl(id));
    return els.get(id);
  };
  const documentStub = { getElementById: el, createElement: makeTextNode };

  const writtenLines = [];
  const autoReplies = [];
  const waits = [];   // delays the page schedules (pairing retries, command timers)
  let prints = 0;
  let writeSide = "";
  const sideDecoder = new TextDecoder();
  let txListener = null;
  // encryptedAfter = 0 (default): startNotifications succeeds on the first
  // call, like an already-encrypted link. N > 0: the first N calls reject
  // with a NetworkError (unpaired central), later calls succeed. Counting
  // attempts keeps tests deterministic; Infinity never becomes encrypted
  // (pairing-timeout path). subError, when set, makes every call reject
  // with that DOMException name instead (NotSupportedError / NotFoundError:
  // retrying is pointless, the page must fail fast).
  let encryptedAfter = opts.encryptedAfter || 0;
  const subError = opts.subError || null;
  let subAttempts = 0;
  // svcError (mutable via setSvcError) makes getPrimaryService reject with
  // that DOMException name: a connect-path failure for the recovery-hint test
  let svcError = opts.svcError || null;
  // reqError, when set, makes requestDevice reject with that DOMException
  // name (the user cancelling the chooser rejects with NotFoundError)
  let reqError = opts.reqError || null;
  // holdDevice parks requestDevice so a test can decide the outcome later;
  // every parked request is queued and releaseRequestDevice settles all of
  // them, so a regressed mutual-exclusion guard (two flows parked at once)
  // still lets the whole run finish with a summary instead of a warning
  let holdDevice = false, parkedDevices = [];
  let deviceRequests = 0;   // requestDevice invocations (gate tests assert zero)
  // --- Web Serial stub ---
  // requestPort succeeds by default; reqPortError (mutable) makes it reject
  // with that DOMException name (a cancelled chooser rejects with
  // NotFoundError). The port records open()'s baud rate, every writer write,
  // the setSignals calls in order and whether close() ran; serialOps lists
  // every teardown call in order and serialCloseAttempts counts port.close()
  // attempts (even ones that throw). failPortOpen / failCloseSteps make the
  // named steps throw. The reader consumes a queue the test fills with
  // serialPush (strings or raw byte chunks); serialDrop wakes a pending read
  // with done (unplug), serialFail makes it throw.
  const serialSignals = [];
  const serialWrites = [];
  const serialOps = [];
  const closeFails = new Set();
  let readQueue = [];
  const readWaiters = [];
  let readError = null;
  let reqPortError = null;
  let reqPortCalls = 0;
  let serialClosed = false;
  let serialCloseAttempts = 0;
  let openedBaud = null;
  let openError = null;
  let holdPort = false, parkedPort = null;
  // ignoreOpenOptions models a browser that only honors baudRate at open()
  const ignoreOpenOptions = !!opts.ignoreOpenOptions;
  let holdWriterClose = false, parkedWriterClose = null;
  let openedOpts = null;
  function wakeReads(fn) { while (readWaiters.length) fn(readWaiters.shift()); }
  const readerStub = {
    read: () => new Promise((res, rej) => {
      if (readError) { const e = readError; readError = null; rej(e); return; }
      if (readQueue.length) { res({ value: readQueue.shift(), done: false }); return; }
      readWaiters.push({ res, rej });
    }),
    cancel: async () => {
      serialOps.push("cancel");
      wakeReads(w => w.res({ done: true }));
    },
    releaseLock: () => { serialOps.push("readerRelease"); },
  };
  const writerStub = {
    write: async bytes => { serialWrites.push(Buffer.from(bytes).toString("latin1")); },
    close: () => new Promise((res, rej) => {
      serialOps.push("writerClose");
      if (holdWriterClose) { parkedWriterClose = { res, rej }; return; }
      if (closeFails.has("writerClose")) { rej(new Error("writer close failed")); return; }
      res();
    }),
    releaseLock: () => { serialOps.push("writerRelease"); },
  };
  const portStub = {
    open: async opts => {
      if (openError) {
        const e = new Error("cannot open the port: " + openError);
        e.name = openError;
        throw e;
      }
      openedBaud = opts && opts.baudRate;
      openedOpts = opts ? { ...opts } : null;
      // ignoreOpenOptions models a browser that drops the signal members
      if (ignoreOpenOptions && openedOpts) {
        delete openedOpts.dataTerminalReady;
        delete openedOpts.requestToSend;
      }
    },
    readable: { getReader: () => readerStub },
    writable: { getWriter: async () => writerStub },
    setSignals: async s => {
      const step = "requestToSend" in s ? "rts" : "dtr";
      serialOps.push(step);
      if (closeFails.has(step)) throw new Error(step + " failed");
      serialSignals.push(s);
    },
    close: async () => {
      serialCloseAttempts++;
      serialOps.push("close");
      if (closeFails.has("close")) throw new Error("close failed");
      serialClosed = true;
    },
  };
  const serialStub = {
    requestPort: () => new Promise((res, rej) => {
      reqPortCalls++;
      if (reqPortError) {
        const e = new Error("No port selected by the user.");
        e.name = reqPortError;
        rej(e);
        return;
      }
      if (holdPort) { parkedPort = { res, rej }; return; }
      res(portStub);
    }),
  };

  function inject(text) {
    if (!txListener) throw new Error("tx notifications not started");
    txListener({ target: { value: new TextEncoder().encode(text) } });
  }

  // each complete line written to the RX characteristic pops one queued
  // reply and feeds it back through the TX notification path; during the
  // pairing wait the page never writes, so any line here is a real command
  const rxChar = {
    writeValue: async bytes => {
      writeSide += sideDecoder.decode(bytes, { stream: true });
      let i;
      while ((i = writeSide.indexOf("\n")) >= 0) {
        const line = writeSide.slice(0, i);
        writeSide = writeSide.slice(i + 1);
        writtenLines.push(line);
        if (autoReplies.length) inject(autoReplies.shift());
      }
    },
  };
  // holdSubscribe parks an in-flight startNotifications so a test can
  // detach the page state (e.g. click 断开) before the attempt settles;
  // releaseSubscribe(reject) rejects it with the NetworkError an unpaired
  // central sees, releaseSubscribe(false) resolves it
  let holdSub = false, parkedSub = null;
  const subAttempt = async () => {
    if (subError) {
      const e = new Error("notifications not available for this characteristic");
      e.name = subError;
      throw e;
    }
    if (subAttempts <= encryptedAfter) {
      const e = new Error("GATT encryption required before notifications");
      e.name = "NetworkError";
      throw e;
    }
  };
  const txChar = {
    startNotifications: () => {
      subAttempts++;
      if (holdSub) {
        return new Promise((res, rej) => { parkedSub = { res, rej }; });
      }
      return subAttempt();
    },
    addEventListener: (_type, fn) => { txListener = fn; },
  };
  const svcStub = {
    getCharacteristic: async uuid => (uuid === RX_UUID ? rxChar : txChar),
  };
  const serverStub = {
    getPrimaryService: async () => {
      if (svcError) {
        const e = new Error("service lookup failed");
        e.name = svcError;
        throw e;
      }
      return svcStub;
    },
  };
  const listeners = new Map();
  const deviceStub = {
    name: "PWCARD-LINK",
    addEventListener: (t, f) => listeners.set(t, f),
    removeEventListener: (t, f) => {
      if (listeners.get(t) === f) listeners.delete(t);
    },
    gatt: {
      connected: false,
      connect: async () => { deviceStub.gatt.connected = true; return serverStub; },
      disconnect: () => {
        deviceStub.gatt.connected = false;
        const f = listeners.get("gattserverdisconnected");
        if (f) f();
      },
    },
  };

  const sandbox = {
    document: documentStub,
    navigator: {
      // default UA is a non-Windows browser; opts.userAgent overrides
      userAgent: opts.userAgent || "Mozilla/5.0 Chrome/120",
      bluetooth: {
        requestDevice: () => new Promise((res, rej) => {
          deviceRequests++;
          if (reqError) {
            const e = new Error("User cancelled the requestDevice() chooser.");
            e.name = reqError;
            rej(e);
            return;
          }
          if (holdDevice) { parkedDevices.push({ res, rej }); return; }
          res(deviceStub);
        }),
      },
      // opts.serial === false models a browser without Web Serial support
      ...(opts.serial === false ? {} : { serial: serialStub }),
    },
    window: {
      print: () => { prints++; },
    },
    TextEncoder,
    TextDecoder,
    setTimeout: (fn, ms) => { waits.push(ms); return setTimeout(fn, ms); },
    clearTimeout,
  };
  const ctx = vm.createContext(sandbox);
  vm.runInContext(src, ctx, { filename: "tools/pwcard_ble.html" });

  // match the static HTML defaults the real inputs carry
  el("site-mode").value = "PW";
  el("site-row").value = "1";
  el("site-col").value = "A";
  el("site-len").value = "8";

  const run = expr => vm.runInContext(expr, ctx, { filename: "expression" });
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  return {
    ctx, run, el, deviceStub, sleep,
    call: expr => run(expr),
    inject,
    auto: (...replies) => autoReplies.push(...replies),
    written: () => writtenLines,
    waits: () => waits,
    logText: () => el("log").children.map(d => d.textContent),
    prints: () => prints,
    subAttempts: () => subAttempts,
    deviceRequests: () => deviceRequests,
    setEncryptedAfter: n => { encryptedAfter = n; },
    pendSubscribe: () => { holdSub = true; },
    releaseSubscribe: reject => {
      holdSub = false;
      const p = parkedSub;
      parkedSub = null;
      if (!p) return;
      if (reject) {
        const e = new Error("GATT encryption required before notifications");
        e.name = "NetworkError";
        p.rej(e);
      } else {
        p.res();
      }
    },
    setSvcError: e => { svcError = e; },
    drain: async () => {
      for (let i = 0; i < 400 && run("busy"); i++) await sleep(5);
      await sleep(5);
    },
    connect: async () => { await run('$("btn-connect").onclick()'); },
    go: async () => { await run('$("btn-bt-go").onclick()'); },
    connectSerial: async () => { await run('$("btn-serial").onclick()'); },
    serialPush: (...chunks) => {
      for (const chunk of chunks) {
        const bytes = typeof chunk === "string" ? new TextEncoder().encode(chunk) : chunk;
        const w = readWaiters.shift();
        if (w) w.res({ value: bytes, done: false });
        else readQueue.push(bytes);
      }
    },
    serialDrop: () => wakeReads(w => w.res({ done: true })),
    serialFail: e => { readError = e; wakeReads(w => w.rej(e)); },
    serialWrites: () => serialWrites.slice(),
    serialSignals: () => serialSignals.map(s => ({ ...s })),
    serialOps: () => serialOps.slice(),
    serialCloseAttempts: () => serialCloseAttempts,
    serialClosed: () => serialClosed,
    serialBaud: () => openedBaud,
    serialOpenOpts: () => openedOpts && { ...openedOpts },
    pendWriterClose: () => { holdWriterClose = true; },
    serialReqPortCalls: () => reqPortCalls,
    setReqPortError: e => { reqPortError = e; },
    setReqError: e => { reqError = e; },
    pendRequestDevice: () => { holdDevice = true; },
    releaseRequestDevice: cancel => {
      holdDevice = false;
      const ps = parkedDevices;
      parkedDevices = [];
      for (const p of ps) {
        if (cancel) {
          const e = new Error("User cancelled the requestDevice() chooser.");
          e.name = "NotFoundError";
          p.rej(e);
        } else {
          p.res(deviceStub);
        }
      }
    },
    pendRequestPort: () => { holdPort = true; },
    releaseRequestPort: cancel => {
      holdPort = false;
      const p = parkedPort;
      parkedPort = null;
      if (!p) return;
      if (cancel) {
        const e = new Error("No port selected by the user.");
        e.name = "NotFoundError";
        p.rej(e);
      } else {
        p.res(portStub);
      }
    },
    failPortOpen: name => { openError = name; },
    failCloseSteps: names => { for (const n of names) closeFails.add(n); },
  };
}

// ---------- tiny test runner ----------

let passed = 0;
let failed = 0;
const failures = [];

function ok(name, cond, detail) {
  if (cond) {
    passed++;
    console.log("ok - " + name);
  } else {
    failed++;
    failures.push(name);
    console.log("NOT OK - " + name + (detail !== undefined ? " :: " + detail : ""));
  }
}

function eq(name, actual, expected) {
  const good = actual === expected;
  ok(name + (good ? "" : " (got " + JSON.stringify(actual) +
             ", want " + JSON.stringify(expected) + ")"), good);
}

async function test(name, fn) {
  console.log("# " + name);
  try {
    await fn();
  } catch (e) {
    failed++;
    failures.push(name + " (threw)");
    console.log("NOT OK - " + name + " :: threw " + (e && e.stack || e));
  }
}

const sleep = ms => new Promise(r => setTimeout(r, ms));

// A forced click on a button that must be a no-op (the mutual-exclusion
// guards in the click handlers).  Bounded by a timer: if a guard regresses
// and the click starts a real flow whose await never settles (a parked
// chooser), the timeout fails the assertion instead of hanging the whole
// run (review finding 3).
async function forcedClick(h, expr, ms = 3000) {
  let done = false;
  await Promise.race([
    Promise.resolve(h.run(expr)).then(() => { done = true; }),
    new Promise(r => setTimeout(r, ms)),
  ]);
  return done;
}

function exportReply(sites = ["GITHUB PW 3 C 16"]) {
  return ["PWCARD 1", SEED_LINE]
    .concat(sites.map(s => "SITE " + s))
    .concat(["OK EXPORT " + sites.length]).join("\n") + "\n";
}

function cardReply(rows = CARD_ROWS) {
  return rows.map((r, i) => "CARD " + (i + 1) + " " + r).join("\n")
    + "\nOK CARD\n";
}

// ---------- tests ----------

await test("serialization: second command while busy is rejected, not written", async () => {
  const h = makeHarness();
  await h.connect();
  h.call('$("btn-list").onclick()');
  await sleep(10);
  eq("busy while LIST pending", h.run("busy"), true);
  let busyErr = null;
  try { await h.run("sendLine('CARD')"); } catch (e) { busyErr = String(e.message || e); }
  ok("second command rejected while busy", busyErr !== null && busyErr.includes("上一条指令尚未完成"), busyErr);
  eq("only one command written", h.written().length, 1);
  eq("written line is the first command", h.written()[0], "LIST");
  h.inject("OK LIST 0\n");
  await h.drain();
  eq("settled after the reply", h.run("busy"), false);
  ok("list completed after the reply", h.logText().some(s => s.includes("共 0 个站点")));
});

await test("disconnect: in-flight request rejected and state cleared", async () => {
  const h = makeHarness();
  await h.connect();
  h.auto(exportReply());
  h.call('$("btn-export").onclick()');
  await h.drain();
  ok("lastCrc set after export", /^[0-9a-f]{2}$/.test(h.run("lastCrc") || ""), h.run("lastCrc"));
  ok("export box filled", h.el("export-out").value.startsWith("PWCARD 1"));
  ok("copy enabled after export", !h.el("btn-copy").disabled);

  // in-flight request + disconnect on another connection
  const h2 = makeHarness();
  await h2.connect();
  h2.call('$("btn-list").onclick()');
  await sleep(10);
  h2.deviceStub.gatt.disconnect();
  await h2.drain();
  eq("busy reset after disconnect", h2.run("busy"), false);
  ok("in-flight request rejected", h2.logText().some(s => s.includes("连接已断开")));

  // back to the first harness: everything from the old device is stale
  h.deviceStub.gatt.disconnect();
  eq("lastCrc cleared on disconnect", h.run("lastCrc"), null);
  eq("export box cleared on disconnect", h.el("export-out").value, "");
  eq("site list cleared on disconnect", h.run("sites.length"), 0);
  ok("export warning hidden on disconnect", !h.el("export-warn").classList.contains("show"));
  eq("state shows disconnected", h.el("state").textContent, "未连接");
  ok("copy disabled again", h.el("btn-copy").disabled);
  eq("device cleared", h.run("device"), null);
});

await test("OK LINK OPEN banner drops rows collected before it", async () => {
  const h = makeHarness();
  await h.connect();
  h.call('$("btn-list").onclick()');
  await sleep(10);
  h.inject("SITE STALE PW 3 C 8\nOK LINK OPEN\nLIST 1 A PW 1 A 4\nOK LIST 1\n");
  await h.drain();
  eq("stale row dropped at banner", h.run("sites.length"), 1);
  eq("fresh row parsed", h.run("sites[0].name"), "A");
  ok("no mismatch error from the banner", !h.logText().some(s => s.includes("应答与指令不符")));
});

await test("mismatched terminators are errors, not success", async () => {
  const h = makeHarness();
  await h.connect();
  // LIST answered by a leftover OK SEED
  h.call('$("btn-list").onclick()');
  await sleep(10);
  h.inject("OK SEED\n");
  await h.drain();
  ok("LIST wrong terminator detected", h.logText().some(s => s.includes("应答与指令不符")));
  // ADD answered by a leftover OK LIST 0
  h.el("site-name").value = "GITHUB";
  h.call('$("btn-add").onclick()');
  await sleep(10);
  h.inject("OK LIST 0\n");
  await h.drain();
  ok("ADD wrong echo detected", h.logText().filter(s => s.includes("应答与指令不符")).length >= 2);
  eq("failed ADD not mirrored", h.run("sites.length"), 0);
});

await test("export validation: bad CRC, count mismatch, illegal parameters", async () => {
  const badCrc = (parseInt(CRC, 16) ^ 0xff).toString(16).padStart(2, "0");

  const h1 = makeHarness();
  await h1.connect();
  h1.auto(["PWCARD 1", "SEED " + SEED_HEX + " " + badCrc,
           "SITE GITHUB PW 3 C 16", "OK EXPORT 1"].join("\n") + "\n");
  h1.call('$("btn-export").onclick()');
  await h1.drain();
  eq("bad CRC: export box stays empty", h1.el("export-out").value, "");
  ok("bad CRC reported", h1.logText().some(s => s.includes("不符")));
  ok("bad CRC: copy stays disabled", h1.el("btn-copy").disabled);

  const h2 = makeHarness();
  await h2.connect();
  h2.auto(["PWCARD 1", SEED_LINE, "SITE GITHUB PW 3 C 16", "OK EXPORT 2"].join("\n") + "\n");
  h2.call('$("btn-export").onclick()');
  await h2.drain();
  eq("count mismatch: export box stays empty", h2.el("export-out").value, "");
  ok("count mismatch reported", h2.logText().some(s => s.includes("导出不完整")));

  const h3 = makeHarness();
  await h3.connect();
  h3.auto(["PWCARD 1", SEED_LINE, "SITE GITHUB PW 9 C 16", "OK EXPORT 1"].join("\n") + "\n");
  h3.call('$("btn-export").onclick()');
  await h3.drain();
  eq("illegal parameter: export box stays empty", h3.el("export-out").value, "");
  ok("illegal parameter reported", h3.logText().some(s => s.includes("行号必须是 1-8")));
});

await test("restore: preflight picks SET for stored names, ERR stops with progress", async () => {
  const h = makeHarness();
  await h.connect();
  h.el("restore-in").value = ["PWCARD 1", SEED_LINE,
    "SITE github PW 3 c 16", "SITE gitlab PIN 8 J 6", "OK EXPORT 2"].join("\n") + "\n";
  h.auto("LIST 1 GITHUB PW 3 C 16\nOK LIST 1\n");   // preflight: GITHUB stored
  h.auto("OK SEED\n");
  h.auto("OK SET GITHUB\n");
  h.auto("ERR 站点已满\n");
  await h.call('$("btn-restore").onclick()');
  eq("stopped after the ERR: 4 commands written", h.written().length, 4);
  eq("preflight LIST sent first", h.written()[0], "LIST");
  ok("SEED sent second", h.written()[1].startsWith("SEED "));
  eq("stored name restored with SET", h.written()[2], "SET GITHUB PW 3 C 16");
  eq("new name restored with ADD", h.written()[3], "ADD GITLAB PIN 8 J 6");
  ok("overwrite announced", h.logText().some(s => s.includes("覆盖同名站点 GITHUB")));
  ok("seed OK hint shown", h.logText().some(s => s.includes("请在设备上按 OK 确认恢复种子")));
  ok("interrupted with progress and seed state",
     h.logText().some(s => s.includes("恢复中断：ERR 站点已满") &&
                         s.includes("已处理 1/2 个站点；种子已应用")));
  ok("seed masked in the log", h.logText().some(s => s.includes("SEED <已遮蔽>")));
  ok("no seed hex in the log", !h.logText().some(s => s.includes(SEED_HEX)));
});

await test("card: incomplete CARD never calls window.print()", async () => {
  const h = makeHarness();
  await h.connect();
  h.auto(cardReply(CARD_ROWS.slice(0, 7)));
  h.call('$("btn-card").onclick()');
  await h.drain();
  eq("no print for incomplete card", h.prints(), 0);
  ok("incompleteness reported", h.logText().some(s => s.includes("CARD 不完整")));
  h.auto(cardReply());
  h.call('$("btn-card").onclick()');
  await h.drain();
  ok("print called for complete card", h.prints() >= 1);
});

await test("card footer: CRC shown only when fresh", async () => {
  const h = makeHarness();
  await h.connect();
  h.auto(exportReply());
  h.call('$("btn-export").onclick()');
  await h.drain();
  h.auto(cardReply());
  h.call('$("btn-card").onclick()');
  await h.drain();
  ok("fresh CRC shown in the footer", h.el("print-area").innerHTML.includes("校验 " + CRC));

  // a SEED restore invalidates the previous export's CRC (M3)
  h.el("restore-in").value = ["PWCARD 1", SEED_LINE].join("\n") + "\n";
  h.auto("OK SEED\n");
  await h.call('$("btn-restore").onclick()');
  eq("lastCrc invalidated after seed change", h.run("lastCrc"), null);
  eq("export box invalidated after seed change", h.el("export-out").value, "");
  h.auto(cardReply());
  h.call('$("btn-card").onclick()');
  await h.drain();
  ok("footer omitted after seed change", !h.el("print-area").innerHTML.includes("校验"));
  ok("omission explained in the log", h.logText().some(s => s.includes("未显示页脚校验码")));
});

await test("seed masking: full line, truncated line, error echo", async () => {
  const h = makeHarness();
  eq("full seed line masked", h.run(`maskSeed("SEED ${SEED_HEX} ${CRC}")`),
     "SEED <已遮蔽> " + CRC);
  eq("truncated seed line masked", h.run('maskSeed("SEED 00112233445566")'),
     "SEED <已遮蔽>");
  const msg = h.run('(() => { try { checkSeed("aabbccddeeff0011223344556677889", null); return "NO_THROW"; } catch (e) { return e.message; } })()');
  ok("bad-seed error does not echo the hex", !msg.includes("aabbcc") && msg.includes("32 位"), msg);

  // an invalid backup fails before anything is sent, without leaking hex
  await h.connect();
  h.el("restore-in").value = "PWCARD 1\nSEED aabbccddeeff0011223344556677889\nOK EXPORT 0\n";
  await h.call('$("btn-restore").onclick()');
  eq("nothing sent on invalid backup", h.written().length, 0);
  const logs = h.logText().join("\n");
  ok("invalid backup reported", logs.includes("备份无效"));
  ok("invalid backup error carries no hex", !logs.includes("aabbcc"));
});

await test("site names containing <script> are escaped / rejected", async () => {
  const h = makeHarness();
  h.run('sites.push({ index: "1", name: "<script>alert(1)</script>", mode: "PW", row: 1, col: "A", len: 8 }); renderSites();');
  const table = h.el("sites-body").innerHTML;
  ok("script tag escaped in the table", table.includes("&lt;script&gt;") && !table.includes("<script>"), table.slice(0, 120));
  const parseMsg = h.run('(() => { try { parseListRow("LIST 1 <SCRIPT PW 1 A 4"); return "NO_THROW"; } catch (e) { return e.message; } })()');
  ok("device rows with illegal names are rejected", parseMsg !== "NO_THROW", parseMsg);
});

// ---------- v1.3: pairing wait around startNotifications ----------

await test("pairing wait: rejection logged, nothing written, auto recovery", async () => {
  const h = makeHarness({ encryptedAfter: 3 });   // first 3 attempts reject
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 5000");
  await h.connect();
  ok("rejection logged with error name and message",
     h.logText().some(s => s.includes("通知订阅被拒（链路未加密）") &&
                         s.includes("NetworkError") &&
                         s.includes("GATT encryption required") &&
                         s.includes("等待配对")),
     h.logText().join("\n"));
  eq("subscription attempted 3+1 times", h.subAttempts(), 4);
  eq("no bytes written to RX during the pairing wait",
     JSON.stringify(h.written()), JSON.stringify([]));
  eq("each rejection waits one retryMs, the first one included",
     JSON.stringify(h.waits()), JSON.stringify([5, 5, 5]));
  ok("retries logged", h.logText().some(s => s.includes("通知订阅重试第 1 次")));
  ok("connected after the link became encrypted",
     h.logText().some(s => s.includes("已连接 PWCARD-LINK")));
  eq("linkReady after recovery", h.run("linkReady"), true);
  eq("state back to 已连接", h.el("state").textContent, "已连接");

  // the command path works again; the LIST command is the first and only write
  h.auto("OK LIST 0\n");
  h.call('$("btn-list").onclick()');
  await h.drain();
  eq("first write is the LIST command",
     JSON.stringify(h.written()), JSON.stringify(["LIST"]));
  ok("LIST answered after recovery", h.logText().some(s => s.includes("共 0 个站点")));
});

await test("pairing timeout: gives up, disconnects, resets UI, logs guidance", async () => {
  const h = makeHarness({ encryptedAfter: Infinity });   // never becomes encrypted
  // wide 2 s window around the 30 ms mid-wait checks so a slow machine
  // cannot push the give-up past the checks; the test waits it out anyway
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 2000");
  const conn = h.connect();
  await sleep(30);   // deterministically inside the 2 s wait window
  let err = null;
  try { await h.run("sendLine('LIST')"); } catch (e) { err = e; }
  ok("sendLine rejected during the pairing wait",
     err !== null && String(err.message || err).includes("通知订阅尚未完成"),
     err && String(err.message || err));
  ok("nothing written to the device during the wait",
     h.written().length === 0, JSON.stringify(h.written()));
  ok("action buttons disabled during the wait",
     ["btn-list", "btn-export", "btn-card", "btn-add", "btn-set", "btn-del", "btn-restore"]
       .every(id => h.el(id).disabled));
  ok("copy button disabled during the wait", h.el("btn-copy").disabled);
  eq("state shows waiting for pairing", h.el("state").textContent, "等待配对…");

  await conn;   // resolve after the page gives up
  eq("gatt disconnected after timeout", h.deviceStub.gatt.connected, false);
  eq("device cleared after timeout", h.run("device"), null);
  eq("linkReady false after timeout", h.run("linkReady"), false);
  eq("state reset after timeout", h.el("state").textContent, "未连接");
  ok("guidance logged for Android and Windows",
     h.logText().some(s => s.includes("等待配对超时") &&
                         s.includes("配对提示") &&
                         s.includes("PWCARD-LINK")),
     h.logText().join("\n"));
  ok("failure reported through the existing failure path",
     h.logText().some(s => s.includes("连接失败") && s.includes("等待配对超时")));
  eq("nothing was ever written", h.written().length, 0);
});

await test("pairing wait: device drops mid-wait, old flow exits quietly", async () => {
  const h = makeHarness({ encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 3000");
  const conn = h.connect();
  await sleep(30);
  eq("state shows waiting before the drop", h.el("state").textContent, "等待配对…");
  h.deviceStub.gatt.disconnect();
  await conn;   // the abandoned flow must exit without waiting out its deadline
  eq("state back to 未连接 after the drop", h.el("state").textContent, "未连接");
  eq("device cleared after the drop", h.run("device"), null);
  eq("linkReady false after the drop", h.run("linkReady"), false);
  ok("disconnect announced", h.logText().some(s => s.includes("已断开")));
  ok("no timeout guidance after the drop", !h.logText().some(s => s.includes("等待配对超时")));
  ok("no 连接失败 line after the drop", !h.logText().some(s => s.includes("连接失败")));
  eq("connFails untouched by the drop", h.run("connFails"), 0);
  const c1 = h.subAttempts();
  await sleep(100);   // still inside the abandoned flow's old 3 s deadline
  eq("no subscription attempts after the drop", h.subAttempts(), c1);
  eq("gatt stays disconnected", h.deviceStub.gatt.connected, false);
});

await test("pairing wait: drop then quick reconnect, stale flow leaves the new link alone", async () => {
  const h = makeHarness({ encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 3000");
  const stale = h.connect();
  await sleep(30);                    // stale flow is inside its wait loop
  h.deviceStub.gatt.disconnect();     // generation bumps, state resets
  h.setEncryptedAfter(0);             // the reconnected link is already encrypted
  await stale;                        // stale flow exits quietly
  await h.connect();                  // reconnect on the same stub device
  ok("new link connected", h.logText().some(s => s.includes("已连接 PWCARD-LINK")));
  eq("state shows connected", h.el("state").textContent, "已连接");
  eq("linkReady for the new link", h.run("linkReady"), true);

  // still inside the stale flow's old deadline: if it kept looping it would
  // keep retrying on the old characteristic and eventually reach its catch,
  // which would log 连接失败 and disconnect device — now pointing at the
  // new link (W1)
  const c1 = h.subAttempts();
  await sleep(100);
  eq("stale flow stopped retrying", h.subAttempts(), c1);
  ok("stale flow logged no 连接失败", !h.logText().some(s => s.includes("连接失败")));
  ok("stale flow logged no timeout guidance",
     !h.logText().some(s => s.includes("等待配对超时")));
  eq("new link not disconnected by the stale flow", h.deviceStub.gatt.connected, true);

  h.auto("OK LIST 0\n");
  h.call('$("btn-list").onclick()');
  await h.drain();
  ok("LIST works on the new link", h.logText().some(s => s.includes("共 0 个站点")));
  eq("connFails still 0 after the stale flow is gone", h.run("connFails"), 0);
});

await test("pairing wait: NotSupportedError / NotFoundError fail fast without waiting", async () => {
  const h1 = makeHarness({ subError: "NotSupportedError" });
  await h1.connect();   // default PAIRING timing: must not wait out 20 s
  eq("NotSupportedError: single attempt, no retries", h1.subAttempts(), 1);
  ok("NotSupportedError reason explained",
     h1.logText().some(s => s.includes("NotSupportedError") && s.includes("重试无意义")));
  ok("NotSupportedError: no timeout guidance",
     !h1.logText().some(s => s.includes("等待配对超时")));
  ok("NotSupportedError reported via the failure path",
     h1.logText().some(s => s.includes("连接失败") && s.includes("NotSupportedError")));
  eq("NotSupportedError: gatt disconnected", h1.deviceStub.gatt.connected, false);
  eq("NotSupportedError: state reset", h1.el("state").textContent, "未连接");

  const h2 = makeHarness({ subError: "NotFoundError" });
  await h2.connect();
  eq("NotFoundError: single attempt, no retries", h2.subAttempts(), 1);
  ok("NotFoundError reported via the failure path",
     h2.logText().some(s => s.includes("连接失败") && s.includes("NotFoundError")));
});

await test("recovery hint: two consecutive connect failures suggest delete/re-pair", async () => {
  const h = makeHarness();
  h.setSvcError("NetworkError");
  await h.connect();   // failure 1
  ok("first failure logged", h.logText().some(s => s.includes("连接失败")));
  eq("no hint after a single failure", h.logText().filter(s => s.includes("已连续")).length, 0);

  await h.connect();   // failure 2
  ok("recovery hint after the second consecutive failure",
     h.logText().some(s => s.includes("已连续 2 次连接失败") &&
                         s.includes("蓝牙设置") && s.includes("删除") &&
                         s.includes("重新配对") &&
                         s.includes("设备存储重建或整机刷写")),
     h.logText().join("\n"));
  eq("failure counter at 2", h.run("connFails"), 2);

  // a successful connection clears the counter
  h.setSvcError(null);
  await h.connect();
  ok("connected after the stub error cleared", h.logText().some(s => s.includes("已连接 PWCARD-LINK")));
  eq("counter cleared by the successful connection", h.run("connFails"), 0);

  // one failure after a success starts from 1 again: no new hint
  const hintsBefore = h.logText().filter(s => s.includes("已连续")).length;
  h.deviceStub.gatt.disconnect();   // clear device so the next click reconnects
  h.setSvcError("NetworkError");
  await h.connect();
  eq("counter back to 1 after one failure", h.run("connFails"), 1);
  eq("no new hint after that single failure",
     h.logText().filter(s => s.includes("已连续")).length, hintsBefore);
});

await test("cancelling the device chooser is not counted as a connect failure", async () => {
  const h = makeHarness({ reqError: "NotFoundError" });
  await h.connect();   // chooser cancelled
  ok("cancel still logged as a connect failure line",
     h.logText().some(s => s.includes("连接失败") && s.includes("User cancelled")));
  eq("no recovery hint after one cancel", h.logText().filter(s => s.includes("已连续")).length, 0);

  await h.connect();   // cancelled again
  eq("no recovery hint after two cancels", h.logText().filter(s => s.includes("已连续")).length, 0);
  eq("cancels do not enter the failure counter", h.run("connFails"), 0);
});

// ---------- Web Serial (data-wire) transport ----------

await test("serial: button only shows when navigator.serial exists", async () => {
  const h = makeHarness({ serial: false });
  eq("btn-serial hidden without navigator.serial", h.el("btn-serial").hidden, true);
  eq("bluetooth button label renamed", h.el("btn-connect").textContent, "蓝牙连接");
  eq("no reorder without serial support", h.el("btn-connect").beforeArg, undefined);
  const h2 = makeHarness();
  eq("btn-serial shown with navigator.serial", h2.el("btn-serial").hidden, false);
  eq("btn-serial label", h2.el("btn-serial").textContent, "数据线连接");
  eq("serial button placed before the bluetooth button",
     h2.el("btn-connect").beforeArg, "btn-serial");
});

await test("serial: connect, one write per line, firmware logs dropped", async () => {
  const h = makeHarness();
  await h.connectSerial();
  eq("requestPort called once", h.serialReqPortCalls(), 1);
  eq("port opened at 115200", h.serialBaud(), 115200);
  eq("button says 断开数据线 while connected", h.el("btn-serial").textContent, "断开数据线");
  eq("state shows the serial link", h.el("state").textContent, "已连接（数据线）");
  ok("serial connect announced",
     h.logText().some(s => s.includes("已通过数据线连接，可以发送指令")));
  eq("bluetooth button disabled while serial is connected",
     h.el("btn-connect").disabled, true);

  h.call('$("btn-list").onclick()');
  await sleep(10);
  eq("exactly one write carrying the whole line",
     JSON.stringify(h.serialWrites()), JSON.stringify(["LIST\n"]));

  h.serialPush("I (123) pwcard: x\nLIST 1 GITHUB PW 3 C 16\nOK LIST 1\n");
  await h.drain();
  eq("site row parsed", h.run("sites.length"), 1);
  eq("site name", h.run("sites[0].name"), "GITHUB");
  ok("list answered", h.logText().some(s => s.includes("共 1 个站点")));
  ok("firmware log line dropped before the panel",
     !h.logText().some(s => s.includes("I (123) pwcard")));
  ok("data lines still logged", h.logText().some(s => s.includes("← LIST 1 GITHUB")));

  // 中文应答被分片切开（多字节字符跨块）仍能正确拼行
  h.el("site-name").value = "GITHUB";
  h.call('$("btn-add").onclick()');
  await sleep(10);
  const reply = new TextEncoder().encode("ERR 名称重复\n");
  h.serialPush(reply.subarray(0, 8), reply.subarray(8));
  await h.drain();
  ok("multibyte reply split across chunks stays intact",
     h.logText().some(s => s.includes("ERR 名称重复")));
});

await test("serial: OK LINK OPEN banner drops rows collected before it", async () => {
  const h = makeHarness();
  await h.connectSerial();
  h.call('$("btn-list").onclick()');
  await sleep(10);
  h.serialPush("SITE STALE PW 3 C 8\nOK LINK OPEN\nLIST 1 A PW 1 A 4\nOK LIST 1\n");
  await h.drain();
  eq("stale row dropped at the banner", h.run("sites.length"), 1);
  eq("fresh row parsed", h.run("sites[0].name"), "A");
  ok("no mismatch error from the banner", !h.logText().some(s => s.includes("应答与指令不符")));
});

await test("serial: active disconnect drops RTS then DTR, closes, resets UI", async () => {
  const h = makeHarness();
  await h.connectSerial();
  h.call('$("btn-list").onclick()');
  await sleep(10);   // LIST is pending
  await h.connectSerial();   // clicking the connected button disconnects
  await h.drain();
  eq("signals in the safe order: RTS first, then DTR",
     JSON.stringify(h.serialSignals()),
     JSON.stringify([{ requestToSend: false }, { dataTerminalReady: false }]));
  eq("port closed", h.serialClosed(), true);
  eq("internal teardown order: cancel, reader release, writer close/release, RTS, DTR, close",
     JSON.stringify(h.serialOps()),
     JSON.stringify(["cancel", "readerRelease", "writerClose", "writerRelease",
                     "rts", "dtr", "close"]));
  ok("in-flight request settled as failed",
     h.logText().some(s => s.includes("连接已断开")));
  ok("disconnect announced", h.logText().some(s => s.includes("已断开")));
  eq("state reset", h.el("state").textContent, "未连接");
  eq("action buttons disabled again", h.el("btn-list").disabled, true);
  ok("site list hidden", h.el("sites-wrap").hidden);
  eq("button back to 数据线连接", h.el("btn-serial").textContent, "数据线连接");
  eq("bluetooth button re-enabled", h.el("btn-connect").disabled, false);
});

await test("serial: device drop (read done or read error) cleans up", async () => {
  const h = makeHarness();
  await h.connectSerial();
  h.serialDrop();
  await h.drain();
  ok("drop announced", h.logText().some(s => s.includes("已断开")));
  eq("state reset after the drop", h.el("state").textContent, "未连接");
  eq("action buttons disabled after the drop", h.el("btn-list").disabled, true);
  eq("port closed after the drop", h.serialClosed(), true);
  ok("no 连接失败 after the drop", !h.logText().some(s => s.includes("连接失败")));
  eq("drop does not count as a failure", h.run("connFails"), 0);

  // the read throwing instead of resolving done cleans up the same way
  const h2 = makeHarness();
  await h2.connectSerial();
  h2.serialFail(new Error("device gone"));
  await h2.drain();
  ok("read error also announces the drop", h2.logText().some(s => s.includes("已断开")));
  ok("read error logs no 连接失败", !h2.logText().some(s => s.includes("连接失败")));
  eq("read error does not count either", h2.run("connFails"), 0);
});

await test("serial: transports are mutually exclusive", async () => {
  const h = makeHarness();
  await h.connect();
  eq("serial disabled while bluetooth is connected", h.el("btn-serial").disabled, true);
  h.deviceStub.gatt.disconnect();
  eq("serial enabled again after bluetooth drops", h.el("btn-serial").disabled, false);
  await h.connectSerial();
  eq("bluetooth disabled while serial is connected", h.el("btn-connect").disabled, true);
  await h.connectSerial();   // clicking the connected button disconnects
  await h.drain();
  eq("bluetooth enabled again after serial drops", h.el("btn-connect").disabled, false);
});

await test("serial: cancelling the port chooser is not a failure", async () => {
  const h = makeHarness();
  h.setReqPortError("NotFoundError");
  await h.connectSerial();
  ok("cancel announced", h.logText().some(s => s.includes("已取消选择串口")));
  eq("no recovery hint after a cancel", h.logText().filter(s => s.includes("已连续")).length, 0);
  ok("no failure line for a cancel", !h.logText().some(s => s.includes("数据线连接失败")));
  eq("chooser cancel does not count", h.run("connFails"), 0);
  eq("state stays 未连接", h.el("state").textContent, "未连接");
  eq("port never opened", h.serialBaud(), null);
});

await test("recovery hint is not re-announced by later chooser cancels", async () => {
  const h = makeHarness();
  h.setSvcError("NetworkError");
  await h.connect();   // failure 1
  await h.connect();   // failure 2 -> hint
  eq("hint shown after two real failures",
     h.logText().filter(s => s.includes("已连续")).length, 1);
  h.setReqError("NotFoundError");
  await h.connect();   // cancelled chooser: must not re-announce
  eq("cancel does not re-announce the hint",
     h.logText().filter(s => s.includes("已连续")).length, 1);
});

await test("connecting flag: both connect buttons disabled while a chooser is open", async () => {
  // bluetooth chooser pending: both buttons disabled, cancel restores
  const h = makeHarness();
  h.pendRequestDevice();
  const conn = h.connect();
  await sleep(10);
  eq("serial disabled while the bluetooth chooser is open", h.el("btn-serial").disabled, true);
  eq("bluetooth disabled while its own chooser is open", h.el("btn-connect").disabled, true);
  h.releaseRequestDevice(true);   // user cancels
  await conn;
  eq("state 未连接 after the cancel", h.el("state").textContent, "未连接");
  eq("serial re-enabled after the cancel", h.el("btn-serial").disabled, false);
  eq("bluetooth re-enabled after the cancel", h.el("btn-connect").disabled, false);

  // bluetooth chooser pending, released with the device: success restores
  const h2 = makeHarness();
  h2.pendRequestDevice();
  const conn2 = h2.connect();
  await sleep(10);
  ok("buttons still disabled while pending (2nd)", h2.el("btn-connect").disabled && h2.el("btn-serial").disabled);
  h2.releaseRequestDevice(false);
  await conn2;
  eq("connected after release", h2.run("linkReady"), true);
  eq("serial disabled by the link itself", h2.el("btn-serial").disabled, true);
  eq("own button shows 断开", h2.el("btn-connect").textContent, "断开");

  // serial chooser pending: both buttons disabled, success restores
  const h3 = makeHarness();
  h3.pendRequestPort();
  const conn3 = h3.connectSerial();
  await sleep(10);
  eq("bluetooth disabled while the serial chooser is open", h3.el("btn-connect").disabled, true);
  eq("serial disabled while its own chooser is open", h3.el("btn-serial").disabled, true);
  h3.releaseRequestPort(false);
  await conn3;
  eq("serial connected after release", h3.el("state").textContent, "已连接（数据线）");
  eq("bluetooth disabled by the link itself", h3.el("btn-connect").disabled, true);
  eq("own button shows 断开数据线", h3.el("btn-serial").textContent, "断开数据线");

  // serial chooser pending, cancelled: both re-enabled
  const h4 = makeHarness();
  h4.pendRequestPort();
  const conn4 = h4.connectSerial();
  await sleep(10);
  h4.releaseRequestPort(true);
  await conn4;
  eq("state 未连接 after the serial cancel", h4.el("state").textContent, "未连接");
  eq("bluetooth re-enabled after the serial cancel", h4.el("btn-connect").disabled, false);
  eq("serial re-enabled after the serial cancel", h4.el("btn-serial").disabled, false);
});

await test("serial read loop ignores the bluetooth connection generation", async () => {
  const h = makeHarness();
  await h.connectSerial();
  h.run("connGen++");   // the bluetooth generation changing mid-link must not kill the loop
  h.call('$("btn-list").onclick()');
  await sleep(10);
  h.serialPush("LIST 1 GITHUB PW 3 C 16\nOK LIST 1\n");
  await h.drain();
  ok("serial link still answers after a gen bump",
     h.logText().some(s => s.includes("共 1 个站点")));
  eq("still shows the serial link", h.el("state").textContent, "已连接（数据线）");
  // a real drop still runs the full teardown
  h.serialDrop();
  await h.drain();
  ok("drop still announces", h.logText().some(s => s.includes("已断开")));
  eq("state reset after the drop", h.el("state").textContent, "未连接");
  eq("port closed after the drop", h.serialClosed(), true);
});

await test("serial: open failures (any error name) carry the occupied-port hint", async () => {
  for (const name of ["NetworkError", "NotFoundError"]) {
    const h = makeHarness();
    h.failPortOpen(name);
    await h.connectSerial();
    ok(name + ": failure logged with the occupied-port hint",
       h.logText().some(s => s.includes("数据线连接失败") &&
                           s.includes("端口可能被其他程序占用") &&
                           s.includes(name)));
    ok(name + ": not reported as a cancel",
       !h.logText().some(s => s.includes("已取消选择串口")));
    eq(name + ": cleanup drops RTS first, then DTR",
       JSON.stringify(h.serialSignals()),
       JSON.stringify([{ requestToSend: false }, { dataTerminalReady: false }]));
    eq(name + ": port closed by the cleanup", h.serialClosed(), true);
    eq(name + ": state reset", h.el("state").textContent, "未连接");
  }
});

await test("serial: cleanup tolerates every step throwing", async () => {
  // only the first step fails: the remaining steps must still run
  const h = makeHarness();
  await h.connectSerial();
  h.failCloseSteps(["writerClose"]);
  await h.connectSerial();   // active disconnect
  await h.drain();
  eq("RTS and DTR still dropped after writer.close failed",
     JSON.stringify(h.serialSignals()),
     JSON.stringify([{ requestToSend: false }, { dataTerminalReady: false }]));
  eq("port still closed", h.serialClosed(), true);
  eq("state reset despite the cleanup error", h.el("state").textContent, "未连接");

  // every step fails: each one is still attempted, the UI still resets
  const h2 = makeHarness();
  await h2.connectSerial();
  h2.failCloseSteps(["writerClose", "rts", "dtr", "close"]);
  await h2.connectSerial();
  await h2.drain();
  eq("port.close still attempted", h2.serialCloseAttempts(), 1);
  eq("all teardown steps attempted in order",
     JSON.stringify(h2.serialOps()),
     JSON.stringify(["cancel", "readerRelease", "writerClose", "writerRelease",
                     "rts", "dtr", "close"]));
  eq("state reset when everything throws", h2.el("state").textContent, "未连接");
  ok("action buttons disabled when everything throws", h2.el("btn-list").disabled);
});

await test("serial: OK LINK CLOSE disables commands until the page reopens", async () => {
  const h = makeHarness();
  await h.connectSerial();
  h.serialPush("OK LINK CLOSE\n");
  await h.drain();
  eq("state after the device left the link page", h.el("state").textContent,
     "设备已退出电脑联机页，请在设备上重新进入");
  eq("action buttons disabled after LINK CLOSE", h.el("btn-list").disabled, true);
  ok("LINK CLOSE still logged", h.logText().some(s => s.includes("← OK LINK CLOSE")));

  h.serialPush("OK LINK OPEN\n");
  await h.drain();
  eq("state restored after reopening", h.el("state").textContent, "已连接（数据线）");
  eq("action buttons enabled again", h.el("btn-list").disabled, false);

  // a full command still round-trips after reopening
  h.call('$("btn-list").onclick()');
  await sleep(10);
  h.serialPush("OK LIST 0\n");
  await h.drain();
  ok("LIST works again after reopening", h.logText().some(s => s.includes("共 0 个站点")));
});

await test("serial connect clears the bluetooth failure counter", async () => {
  const h = makeHarness();
  h.setSvcError("NetworkError");
  await h.connect();   // failure 1
  await h.connect();   // failure 2
  eq("counter at 2 after two bluetooth failures", h.run("connFails"), 2);
  h.deviceStub.gatt.disconnect();   // free the serial button
  await h.connectSerial();
  eq("serial connect cleared the counter", h.run("connFails"), 0);
});

await test("serial: open asks for unasserted DTR/RTS, honored or not", async () => {
  const h = makeHarness();
  await h.connectSerial();
  eq("open options carry baudRate and both signal members",
     JSON.stringify(h.serialOpenOpts()),
     JSON.stringify({ baudRate: 115200, dataTerminalReady: false, requestToSend: false }));

  // a browser that ignores the signal members still works end to end and
  // the active-disconnect fallback (RTS -> DTR -> close) stays in place
  const h2 = makeHarness({ ignoreOpenOptions: true });
  await h2.connectSerial();
  eq("ignoring browser: only baudRate honored",
     JSON.stringify(h2.serialOpenOpts()),
     JSON.stringify({ baudRate: 115200 }));
  h2.serialDrop();
  await h2.drain();
  eq("fallback teardown still drops RTS then DTR",
     JSON.stringify(h2.serialSignals()),
     JSON.stringify([{ requestToSend: false }, { dataTerminalReady: false }]));
  eq("fallback teardown still closes", h2.serialClosed(), true);
});

await test("serial: OK LINK CLOSE invalidates session data, reopening restores", async () => {
  const h = makeHarness();
  await h.connectSerial();
  // a LIST renders the site table, an export fills the box and captures the crc
  h.call('$("btn-list").onclick()');
  await sleep(10);
  h.serialPush("LIST 1 GITHUB PW 3 C 16\nOK LIST 1\n");
  await h.drain();
  ok("site list visible after LIST", !h.el("sites-wrap").hidden);
  h.serialPush(exportReply());
  h.call('$("btn-export").onclick()');
  await h.drain();
  ok("export box filled", h.el("export-out").value.startsWith("PWCARD 1"));
  ok("copy enabled after export", !h.el("btn-copy").disabled);
  ok("crc captured", /^[0-9a-f]{2}$/.test(h.run("lastCrc") || ""));

  h.serialPush("OK LINK CLOSE\n");
  await h.drain();
  eq("crc invalidated on LINK CLOSE", h.run("lastCrc"), null);
  eq("export box cleared on LINK CLOSE", h.el("export-out").value, "");
  ok("site list hidden on LINK CLOSE", h.el("sites-wrap").hidden);
  eq("site mirror cleared on LINK CLOSE", h.run("sites.length"), 0);
  eq("site mirror marked incomplete on LINK CLOSE", h.run("sitesComplete"), false);
  ok("copy disabled on LINK CLOSE", h.el("btn-copy").disabled);

  h.serialPush("OK LINK OPEN\n");
  await h.drain();
  eq("link ready again after reopening", h.el("state").textContent, "已连接（数据线）");
  // CARD without a fresh export: no footer, and the omission is explained
  h.call('$("btn-card").onclick()');
  await sleep(10);
  h.serialPush(cardReply());
  await h.drain();
  ok("print still called", h.prints() >= 1);
  ok("no footer without a fresh crc", !h.el("print-area").innerHTML.includes("校验"));
  ok("omission explained", h.logText().some(s => s.includes("未显示页脚校验码")));
});

await test("during the pairing wait the disconnect button aborts the wait", async () => {
  const h = makeHarness({ encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  const conn = h.connect();
  await sleep(30);
  eq("waiting for pairing", h.el("state").textContent, "等待配对…");
  eq("disconnect button clickable during the wait", h.el("btn-connect").disabled, false);
  const c1 = h.subAttempts();
  h.call('$("btn-connect").onclick()');   // 点「断开」中止等待
  await conn;
  eq("wait aborted, state reset", h.el("state").textContent, "未连接");
  ok("no timeout guidance after the abort", !h.logText().some(s => s.includes("等待配对超时")));
  ok("no 连接失败 after the abort", !h.logText().some(s => s.includes("连接失败")));
  await sleep(50);
  eq("no retries after the abort", h.subAttempts(), c1);
});

await test("an aborted old flow does not clear the new flow's connecting flag", async () => {
  const h = makeHarness({ encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  h.pendRequestDevice();
  const stale = h.connect();          // parks at requestDevice, holds connecting
  h.releaseRequestDevice(false);      // device arrives: old flow enters the pairing wait
  await sleep(30);
  eq("old flow in the pairing wait", h.el("state").textContent, "等待配对…");
  eq("old flow already released the flag", h.run("connecting"), false);

  // a new serial flow starts while the old wait is still alive
  h.pendRequestPort();
  const fresh = h.connectSerial();
  await sleep(10);
  eq("new flow holds connecting", h.run("connecting"), true);

  // aborting the old wait must not wipe the new flow's flag
  h.deviceStub.gatt.disconnect();
  await sleep(30);                    // old flow exits (gen bumped), finally runs
  ok("old flow exited quietly", !h.logText().some(s => s.includes("连接失败")));
  eq("new flow still holds connecting", h.run("connecting"), true);
  eq("buttons still disabled by the new flow", h.el("btn-connect").disabled, true);

  h.releaseRequestPort(true);         // cancel the new flow; it clears its own flag
  await fresh;
  eq("flag cleared by its own flow", h.run("connecting"), false);
  eq("state reset", h.el("state").textContent, "未连接");
});

await test("serial: a resend after LINK CLOSE uses the serial wording", async () => {
  const h = makeHarness();
  await h.connectSerial();
  h.call('sendWithBusyRetry("LIST", 15000).catch(e => log(friendly(e), 1))');
  await sleep(10);                    // first LIST is out, waiting for its reply
  h.serialPush("ERR 忙\n");           // busy: the page waits 1 s and resends
  await sleep(30);
  h.serialPush("OK LINK CLOSE\n");    // the device leaves the link page mid-wait
  await h.drain();
  await sleep(1200);                  // let the 1 s busy wait and the resend elapse
  ok("resend failed with the serial wording",
     h.logText().some(s => s.includes("设备已退出电脑联机页，请在设备上重新进入后重试")));
  ok("no bluetooth wording on the serial path",
     !h.logText().some(s => s.includes("等待配对中")));
  eq("no write after the link page closed",
     JSON.stringify(h.serialWrites()), JSON.stringify(["LIST\n"]));
  eq("state reflects the closed link page", h.el("state").textContent,
     "设备已退出电脑联机页，请在设备上重新进入");
});

await test("serial: writer.close that never settles is bounded by a timeout", async () => {
  const h = makeHarness();
  await h.connectSerial();
  h.pendWriterClose();                // writer.close never resolves
  const t0 = Date.now();
  /* watchdog: if the bound regresses the disconnect would hang forever,
   * which must show up as a failure and not as a stalled run */
  let finished = false;
  await Promise.race([
    h.connectSerial().then(() => { finished = true; }),   // active disconnect
    new Promise(r => setTimeout(r, 3000)),
  ]);
  await h.drain();
  const waited = Date.now() - t0;
  ok("disconnect finished without hanging", finished);
  ok("teardown still completed", h.el("state").textContent === "未连接");
  eq("RTS and DTR dropped after the timeout",
     JSON.stringify(h.serialSignals()),
     JSON.stringify([{ requestToSend: false }, { dataTerminalReady: false }]));
  eq("port closed after the timeout", h.serialClosed(), true);
  ok("the wait was bounded (~1 s, not forever)", waited < 3000);
});

// ---------- windows: in-page two-step confirm instead of a sync dialog ----------

const WIN_UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) Chrome/120";

await test("windows: first click only shows the hint bar, requestDevice is not called", async () => {
  const h = makeHarness({ userAgent: WIN_UA });
  ok("resident hint visible while disconnected", !h.el("bt-hint").hidden);
  await h.connect();   // first click, the page has never connected
  eq("requestDevice never called on the gate", h.deviceRequests(), 0);
  eq("no subscription attempts", h.subAttempts(), 0);
  ok("hint bar shown", !h.el("pair-hint").hidden);
  ok("hint bar carries the go button", (() => {
    const m = /<div id="pair-hint"[^>]*>([\s\S]*?)<\/div>/.exec(html);
    return !!m && /<button id="btn-bt-go">已配对，继续连接<\/button>/.test(m[1]);
  })());
  ok("go button clickable at the gate", !h.el("btn-bt-go").disabled);
  ok("gate hint logged",
     h.logText().some(s => s.includes("Windows 上的蓝牙需要先在系统设置里配对 PWCARD-LINK") &&
                         s.includes("已配对，继续连接")));
  ok("no failure lines on the gate path",
     !h.logText().some(s => s.startsWith("连接失败") || s.includes("已连续")));
  eq("state stays 未连接", h.el("state").textContent, "未连接");
  ok("both connect buttons stay enabled",
     !h.el("btn-connect").disabled && !h.el("btn-serial").disabled);
  eq("connecting untouched by the gate", h.run("connecting"), false);
  eq("gate does not count as a failure", h.run("connFails"), 0);
  eq("gate latched only by a success", h.run("btConfirmed"), false);
});

await test("windows: 已配对，继续连接 starts the chooser synchronously and connects", async () => {
  const h = makeHarness({ userAgent: WIN_UA });
  await h.connect();   // gate: hint bar only
  eq("chooser not opened by the gate", h.deviceRequests(), 0);
  const click = h.run('$("btn-bt-go").onclick()');
  eq("requestDevice already invoked inside the click handler",
     h.deviceRequests(), 1);
  await click;
  ok("connected after the second click",
     h.logText().some(s => s.includes("已连接 PWCARD-LINK")));
  eq("state shows 已连接", h.el("state").textContent, "已连接");
  ok("hint bar hidden after the success", h.el("pair-hint").hidden);
  eq("gate latched after the success", h.run("btConfirmed"), true);
  ok("resident hint hidden while connected", h.el("bt-hint").hidden);
});

await test("windows: after one success the gate is skipped on reconnect", async () => {
  const h = makeHarness({ userAgent: WIN_UA });
  await h.connect();   // gate
  ok("hint bar shown by the gate", !h.el("pair-hint").hidden);
  await h.go();        // second step connects
  ok("first connection established",
     h.logText().some(s => s.includes("已连接 PWCARD-LINK")));
  await h.connect();   // connected: this click is 断开
  eq("state reset after the disconnect", h.el("state").textContent, "未连接");
  const before = h.deviceRequests();
  await h.connect();   // must go straight into the flow now
  eq("requestDevice called once more without the gate", h.deviceRequests(), before + 1);
  ok("reconnected",
     h.logText().filter(s => s.includes("已连接 PWCARD-LINK")).length >= 2);
  ok("hint bar stayed hidden on the reconnect", h.el("pair-hint").hidden);
  h.deviceStub.gatt.disconnect();
  ok("resident hint back after disconnect", !h.el("bt-hint").hidden);
});

await test("windows: refusal keeps one attempt per go, gate re-arms the hint bar", async () => {
  const h = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 5000");
  await h.connect();   // gate
  await h.go();        // requestDevice once, subscription refused once
  eq("subscription tried exactly once", h.subAttempts(), 1);
  eq("requestDevice called exactly once", h.deviceRequests(), 1);
  ok("windows guidance logged with the forgotten-pairing case",
     h.logText().some(s => s.includes("Windows 无法从网页发起配对") &&
                         s.includes("已配对，继续连接") &&
                         s.includes("删除") && s.includes("重新配对")));
  ok("no 连接失败 line on the refusal path",
     !h.logText().some(s => s.startsWith("连接失败")));
  ok("hint bar shown", !h.el("pair-hint").hidden);
  ok("shown hint bar carries the forgotten-pairing wording",
     (() => {
       const m = /<div id="pair-hint"[^>]*>([\s\S]*?)<\/div>/.exec(html);
       return !!m && m[1].includes("删除") && m[1].includes("重新配对");
     })());
  eq("gatt disconnected", h.deviceStub.gatt.connected, false);
  eq("state reset", h.el("state").textContent, "未连接");
  eq("not counted as a failure", h.run("connFails"), 0);
  ok("no timeout guidance on the windows path",
     !h.logText().some(s => s.includes("等待配对超时")));
  ok("no retries logged on the windows path",
     !h.logText().some(s => s.includes("通知订阅重试第 1 次")));

  // clicking 蓝牙连接 again must not touch requestDevice: only the hint bar again
  const before = h.deviceRequests();
  const subsBefore = h.subAttempts();
  await h.connect();
  eq("no new requestDevice on a gated click", h.deviceRequests(), before);
  eq("no new subscription attempts on a gated click", h.subAttempts(), subsBefore);
  ok("hint bar shown again by the gate", !h.el("pair-hint").hidden);
  ok("still no failure accounting",
     !h.logText().some(s => s.startsWith("连接失败")) && h.run("connFails") === 0);

  // only the go button starts another (single-attempt) try
  await h.go();
  eq("second go issues exactly one more requestDevice", h.deviceRequests(), before + 1);
  eq("second go tries the subscription exactly once more", h.subAttempts(), subsBefore + 1);
  eq("still not counted", h.run("connFails"), 0);
  eq("no recovery hint on the refusal path",
     h.logText().filter(s => s.includes("已连续")).length, 0);
  ok("hint bar still visible", !h.el("pair-hint").hidden);
});

await test("windows: the go button is disabled in every conflicting state", async () => {
  const h = makeHarness({ userAgent: WIN_UA });
  await h.connect();          // gate: hint bar up
  h.pendRequestDevice();
  const conn = h.go();        // flow starts, chooser parks (connecting)
  await sleep(10);
  eq("go disabled while the flow is connecting", h.el("btn-bt-go").disabled, true);
  ok("forced click while connecting stays bounded (no hang when the guard regresses)",
     await forcedClick(h, '$("btn-bt-go").onclick()'));   // a no-op
  eq("forced click while connecting adds no requestDevice", h.deviceRequests(), 1);
  h.releaseRequestDevice(false);
  await conn;
  eq("connected after release", h.run("linkReady"), true);
  eq("go disabled while bluetooth is connected", h.el("btn-bt-go").disabled, true);
  ok("forced click while connected stays bounded",
     await forcedClick(h, '$("btn-bt-go").onclick()'));   // a no-op
  eq("forced click while connected adds no requestDevice", h.deviceRequests(), 1);
  eq("still connected after the forced click", h.deviceStub.gatt.connected, true);

  // serial connected: go disabled, hint bar hidden by the serial success
  h.deviceStub.gatt.disconnect();   // free the serial button
  const h2 = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity });
  await h2.connect();           // gate shows the hint bar
  ok("hint bar up before the serial connect", !h2.el("pair-hint").hidden);
  await h2.connectSerial();     // the data wire connects instead
  ok("hint bar hidden after the serial success", h2.el("pair-hint").hidden);
  eq("go disabled while serial is connected", h2.el("btn-bt-go").disabled, true);
  const before = h2.deviceRequests();
  ok("forced click while serial is connected stays bounded",
     await forcedClick(h2, '$("btn-bt-go").onclick()'));   // a no-op
  eq("forced click while serial is connected adds no requestDevice",
     h2.deviceRequests(), before);
  eq("serial still connected", h2.el("state").textContent, "已连接（数据线）");
});

await test("windows: real failures after a refusal still count toward the recovery hint", async () => {
  const h = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity });
  await h.connect();   // gate
  await h.go();        // refusal: single attempt, no count
  eq("refusal not counted", h.run("connFails"), 0);
  ok("no 连接失败 line for the refusal",
     !h.logText().some(s => s.startsWith("连接失败")));

  // two real failures afterwards: make gatt.connect throw
  h.deviceStub.gatt.connect = async () => { throw new Error("gatt connect failed"); };
  await h.connect();   // gate again (the refusal left btConfirmed false)
  await h.go();        // real failure 1
  ok("real failure logged",
     h.logText().some(s => s.startsWith("连接失败") && s.includes("gatt connect failed")));
  eq("real failure counted once", h.run("connFails"), 1);
  eq("no hint after a single real failure",
     h.logText().filter(s => s.includes("已连续")).length, 0);

  await h.connect();   // gate
  await h.go();        // real failure 2
  ok("recovery hint after the second real failure",
     h.logText().some(s => s.includes("已连续 2 次连接失败") && s.includes("重新配对")));
  eq("counter at 2 after two real failures", h.run("connFails"), 2);
});

await test("windows: cancelling the chooser keeps the hint bar and the gate usable", async () => {
  const h = makeHarness({ userAgent: WIN_UA });
  await h.connect();          // gate: hint bar only
  h.pendRequestDevice();
  const conn = h.go();        // the go button opens the chooser, it parks
  await sleep(10);
  h.releaseRequestDevice(true);   // user cancels the chooser
  await conn;
  ok("hint bar still shown after the cancel", !h.el("pair-hint").hidden);
  eq("connecting cleared after the cancel", h.run("connecting"), false);
  ok("bluetooth and serial buttons clickable again",
     !h.el("btn-connect").disabled && !h.el("btn-serial").disabled);
  ok("go button clickable again", !h.el("btn-bt-go").disabled);
  ok("no 已连续 failure log after the cancel",
     !h.logText().some(s => s.includes("已连续")));
  eq("cancel not counted", h.run("connFails"), 0);
  eq("gate not latched by the cancel", h.run("btConfirmed"), false);
  await h.go();               // retry through the two-step confirm
  ok("connected on the retry after the cancel",
     h.logText().some(s => s.includes("已连接 PWCARD-LINK")));
  ok("hint bar hidden after the retry connects", h.el("pair-hint").hidden);
  eq("gate latched by the success", h.run("btConfirmed"), true);
});

await test("windows: after a confirmed connection a refusal goes direct and still stops after one try", async () => {
  const h = makeHarness({ userAgent: WIN_UA });
  await h.connect();   // gate
  await h.go();        // first success latches the gate
  ok("first connection established",
     h.logText().some(s => s.includes("已连接 PWCARD-LINK")));
  eq("gate latched by the success", h.run("btConfirmed"), true);
  await h.connect();   // this click is 断开
  eq("disconnected again", h.el("state").textContent, "未连接");

  h.setEncryptedAfter(Infinity);   // the next link is not encrypted
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 5000");
  const reqs = h.deviceRequests();
  const subs = h.subAttempts();
  const click = h.run('$("btn-connect").onclick()');   // no gate: straight in
  eq("requestDevice issued without the hint-bar detour", h.deviceRequests(), reqs + 1);
  ok("hint bar not shown by the direct start", h.el("pair-hint").hidden);
  await click;
  eq("subscription tried exactly once", h.subAttempts(), subs + 1);
  ok("hint bar shown after the refusal", !h.el("pair-hint").hidden);
  eq("refusal not counted", h.run("connFails"), 0);
  ok("no 连接失败 line on the refusal path",
     !h.logText().some(s => s.startsWith("连接失败")));
  eq("state reset after the refusal", h.el("state").textContent, "未连接");
  ok("no retries on the windows refusal path",
     !h.logText().some(s => s.includes("通知订阅重试第 1 次")));
});

await test("windows: a serial connect and disconnect does not latch the bluetooth gate", async () => {
  const h = makeHarness({ userAgent: WIN_UA });
  await h.connect();        // gate: hint bar up, btConfirmed false
  await h.connectSerial();  // the data wire connects instead
  eq("serial link up", h.el("state").textContent, "已连接（数据线）");
  ok("serial success hid the hint bar", h.el("pair-hint").hidden);
  await h.connectSerial();  // active serial disconnect
  await h.drain();
  eq("serial link down again", h.el("state").textContent, "未连接");
  eq("serial round trip did not latch the gate", h.run("btConfirmed"), false);
  const reqs = h.deviceRequests();
  await h.connect();        // bluetooth click: must hit the gate again
  eq("requestDevice still gated after the serial round trip",
     h.deviceRequests(), reqs);
  ok("hint bar shown again by the gate", !h.el("pair-hint").hidden);
});

await test("both disconnect paths hide the hint bar", async () => {
  // (a) bluetooth: the gate leaves the bar up; the success path hides it,
  // so put it back up to exercise the explicit hide in the disconnect branch
  const h = makeHarness({ userAgent: WIN_UA });
  await h.connect();   // gate shows the bar
  ok("bar shown by the gate", !h.el("pair-hint").hidden);
  await h.go();        // connects; the success hides the bar again
  ok("bluetooth connected", h.logText().some(s => s.includes("已连接 PWCARD-LINK")));
  ok("bar hidden by the success", h.el("pair-hint").hidden);
  h.el("pair-hint").hidden = false;
  await h.connect();   // this click is 断开
  ok("bar hidden after the bluetooth disconnect", h.el("pair-hint").hidden);
  eq("state reset after the bluetooth disconnect", h.el("state").textContent, "未连接");

  // (b) serial: same arrangement for the serial disconnect branch
  const h2 = makeHarness({ userAgent: WIN_UA });
  await h2.connect();          // gate shows the bar
  await h2.connectSerial();    // serial success hides the bar
  ok("bar hidden by the serial success", h2.el("pair-hint").hidden);
  h2.el("pair-hint").hidden = false;
  await h2.connectSerial();    // active serial disconnect
  await h2.drain();
  ok("bar hidden after the serial disconnect", h2.el("pair-hint").hidden);
  eq("state reset after the serial disconnect", h2.el("state").textContent, "未连接");
});

await test("windows: the go button is disabled while the serial chooser is open", async () => {
  const h = makeHarness({ userAgent: WIN_UA });
  await h.connect();   // gate shows the hint bar
  ok("bar up before the serial chooser opens", !h.el("pair-hint").hidden);
  h.pendRequestPort();
  const conn = h.connectSerial();   // the port chooser parks
  await sleep(10);
  eq("go disabled while the serial chooser is open", h.el("btn-bt-go").disabled, true);
  ok("forced click on the disabled go button stays bounded",
     await forcedClick(h, '$("btn-bt-go").onclick()'));
  eq("forced click adds no requestDevice", h.deviceRequests(), 0);
  h.releaseRequestPort(false);
  await conn;
  eq("serial connected after the release", h.el("state").textContent, "已连接（数据线）");
});

await test("windows: a disconnect during the first subscribe silences the later refusal", async () => {
  const h = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 5000");
  await h.connect();   // gate
  h.pendSubscribe();   // park the first startNotifications mid-flight
  const conn = h.go(); // requestDevice → gatt connect → subscription parks
  await sleep(20);
  eq("subscription parked before returning", h.subAttempts(), 1);
  eq("state still 连接中 while the subscribe is pending",
     h.el("state").textContent, "连接中…");
  h.call('$("btn-connect").onclick()');   // 点「断开」aborts the flow, connGen++
  h.releaseSubscribe(true);   // the refusal returns into an abandoned generation
  await conn;
  ok("no 通知订阅被拒 log from the stale refusal",
     !h.logText().some(s => s.includes("通知订阅被拒")));
  ok("hint bar not shown by the stale refusal", h.el("pair-hint").hidden);
  ok("no 连接失败 line either", !h.logText().some(s => s.startsWith("连接失败")));
  eq("not counted", h.run("connFails"), 0);
  eq("state reset by the disconnect", h.el("state").textContent, "未连接");
  ok("gatt disconnected by the abort", !h.deviceStub.gatt.connected);
});

await test("windows: a refusal that lands before the user aborts is silenced too", async () => {
  // 反过来的一次序：被拒先结算（还在队列里没被处理），用户在同一拍里
  // 点「断开」——流程仍停在等待中，点击的断开分支同步记下 userAbortGen，
  // 之后的被拒属于用户已放弃的流程，同样不提示
  const h = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 5000");
  await h.connect();   // gate
  h.pendSubscribe();   // park the first startNotifications
  const conn = h.go();
  await sleep(20);
  eq("subscription parked", h.subAttempts(), 1);
  h.releaseSubscribe(true);               // refusal settles first (queued)
  h.call('$("btn-connect").onclick()');   // user clicks 断开 while the flow still waits
  await conn;
  ok("no 通知订阅被拒 log on the user-aborted flow",
     !h.logText().some(s => s.includes("通知订阅被拒")));
  ok("hint bar not shown", h.el("pair-hint").hidden);
  ok("no 连接失败 line either", !h.logText().some(s => s.startsWith("连接失败")));
  eq("not counted", h.run("connFails"), 0);
  eq("state reset", h.el("state").textContent, "未连接");
});

await test("windows: a refusal after a peer-side drop still guides the user", async () => {
  // 对端（或主机）自己断线：断开事件先到、不是用户点的「断开」，
  // userAbortGen 不变——随后的被拒仍按原行为给出指引，让用户去配对
  const h = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 5000");
  await h.connect();   // gate
  h.pendSubscribe();
  const conn = h.go();
  await sleep(20);
  eq("subscription parked", h.subAttempts(), 1);
  h.deviceStub.gatt.disconnect();   // the drop happens first, not by the user
  h.releaseSubscribe(true);         // then the refusal returns
  await conn;
  ok("guidance logged for the non-user drop",
     h.logText().some(s => s.includes("通知订阅被拒") && s.includes("Windows")));
  ok("hint bar shown", !h.el("pair-hint").hidden);
  ok("no 连接失败 line on the refusal path",
     !h.logText().some(s => s.startsWith("连接失败")));
  eq("not counted", h.run("connFails"), 0);
  eq("state reset by the drop", h.el("state").textContent, "未连接");
});

await test("forgotten-pairing copy names storage rebuild, not a wipe", async () => {
  // 清空站点与一级重建都保留配对；清掉配对的是二级重建、NVS 初始化失败
  // 和整机刷写——文案说「存储重建」而不是「清空」
  const bar = /<div id="pair-hint"[^>]*>([\s\S]*?)<\/div>/.exec(html);
  ok("hint bar says 存储重建或刷机后", !!bar && bar[1].includes("（存储重建或刷机后）"));
  ok("hint bar no longer says 清空或刷机后", !!bar && !bar[1].includes("清空或刷机后"));
  const h = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity });
  await h.connect();   // gate
  await h.go();        // refusal logs the windows guidance
  ok("windows refusal log says 存储重建或刷机后",
     h.logText().some(s => s.includes("（存储重建或刷机后）")));
  ok("windows refusal log dropped 清空或刷机后",
     !h.logText().some(s => s.includes("清空或刷机后")));
  const h2 = makeHarness();
  h2.setSvcError("NetworkError");
  await h2.connect();  // failure 1
  await h2.connect();  // failure 2: the recovery hint appears
  ok("recovery hint says 设备存储重建或整机刷写后",
     h2.logText().some(s => s.includes("设备存储重建或整机刷写后会忘记配对")));
  ok("recovery hint dropped 设备被清空",
     !h2.logText().some(s => s.includes("设备被清空或整机刷写")));
});

await test("non-windows: first click connects directly, hint bar never appears", async () => {
  const h = makeHarness({ encryptedAfter: 1 });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 5000");
  const p = h.run('$("btn-connect").onclick()');
  eq("first click goes straight to requestDevice", h.deviceRequests(), 1);
  await p;
  ok("connected via the normal wait",
     h.logText().some(s => s.includes("已连接 PWCARD-LINK")));
  ok("resident hint hidden on non-windows", h.el("bt-hint").hidden);
  ok("hint bar never shown on non-windows", h.el("pair-hint").hidden);
  ok("no windows gate log on non-windows",
     !h.logText().some(s => s.includes("已配对，继续连接")));
  eq("wait/retry cadence unchanged", JSON.stringify(h.waits()), JSON.stringify([5]));
  eq("recovered after one refused subscribe", h.subAttempts(), 2);
});

await test("structure: hint bar carries the settings link and the go button; no sync confirm", async () => {
  const m = /<div id="pair-hint"[^>]*>([\s\S]*?)<\/div>/.exec(html);
  ok("pair-hint element exists", !!m);
  ok("hint bar contains the ms-settings link",
     m[1].includes('href="ms-settings:bluetooth"'));
  ok("hint bar contains the go button",
     /<button id="btn-bt-go">已配对，继续连接<\/button>/.test(m[1]));
  ok("hint bar text is the shared single line",
     m[1].includes("Windows 无法从网页发起蓝牙配对") && m[1].includes("数据线连接"));
  ok("hint bar covers the forgotten-pairing case",
     m[1].includes("删除") && m[1].includes("重新配对"));
  ok("no window.confirm in the page source", !html.includes("window.confirm"));
  ok("no confirm( call in the page source", !html.includes("confirm("));
  ok(".sub says the android pairing prompt conditionally",
     html.includes("安卓首次连接会自动等待配对，最多 20 秒，如系统弹出配对提示请确认"));
  ok(".sub points windows at the two-step flow",
     html.includes("Windows 无法从网页发起配对，请先在系统蓝牙设置里配对 PWCARD-LINK，再点「已配对，继续连接」"));
});

await test("structure: pair-hint starts hidden between the connect row and the site table", async () => {
  const tag = /<div id="pair-hint"[^>]*>/.exec(html);
  ok("pair-hint element exists", !!tag);
  // hidden 必须是独立属性名：/\bhidden\b/ 会把 aria-hidden 也算数
  ok("pair-hint carries a standalone hidden attribute",
     !!tag && /(^|\s)hidden(?=$|[\s=>])/.test(tag[0].replace(/>$/, "")), tag && tag[0]);
  const atState = html.indexOf('id="state"');
  const atHint = tag ? tag.index : -1;
  const atSites = html.indexOf('id="sites-wrap"');
  ok("pair-hint sits after the connect-button row (the .row with id=state)",
     atState >= 0 && atHint > atState);
  // 指引条必须在按钮行闭合之后：把它挪进行内时 state 与指引条之间
  // 不会再出现行尾的 </div>，这里必须失败
  ok("the connect-button row is closed before pair-hint starts",
     atHint > atState && html.slice(atState, atHint).includes("</div>"));
  ok("pair-hint sits before sites-wrap", atSites >= 0 && atHint < atSites);
});

// ---------- summary ----------

console.log("\n" + passed + " passed, " + failed + " failed");
if (failed) {
  console.log("failed:", failures.join("; "));
  process.exit(1);
}
