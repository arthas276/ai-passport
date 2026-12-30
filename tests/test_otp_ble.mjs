#!/usr/bin/env node
// Behaviour tests for tools/otp_ble.html: the page script is loaded into a
// node:vm context with minimal DOM / Web Bluetooth / Web Serial stubs, and
// the real handlers (btn-connect / btn-bt-go / btn-serial / btn-time / list /
// export / add) are driven end to end over a stubbed NUS characteristic pair
// or a stubbed serial port.
//
// Covered here (v1.8 design contract §3/§4, web page line):
//   - non-Windows: the first bluetooth click goes straight to requestDevice
//     (invoked inside the click handler's synchronous section), the TX
//     subscription completes before linkReady, and TIME/LIST round trips work
//   - pairing wait (§3.3 non-Windows): a refused startNotifications logs the
//     waiting hint, writes NOTHING to the device, retries about once per
//     retryMs and recovers once the link is encrypted; the first write after
//     recovery is a real command
//   - during the wait send() refuses commands, the action buttons stay
//     disabled, and clicking 断开 aborts the wait without any guidance or
//     failure accounting (userAbortGen)
//   - pairing timeout (60 s by default, shortened here): gives up with
//     guidance for both platforms, disconnects, counts one failure, and the
//     failure cleanup never adds the forgotten-pairing line
//   - windows two-step (§3.1): the first bluetooth click on a page that has
//     not connected yet only shows the in-page hint bar (no requestDevice,
//     no failure count, buttons stay enabled); the 已配对，继续连接 button
//     starts requestDevice synchronously inside its click handler (a fresh
//     user gesture — a sync dialog would burn the 5 s gesture window
//     requestDevice needs); one successful subscription latches btConfirmed
//     and later clicks go straight to requestDevice; a serial round trip
//     does not latch the gate
//   - windows subscription refusal (§3.3 windows): exactly one attempt per
//     go, guidance covering re-pairing and the data-wire alternative, no
//     连接失败 line, not counted (noFailureCount), and the gate re-arms the
//     hint bar for the next try
//   - drops before linkReady (§3.4): windows gets the forgotten-pairing
//     guidance (delete OTP-LINK and pair again), other platforms get the
//     unpair-and-reconnect hint; after linkReady a drop only announces
//     已断开; the generation counter makes the abandoned flow exit quietly
//     (no 连接失败, no timeout line, no state corruption)
//   - two consecutive connect failures append the delete/re-pair hint and a
//     success clears the counter (§3.5)
//   - NotSupportedError / NotFoundError from startNotifications fail fast
//     without waiting out the pairing window (§3.3)
//   - export validation (§3 kept functions validExportRow / checkExport):
//     row count mismatch, a row truncated mid-query, and a newline cut into
//     the middle of the period value are all rejected (the box stays empty
//     and copy stays disabled); an empty OK EXPORT 0 passes with an empty
//     box
//   - serial transport (§3.6): requestPort is invoked synchronously inside
//     the click handler; open() asks for baudRate 115200 with both control
//     lines unset; each command is one whole-line write; firmware ESP_LOG
//     lines (I/W/E/D/V with a timestamp) are dropped before the log panel
//     while ordinary lines starting with those letters pass; multibyte
//     replies split across read chunks reassemble; bluetooth writes stay
//     chunked at 20 bytes and reassemble into the same line
//   - serial teardown: active disconnect runs cancel → writer.close → RTS →
//     DTR → close in that order (Windows resets the board when the control
//     lines are dropped in the wrong order), a passive drop cleans up the
//     same way without counting a failure, a hung writer.close is bounded
//     by ~1 s, and cancelling the port chooser is not a failure
//   - busy guard: a second command while one is in flight is never written;
//     a disconnect resets state and disables copy until a fresh export
//   - link banners (v1.8 review item): OK LINK CLOSE clears readiness and
//     disables the action buttons on either transport without tearing the
//     transport down; OK LINK OPEN only logs on bluetooth (readiness comes
//     from the subscription) and re-arms the serial link while the port
//     stays open
//   - structure: the page source contains no confirm( / alert( /
//     innerHTML anywhere, the hint bar carries the ms-settings link and the
//     go button, and the serial button sits before the bluetooth button
//     whenever navigator.serial exists

import { readFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import path from "node:path";
import vm from "node:vm";

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), "..");
const HTML_PATH = path.join(ROOT, "tools", "otp_ble.html");
const html = readFileSync(HTML_PATH, "utf-8");
const match = /<script>([\s\S]*)<\/script>/.exec(html);
if (!match) {
  console.error("FATAL: no <script> block found in", HTML_PATH);
  process.exit(1);
}
const src = match[1];

const RX_UUID = "6e400002-b5a3-f393-e0a9-e50e24dcca9e";
const TX_UUID = "6e400003-b5a3-f393-e0a9-e50e24dcca9e";

// a complete, valid export row as the device emits it (§3 kept format)
const ROW_OK = "otpauth://totp/Alice?secret=GEZDGNBVGY3TQOJQ&algorithm=SHA1&digits=6&period=30";
// the line was cut before the parameters: looks like a link, is not one
const ROW_TRUNC = "otpauth://totp/Alice?secret=GEZDGNBV";
// the newline fell into the middle of the period value: all parameters
// present, but the period is wrong
const ROW_PERIOD_CUT = "otpauth://totp/Alice?secret=GEZDGNBVGY3TQOJQ&algorithm=SHA1&digits=6&period=3";

// ---------- DOM / Bluetooth / Serial stubs ----------

// nodes the page builds at runtime for the log panel: plain objects with a
// className and textContent (the page must never hand the panel markup)
function makeLogNode() {
  return { className: "", textContent: "", appendChild() {} };
}

function makeEl(id) {
  return {
    id,
    disabled: false,
    textContent: "",
    value: "",
    hidden: false,
    className: "",
    scrollTop: 0,
    scrollHeight: 0,
    children: [],
    listeners: new Map(),
    addEventListener(type, fn) { this.listeners.set(type, fn); },
    appendChild(c) { this.children.push(c); },
    before(el) { this.beforeArg = el && el.id; },
  };
}

function makeHarness(opts = {}) {
  const els = new Map();
  const el = id => {
    if (!els.has(id)) els.set(id, makeEl(id));
    return els.get(id);
  };
  const documentStub = { getElementById: el, createElement: makeLogNode };

  const writtenLines = [];
  const writeChunks = [];
  const autoReplies = [];
  const waits = [];   // delays the page schedules (pairing retries, teardown cap)
  let writeSide = "";
  const sideDecoder = new TextDecoder();
  let txListener = null;
  // encryptedAfter = 0 (default): startNotifications succeeds on the first
  // call — an already-encrypted v1.8 link, or a v1.7 device whose TX feature
  // still accepts unencrypted subscriptions. N > 0: the first N calls reject
  // with a NetworkError (unpaired central), later calls succeed. Infinity
  // never becomes encrypted (pairing-wait / windows-refusal paths).
  // subError, when set, makes every call reject with that DOMException name
  // instead (NotSupportedError / NotFoundError must fail fast).
  let encryptedAfter = opts.encryptedAfter || 0;
  const subError = opts.subError || null;
  let subAttempts = 0;
  // svcError makes getPrimaryService reject with that name: a connect-path
  // failure for the recovery-hint test
  let svcError = opts.svcError || null;
  // reqError makes requestDevice reject with that name (a cancelled chooser
  // rejects with NotFoundError)
  let reqError = opts.reqError || null;
  let deviceRequests = 0;   // requestDevice invocations (gate tests assert zero)
  // --- Web Serial stub ---
  // requestPort succeeds by default; reqPortError makes it reject with that
  // name. The port records open()'s options, every writer write, the
  // setSignals calls in order and whether close() ran; serialOps lists every
  // teardown call in order. failPortOpen / failCloseSteps make the named
  // steps throw. The reader consumes a queue the test fills with serialPush;
  // serialDrop wakes a pending read with done (unplug), serialFail makes it
  // throw. holdWriterClose parks writer.close forever (teardown cap).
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
    open: async o => {
      if (openError) {
        const e = new Error("cannot open the port: " + openError);
        e.name = openError;
        throw e;
      }
      openedBaud = o && o.baudRate;
      openedOpts = o ? { ...o } : null;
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

  // writeDelayMs (opt) makes every RX writeValue take that long to resolve,
  // so a test can observe the busy window between the write starting and
  // finishing. The delay uses the host timer and is not recorded in waits.
  const writeDelayMs = opts.writeDelayMs || 0;
  // each complete line written to the RX characteristic pops one queued
  // reply and feeds it back through the TX notification path; during the
  // pairing wait the page never writes, so any line here is a real command.
  // writeChunks records every writeValue byte length (20-byte chunking).
  const rxChar = {
    writeValue: async bytes => {
      if (writeDelayMs) await new Promise(r => setTimeout(r, writeDelayMs));
      writeChunks.push(bytes.length);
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
  // detach the page state before the attempt settles; releaseSubscribe
  // (reject) rejects it with the NetworkError an unpaired central sees.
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
    name: "OTP-LINK",
    addEventListener: (t, f) => listeners.set(t, f),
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
          res(deviceStub);
        }),
      },
      // opts.serial === false models a browser without Web Serial support
      ...(opts.serial === false ? {} : { serial: serialStub }),
    },
    TextEncoder,
    TextDecoder,
    URLSearchParams,
    setTimeout: (fn, ms) => { waits.push(ms); return setTimeout(fn, ms); },
    clearTimeout,
  };
  const ctx = vm.createContext(sandbox);
  vm.runInContext(src, ctx, { filename: "tools/otp_ble.html" });

  const run = expr => vm.runInContext(expr, ctx, { filename: "expression" });
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  return {
    ctx, run, el, deviceStub, sleep,
    call: expr => run(expr),
    inject,
    auto: (...replies) => autoReplies.push(...replies),
    written: () => writtenLines,
    writtenChunks: () => writeChunks.slice(),
    waits: () => waits.slice(),
    logText: () => el("log").children.map(d => d.textContent),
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
    setReqError: e => { reqError = e; },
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

// ---------- connect flow: non-Windows ----------

await test("non-windows: first click starts requestDevice synchronously, subscribes before linkReady, commands work", async () => {
  const h = makeHarness();
  const p = h.run('$("btn-connect").onclick()');
  eq("requestDevice invoked inside the click handler's sync section",
     h.deviceRequests(), 1);
  await p;
  ok("connected", h.logText().some(s => s.includes("已连接 OTP-LINK")));
  eq("state shows 已连接", h.el("state").textContent, "已连接");
  eq("linkReady after the subscription", h.run("linkReady"), true);
  ok("hint bar never shown on non-windows", h.el("pair-hint").hidden);
  ok("resident hint hidden on non-windows", h.el("bt-hint").hidden);
  eq("action buttons enabled after the subscription",
     h.el("btn-list").disabled, false);
  h.auto("OK TIME\n");
  h.call('$("btn-time").onclick()');
  await h.drain();
  ok("the write is the TIME command", (h.written()[0] || "").startsWith("TIME "));
  ok("TIME answered", h.logText().some(s => s.includes("← OK TIME")));
});

// ---------- pairing wait: refusal, no writes, retry, recovery ----------

await test("pairing wait: refusal logged with the pairing hint, nothing written, retried, then recovers", async () => {
  const h = makeHarness({ encryptedAfter: 2 });   // first 2 attempts reject
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  await h.connect();
  ok("refusal logged with the pairing hint",
     h.logText().some(s => s.includes("通知订阅被拒（链路未加密）") &&
                         s.includes("NetworkError") &&
                         s.includes("请在手机上完成配对")),
     h.logText().join("\n"));
  eq("subscription attempted 2+1 times", h.subAttempts(), 3);
  eq("no bytes written to RX during the pairing wait",
     JSON.stringify(h.written()), JSON.stringify([]));
  eq("each rejection waits one retryMs, the first one included",
     JSON.stringify(h.waits()), JSON.stringify([5, 5]));
  ok("retries logged", h.logText().some(s => s.includes("通知订阅重试第 1 次")));
  eq("state back to 已连接 after recovery", h.el("state").textContent, "已连接");
  h.auto("OK LIST 0\n");
  h.call('$("btn-list").onclick()');
  await h.drain();
  eq("first write after recovery is the LIST command",
     JSON.stringify(h.written()), JSON.stringify(["LIST"]));
  ok("LIST answered after recovery", h.logText().some(s => s.includes("← OK LIST 0")));
});

await test("during the pairing wait send() refuses commands, buttons stay disabled, aborting exits quietly", async () => {
  const h = makeHarness({ encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  const conn = h.connect();
  await sleep(30);
  eq("state shows 等待配对…", h.el("state").textContent, "等待配对…");
  ok("action buttons disabled during the wait",
     ["btn-time", "btn-list", "btn-export", "btn-add"].every(id => h.el(id).disabled));
  h.call('$("btn-list").onclick()');   // disabled in the UI; send() refuses anyway
  await sleep(10);
  eq("nothing written during the wait", JSON.stringify(h.written()), JSON.stringify([]));
  ok("send refusal logged", h.logText().some(s => s.includes("暂不能发送指令")));
  h.call('$("btn-connect").onclick()');   // 点「断开」中止等待
  await conn;
  eq("state reset after the abort", h.el("state").textContent, "未连接");
  ok("no timeout guidance after the abort",
     !h.logText().some(s => s.includes("等待配对超时")));
  ok("no 连接失败 after the abort",
     !h.logText().some(s => s.includes("连接失败")));
  ok("no forgotten-pairing guidance after a user abort",
     !h.logText().some(s => s.includes("连接刚建立就断开")));
  const c1 = h.subAttempts();
  await sleep(50);   // still inside the abandoned flow's deadline
  eq("no subscription retries after the abort", h.subAttempts(), c1);
});

await test("pairing timeout: gives up with guidance, disconnects, counts one failure, no forgotten-pairing line", async () => {
  const h = makeHarness({ encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 150");   // shortened window
  await h.connect();
  ok("timeout guidance names both platforms",
     h.logText().some(s => s.includes("等待配对超时") &&
                         s.includes("配对提示") && s.includes("OTP-LINK")),
     h.logText().join("\n"));
  ok("failure reported through the failure path",
     h.logText().some(s => s.includes("连接失败") && s.includes("等待配对超时")));
  eq("gatt disconnected after the timeout", h.deviceStub.gatt.connected, false);
  eq("device cleared after the timeout", h.run("device"), null);
  eq("state reset after the timeout", h.el("state").textContent, "未连接");
  eq("timeout counts one failure", h.run("connFails"), 1);
  ok("no recovery hint after a single failure",
     !h.logText().some(s => s.includes("已连续")));
  ok("the failure cleanup did not add the forgotten-pairing guidance",
     !h.logText().some(s => s.includes("连接刚建立就断开")));
  eq("nothing was ever written", h.written().length, 0);
  ok("several retries happened before the timeout", h.subAttempts() > 1);
});

// ---------- windows: in-page two-step confirm ----------

const WIN_UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) Chrome/120";

await test("windows: first bluetooth click only shows the hint bar, requestDevice is not called", async () => {
  const h = makeHarness({ userAgent: WIN_UA });
  ok("resident hint visible while disconnected", !h.el("bt-hint").hidden);
  await h.connect();   // first click, the page has never connected
  eq("requestDevice never called at the gate", h.deviceRequests(), 0);
  eq("no subscription attempts", h.subAttempts(), 0);
  ok("hint bar shown", !h.el("pair-hint").hidden);
  ok("gate hint logged",
     h.logText().some(s => s.includes("Windows 上的蓝牙需要先在系统设置里配对 OTP-LINK") &&
                         s.includes("已配对，继续连接")));
  ok("no failure lines on the gate path",
     !h.logText().some(s => s.startsWith("连接失败") || s.includes("已连续")));
  eq("state stays 未连接", h.el("state").textContent, "未连接");
  ok("connect buttons stay enabled",
     !h.el("btn-connect").disabled && !h.el("btn-serial").disabled);
  ok("go button clickable at the gate", !h.el("btn-bt-go").disabled);
  eq("connecting untouched by the gate", h.run("connecting"), false);
  eq("gate does not count as a failure", h.run("connFails"), 0);
  eq("gate latched only by a success", h.run("btConfirmed"), false);
});

await test("windows: 已配对，继续连接 starts requestDevice synchronously, connects, and latches the gate", async () => {
  const h = makeHarness({ userAgent: WIN_UA });
  await h.connect();   // gate: hint bar only
  eq("chooser not opened by the gate", h.deviceRequests(), 0);
  const click = h.run('$("btn-bt-go").onclick()');
  eq("requestDevice already invoked inside the click handler",
     h.deviceRequests(), 1);
  await click;
  ok("connected after the second click",
     h.logText().some(s => s.includes("已连接 OTP-LINK")));
  eq("state shows 已连接", h.el("state").textContent, "已连接");
  ok("hint bar hidden after the success", h.el("pair-hint").hidden);
  ok("resident hint hidden while connected", h.el("bt-hint").hidden);
  eq("gate latched after the success", h.run("btConfirmed"), true);

  // after one success the gate is skipped on reconnect
  await h.connect();   // this click is 断开
  eq("state reset after the disconnect", h.el("state").textContent, "未连接");
  const before = h.deviceRequests();
  await h.connect();   // must go straight into the flow now
  eq("requestDevice called once more without the gate",
     h.deviceRequests(), before + 1);
  ok("reconnected without the gate",
     h.logText().filter(s => s.includes("已连接 OTP-LINK")).length >= 2);
  ok("hint bar stayed hidden on the reconnect", h.el("pair-hint").hidden);
});

await test("windows: subscription refusal stops after one attempt with guidance, is not counted, and the gate re-arms", async () => {
  const h = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 5000");
  await h.connect();   // gate
  await h.go();        // requestDevice once, subscription refused once
  eq("subscription tried exactly once", h.subAttempts(), 1);
  eq("requestDevice called exactly once", h.deviceRequests(), 1);
  ok("windows guidance logged with re-pairing and the data wire",
     h.logText().some(s => s.includes("Windows 无法从网页发起配对") &&
                         s.includes("已配对，继续连接") &&
                         s.includes("删除") && s.includes("重新配对") &&
                         s.includes("数据线连接")),
     h.logText().join("\n"));
  ok("no 连接失败 line on the refusal path",
     !h.logText().some(s => s.startsWith("连接失败")));
  ok("hint bar shown", !h.el("pair-hint").hidden);
  eq("gatt disconnected by the failure cleanup",
     h.deviceStub.gatt.connected, false);
  eq("state reset", h.el("state").textContent, "未连接");
  eq("refusal not counted as a failure", h.run("connFails"), 0);
  ok("no timeout guidance on the windows path",
     !h.logText().some(s => s.includes("等待配对超时")));
  ok("no retries on the windows path",
     !h.logText().some(s => s.includes("通知订阅重试第 1 次")));

  // clicking 蓝牙连接 again must not touch requestDevice: gate again
  const before = h.deviceRequests();
  const subs = h.subAttempts();
  await h.connect();
  eq("no new requestDevice on a gated click", h.deviceRequests(), before);
  eq("no new subscription attempts on a gated click", h.subAttempts(), subs);
  ok("hint bar shown again by the gate", !h.el("pair-hint").hidden);
  // only the go button starts another (single-attempt) try
  await h.go();
  eq("second go issues exactly one more requestDevice",
     h.deviceRequests(), before + 1);
  eq("second go tries the subscription exactly once more",
     h.subAttempts(), subs + 1);
  eq("still not counted", h.run("connFails"), 0);
  eq("no recovery hint on the refusal path",
     h.logText().filter(s => s.includes("已连续")).length, 0);
});

await test("windows: a serial round trip does not latch the bluetooth gate", async () => {
  const h = makeHarness({ userAgent: WIN_UA });
  await h.connect();        // gate: hint bar up, btConfirmed false
  ok("hint bar up before the serial connect", !h.el("pair-hint").hidden);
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

// ---------- drops around linkReady ----------

await test("windows: a peer drop before linkReady gives the forgotten-pairing guidance", async () => {
  // Windows 上订阅被拒立即停止，没有等待期：linkReady 之前的断开窗口
  // 是「订阅还在飞行中」这一段——把第一次 startNotifications 停住，
  // 断开事件先到，被拒再落进已作废的代次
  const h = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  await h.connect();    // gate
  h.pendSubscribe();    // park the first startNotifications mid-flight
  const conn = h.go();  // requestDevice → gatt connect → subscription parks
  await sleep(20);
  eq("state shows 连接中 while the subscribe is pending",
     h.el("state").textContent, "连接中…");
  eq("linkReady still false", h.run("linkReady"), false);
  h.deviceStub.gatt.disconnect();   // peer-side drop before linkReady
  h.releaseSubscribe(true);         // the refusal returns into a dead generation
  await conn;
  ok("forgotten-pairing guidance logged",
     h.logText().some(s => s.includes("连接刚建立就断开") &&
                         s.includes("忘记这台电脑的配对") &&
                         s.includes("删除 OTP-LINK，再重新配对")),
     h.logText().join("\n"));
  ok("disconnect announced", h.logText().some(s => s === "已断开"));
  ok("abandoned flow exits quietly", !h.logText().some(s => s.startsWith("连接失败")));
  ok("no timeout guidance after the drop",
     !h.logText().some(s => s.includes("等待配对超时")));
  eq("state reset by the drop", h.el("state").textContent, "未连接");
  eq("device cleared by the drop", h.run("device"), null);
});

await test("non-windows: a peer drop before linkReady suggests unpairing and reconnecting", async () => {
  const h = makeHarness({ encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  const conn = h.connect();
  await sleep(30);
  eq("waiting for pairing before the drop", h.el("state").textContent, "等待配对…");
  h.deviceStub.gatt.disconnect();
  await conn;
  ok("unpair guidance logged",
     h.logText().some(s => s.includes("连接刚建立就断开") &&
                         s.includes("取消 OTP-LINK 的配对") &&
                         s.includes("重新连接")),
     h.logText().join("\n"));
  ok("no windows wording on the non-windows path",
     !h.logText().some(s => s.includes("忘记这台电脑的配对")));
  ok("abandoned flow exits quietly", !h.logText().some(s => s.includes("连接失败")));
  eq("state reset by the drop", h.el("state").textContent, "未连接");
});

await test("a drop after linkReady only announces 已断开", async () => {
  const h = makeHarness();
  await h.connect();
  h.auto("OK LIST 0\n");
  h.call('$("btn-list").onclick()');
  await h.drain();
  ok("link works before the drop", h.logText().some(s => s.includes("← OK LIST 0")));
  h.deviceStub.gatt.disconnect();
  await h.drain();
  ok("disconnect announced", h.logText().some(s => s === "已断开"));
  ok("no forgotten-pairing guidance after linkReady",
     !h.logText().some(s => s.includes("连接刚建立就断开")));
  eq("state reset", h.el("state").textContent, "未连接");
  eq("action buttons disabled after the drop", h.el("btn-list").disabled, true);
});

// ---------- recovery hint after repeated failures ----------

await test("two consecutive connect failures suggest delete and re-pair; a success clears the counter", async () => {
  const h = makeHarness();
  h.setSvcError("NetworkError");
  await h.connect();   // failure 1
  ok("first failure logged", h.logText().some(s => s.includes("连接失败")));
  eq("no hint after a single failure",
     h.logText().filter(s => s.includes("已连续")).length, 0);
  await h.connect();   // failure 2
  ok("recovery hint after the second consecutive failure",
     h.logText().some(s => s.includes("已连续 2 次连接失败") &&
                         s.includes("删除") && s.includes("重新配对")),
     h.logText().join("\n"));
  eq("failure counter at 2", h.run("connFails"), 2);
  h.setSvcError(null);
  await h.connect();
  ok("connected after the stub error cleared",
     h.logText().some(s => s.includes("已连接 OTP-LINK")));
  eq("counter cleared by the successful connection", h.run("connFails"), 0);
  const hints = h.logText().filter(s => s.includes("已连续")).length;
  h.deviceStub.gatt.disconnect();   // free the connect button for a retry
  h.setSvcError("NetworkError");
  await h.connect();
  eq("counter restarts at 1 after one failure", h.run("connFails"), 1);
  eq("no new hint for that single failure",
     h.logText().filter(s => s.includes("已连续")).length, hints);
});

// ---------- NotSupportedError / NotFoundError fail fast ----------

await test("NotSupportedError / NotFoundError from startNotifications fail fast without waiting", async () => {
  const h1 = makeHarness({ subError: "NotSupportedError" });
  await h1.connect();   // default PAIRING timing: must not wait out 60 s
  eq("NotSupportedError: single attempt, no retries", h1.subAttempts(), 1);
  ok("NotSupportedError reason explained",
     h1.logText().some(s => s.includes("NotSupportedError") && s.includes("重试无意义")));
  ok("NotSupportedError reported via the failure path",
     h1.logText().some(s => s.includes("连接失败") && s.includes("NotSupportedError")));
  eq("NotSupportedError: gatt disconnected", h1.deviceStub.gatt.connected, false);
  eq("NotSupportedError: state reset", h1.el("state").textContent, "未连接");
  ok("NotSupportedError: no timeout guidance",
     !h1.logText().some(s => s.includes("等待配对超时")));
  ok("NotSupportedError: no forgotten-pairing guidance from the cleanup",
     !h1.logText().some(s => s.includes("连接刚建立就断开")));

  const h2 = makeHarness({ subError: "NotFoundError" });
  await h2.connect();
  eq("NotFoundError: single attempt, no retries", h2.subAttempts(), 1);
  ok("NotFoundError reported via the failure path",
     h2.logText().some(s => s.includes("连接失败") && s.includes("NotFoundError")));
});

// ---------- export validation ----------

await test("export validation: count mismatch, truncated row, cut period rejected; empty export passes", async () => {
  // unit level: the kept helpers are pinned directly
  const u = makeHarness();
  eq("unit: valid row accepted", u.run("validExportRow(" + JSON.stringify(ROW_OK) + ")"), true);
  eq("unit: truncated row rejected", u.run("validExportRow(" + JSON.stringify(ROW_TRUNC) + ")"), false);
  eq("unit: cut period rejected", u.run("validExportRow(" + JSON.stringify(ROW_PERIOD_CUT) + ")"), false);
  eq("unit: checkExport passes on a matching single row",
     u.run("checkExport([" + JSON.stringify(ROW_OK) + "], 1)"), null);
  ok("unit: count mismatch message names both counts",
     String(u.run("checkExport([" + JSON.stringify(ROW_OK) + "], 2)"))
       .includes("收到 1 行，设备报告 2 行"),
     String(u.run("checkExport([" + JSON.stringify(ROW_OK) + "], 2)")));
  ok("unit: truncated row message mentions truncation",
     String(u.run("checkExport([" + JSON.stringify(ROW_TRUNC) + "], 1)"))
       .includes("截断或缺参数"));
  eq("unit: empty export passes", u.run("checkExport([], 0)"), null);

  // end to end over the notification path
  const h = makeHarness();
  await h.connect();
  h.inject("EXPORT " + ROW_OK + "\n");
  h.inject("OK EXPORT 1\n");
  await h.drain();
  eq("valid export fills the box", h.el("export-out").value, ROW_OK);
  ok("copy enabled after a valid export", !h.el("btn-copy").disabled);

  h.call('$("btn-export").onclick()');   // resets rows, box and copy
  await sleep(5);
  h.inject("EXPORT " + ROW_TRUNC + "\nOK EXPORT 1\n");
  await h.drain();
  eq("truncated row: box stays empty", h.el("export-out").value, "");
  ok("truncated row reported",
     h.logText().some(s => s.includes("有链接被截断或缺参数")));
  ok("truncated row: copy stays disabled", h.el("btn-copy").disabled);

  h.call('$("btn-export").onclick()');
  await sleep(5);
  h.inject("EXPORT " + ROW_PERIOD_CUT + "\nOK EXPORT 1\n");
  await h.drain();
  eq("cut period: box stays empty", h.el("export-out").value, "");
  ok("cut period: copy stays disabled", h.el("btn-copy").disabled);

  h.call('$("btn-export").onclick()');
  await sleep(5);
  h.inject("EXPORT " + ROW_OK + "\nOK EXPORT 2\n");
  await h.drain();
  ok("count mismatch reported",
     h.logText().some(s => s.includes("收到 1 行，设备报告 2 行")));
  eq("count mismatch: box stays empty", h.el("export-out").value, "");

  h.call('$("btn-export").onclick()');
  await sleep(5);
  const problemsBefore = h.logText().filter(s => s.includes("导出不完整")).length;
  h.inject("OK EXPORT 0\n");
  await h.drain();
  eq("empty export passes with an empty box", h.el("export-out").value, "");
  eq("empty export: no new problem reported",
     h.logText().filter(s => s.includes("导出不完整")).length, problemsBefore);
  ok("empty export: copy stays disabled", h.el("btn-copy").disabled);
});

// ---------- data wire (Web Serial) transport ----------

await test("serial: requestPort starts synchronously, open asks for unset DTR/RTS, whole-line writes, ESP_LOG lines filtered", async () => {
  const h = makeHarness();
  const p = h.run('$("btn-serial").onclick()');
  eq("requestPort already invoked inside the click handler",
     h.serialReqPortCalls(), 1);
  await p;
  eq("open options carry baudRate 115200 and both control lines unset",
     JSON.stringify(h.serialOpenOpts()),
     JSON.stringify({ baudRate: 115200, dataTerminalReady: false, requestToSend: false }));
  eq("state shows the serial link", h.el("state").textContent, "已连接（数据线）");
  eq("serial button shows 断开数据线 while connected",
     h.el("btn-serial").textContent, "断开数据线");
  eq("bluetooth button disabled while serial is connected",
     h.el("btn-connect").disabled, true);
  ok("serial connect announced",
     h.logText().some(s => s.includes("已通过数据线连接，可以发送指令")));

  h.call('$("btn-list").onclick()');
  await sleep(10);
  eq("exactly one write carrying the whole line",
     JSON.stringify(h.serialWrites()), JSON.stringify(["LIST\n"]));

  h.serialPush("I (123) otp_link: hello\nW (124) warn text\nE (125) err text\n" +
               "D (126) dbg text\nV (127) vrb text\nLIST 1 ALICE\nOK LIST 1\n");
  await h.drain();
  ok("data rows still logged and parsed",
     h.logText().some(s => s.includes("← LIST 1 ALICE")));
  ok("terminator logged", h.logText().some(s => s.includes("← OK LIST 1")));
  ok("firmware log lines dropped before the panel",
     !h.logText().some(s => s.includes("I (123)") || s.includes("W (124)") ||
                         s.includes("E (125)") || s.includes("D (126)") ||
                         s.includes("V (127)")),
     h.logText().join("\n"));

  // a line that starts with I but is not an ESP_LOG line passes the filter
  h.serialPush("IMPORTANT notice from the device\n");
  await h.drain();
  ok("ordinary lines starting with I are kept",
     h.logText().some(s => s.includes("← IMPORTANT notice from the device")));

  // a multibyte reply split mid-character still reassembles
  h.el("add-name").value = "ALICE";
  h.el("add-secret").value = "JBSWY3DPEHPK3PXP";
  h.call('$("btn-add").onclick()');
  await sleep(10);
  const reply = new TextEncoder().encode("ERR 名称重复\n");
  h.serialPush(reply.subarray(0, 8), reply.subarray(8));
  await h.drain();
  ok("multibyte reply split across chunks stays intact",
     h.logText().some(s => s.includes("ERR 名称重复")));
  eq("every command went out as one whole-line write",
     JSON.stringify(h.serialWrites().slice(1)),
     JSON.stringify(["ADD ALICE JBSWY3DPEHPK3PXP\n"]));
});

await test("bluetooth writes stay chunked at 20 bytes and reassemble into the same line", async () => {
  const h = makeHarness();
  await h.connect();
  h.el("add-secret").value =
    "otpauth://totp/Example:alice@example.com?secret=GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ&issuer=Example";
  h.call('$("btn-add").onclick()');
  await sleep(10);
  const chunks = h.writtenChunks();
  ok("long line split into several chunks", chunks.length > 1, JSON.stringify(chunks));
  ok("every chunk is at most 20 bytes", chunks.every(n => n <= 20), JSON.stringify(chunks));
  const total = chunks.reduce((a, b) => a + b, 0);
  const want = new TextEncoder().encode("ADD " + h.el("add-secret").value + "\n").length;
  eq("chunks carry exactly the whole line", total, want);
  eq("reassembled line matches the command",
     h.written()[0], "ADD " + h.el("add-secret").value);
});

await test("serial teardown: active disconnect drops RTS then DTR then closes; passive drop cleans up; hung writer.close bounded; cancel is not a failure", async () => {
  const h = makeHarness();
  await h.connectSerial();
  h.call('$("btn-list").onclick()');
  await sleep(10);            // a LIST is out (never answered)
  await h.connectSerial();    // clicking the connected button disconnects
  await h.drain();
  eq("signals in the safe order: RTS first, then DTR",
     JSON.stringify(h.serialSignals()),
     JSON.stringify([{ requestToSend: false }, { dataTerminalReady: false }]));
  eq("port closed", h.serialClosed(), true);
  eq("teardown order: cancel, reader release, writer close/release, RTS, DTR, close",
     JSON.stringify(h.serialOps()),
     JSON.stringify(["cancel", "readerRelease", "writerClose", "writerRelease",
                     "rts", "dtr", "close"]));
  eq("state reset after the disconnect", h.el("state").textContent, "未连接");
  eq("action buttons disabled again", h.el("btn-list").disabled, true);
  eq("serial button back to 数据线连接", h.el("btn-serial").textContent, "数据线连接");
  eq("bluetooth button re-enabled", h.el("btn-connect").disabled, false);

  // passive drop (device unplugged, read ends) cleans up the same way
  const h2 = makeHarness();
  await h2.connectSerial();
  h2.serialDrop();
  await h2.drain();
  ok("drop announced", h2.logText().some(s => s === "已断开"));
  eq("port closed after the drop", h2.serialClosed(), true);
  eq("RTS and DTR still dropped in order",
     JSON.stringify(h2.serialSignals()),
     JSON.stringify([{ requestToSend: false }, { dataTerminalReady: false }]));
  ok("no 连接失败 after the drop", !h2.logText().some(s => s.includes("连接失败")));
  eq("drop does not count as a failure", h2.run("connFails"), 0);

  // a writer.close that never settles is bounded by ~1 s, not forever
  const h4 = makeHarness();
  await h4.connectSerial();
  h4.pendWriterClose();
  let finished = false;
  await Promise.race([
    h4.connectSerial().then(() => { finished = true; }),   // active disconnect
    sleep(3000),
  ]);
  await h4.drain();
  ok("disconnect finished despite a hung writer.close", finished);
  eq("RTS and DTR still dropped after the timeout",
     JSON.stringify(h4.serialSignals()),
     JSON.stringify([{ requestToSend: false }, { dataTerminalReady: false }]));
  eq("port closed after the timeout", h4.serialClosed(), true);
  eq("state reset despite the hung close", h4.el("state").textContent, "未连接");

  // cancelling the port chooser is not a failure
  const h3 = makeHarness();
  h3.setReqPortError("NotFoundError");
  await h3.connectSerial();
  ok("cancel announced", h3.logText().some(s => s.includes("已取消选择串口")));
  ok("no failure line for a cancel",
     !h3.logText().some(s => s.includes("数据线连接失败")));
  eq("cancel not counted", h3.run("connFails"), 0);
  eq("port never opened on a cancel", h3.serialBaud(), null);
  eq("state stays 未连接 after a cancel", h3.el("state").textContent, "未连接");
});

// ---------- link banners: OK LINK OPEN / OK LINK CLOSE (v1.8 review item) ----------
// The firmware announces the online page on both transports: OPEN when
// link_task starts, CLOSE when the device leaves the page. CLOSE must clear
// readiness and disable the action buttons on either transport without
// tearing the transport down; OPEN only logs on bluetooth (readiness there
// comes from the subscription) and re-arms the serial link while the port
// stays open (serial opened first / device page re-entered).

await test("link banners on bluetooth: CLOSE disables actions without tearing the link down, OPEN only logs (readiness comes from the subscription)", async () => {
  const h = makeHarness();
  await h.connect();
  eq("ready after the subscription", h.run("linkReady"), true);
  ok("action buttons enabled", ["btn-time", "btn-list", "btn-export", "btn-add"].every(id => !h.el(id).disabled));

  // banner for entering the online page: logged, nothing else changes
  h.inject("OK LINK OPEN\n");
  await h.drain();
  ok("OPEN logged as entering the online page",
     h.logText().some(s => s.includes("设备已进入联机页")));
  eq("OPEN on bluetooth keeps the subscription-based readiness", h.run("linkReady"), true);
  ok("buttons still enabled after OPEN",
     ["btn-time", "btn-list", "btn-export", "btn-add"].every(id => !h.el(id).disabled));

  // the device leaves the online page: readiness gone, buttons off, transport intact
  h.inject("OK LINK CLOSE\n");
  await h.drain();
  ok("CLOSE logged as leaving the online page",
     h.logText().some(s => s.includes("设备已离开联机页")));
  eq("CLOSE clears readiness", h.run("linkReady"), false);
  ok("action buttons disabled after CLOSE",
     ["btn-time", "btn-list", "btn-export", "btn-add"].every(id => h.el(id).disabled));
  eq("CLOSE leaves the bluetooth transport alone", h.run("device") !== null, true);
  h.call('$("btn-list").onclick()');   // send() refuses while not ready
  await h.drain();
  eq("no command written after CLOSE", JSON.stringify(h.written()), JSON.stringify([]));

  // the device re-enters the online page: on bluetooth the banner must NOT re-arm
  h.inject("OK LINK OPEN\n");
  await h.drain();
  eq("OPEN logged again on re-entry",
     h.logText().filter(s => s.includes("设备已进入联机页")).length, 2);
  eq("bluetooth readiness is never restored by the banner", h.run("linkReady"), false);
  ok("buttons stay disabled until a fresh subscription",
     ["btn-time", "btn-list", "btn-export", "btn-add"].every(id => h.el(id).disabled));
});

await test("link banners on the serial link: CLOSE disables actions with the port kept open, OPEN re-arms it without reopening", async () => {
  const h = makeHarness();
  await h.connectSerial();
  eq("serial link ready right after open", h.run("linkReady"), true);

  // banner when the device page was already open before the port opened: log only
  h.serialPush("OK LINK OPEN\n");
  await h.drain();
  ok("OPEN logged as entering the online page",
     h.logText().some(s => s.includes("设备已进入联机页")));
  eq("OPEN with a ready link changes nothing", h.run("linkReady"), true);

  // the device leaves the online page: buttons off, serial port stays open
  h.serialPush("OK LINK CLOSE\n");
  await h.drain();
  ok("CLOSE logged as leaving the online page",
     h.logText().some(s => s.includes("设备已离开联机页")));
  eq("CLOSE clears readiness on the serial link too", h.run("linkReady"), false);
  ok("action buttons disabled after CLOSE",
     ["btn-time", "btn-list", "btn-export", "btn-add"].every(id => h.el(id).disabled));
  eq("port kept open after CLOSE", h.serialClosed(), false);
  eq("serial button still shows 断开数据线", h.el("btn-serial").textContent, "断开数据线");
  h.call('$("btn-list").onclick()');   // send() refuses while not ready
  await h.drain();
  eq("no command written after CLOSE", JSON.stringify(h.serialWrites()), JSON.stringify([]));

  // the device re-enters the online page: the banner re-arms the serial link
  h.serialPush("OK LINK OPEN\n");
  await h.drain();
  eq("re-entry re-arms the serial link", h.run("linkReady"), true);
  ok("action buttons enabled again",
     ["btn-time", "btn-list", "btn-export", "btn-add"].every(id => !h.el(id).disabled));
  h.call('$("btn-list").onclick()');
  await h.drain();
  eq("the re-armed link sends commands again",
     JSON.stringify(h.serialWrites()), JSON.stringify(["LIST\n"]));
  h.serialPush("OK LIST 0\n");
  await h.drain();
  ok("LIST answered after re-entry", h.logText().some(s => s.includes("← OK LIST 0")));
});

// ---------- busy guard and disconnect reset ----------

await test("busy guard and disconnect reset: second command not written; state clears; stale export survives but copy stays disabled until a fresh export", async () => {
  // writeDelayMs 让第一次写入需要真实时间：busy 只保护写入过程本身
  // （页面不等待应答），所以慢写入期间点下一条指令才能看到拦截
  const h = makeHarness({ writeDelayMs: 40 });
  await h.connect();
  h.call('$("btn-list").onclick()');
  await sleep(10);
  eq("busy while the write is in flight", h.run("busy"), true);
  h.call('$("btn-time").onclick()');   // busy: refused, not written
  await sleep(60);   // let the in-flight write finish
  eq("busy cleared once the write finishes", h.run("busy"), false);
  eq("second command not written", h.written().length, 1);
  eq("the only write was the LIST", h.written()[0], "LIST");

  h.inject("EXPORT " + ROW_OK + "\nOK EXPORT 1\n");
  await h.drain();
  eq("export box filled", h.el("export-out").value, ROW_OK);
  ok("copy enabled after the export", !h.el("btn-copy").disabled);

  h.deviceStub.gatt.disconnect();
  await h.drain();
  eq("state reset", h.el("state").textContent, "未连接");
  eq("device cleared", h.run("device"), null);
  eq("linkReady reset", h.run("linkReady"), false);
  eq("rx cleared", h.run("rx"), null);
  eq("line buffer cleared", h.run("rxbuf"), "");
  ok("action buttons disabled after the drop",
     ["btn-time", "btn-list", "btn-export", "btn-add"].every(id => h.el(id).disabled));
  ok("export box keeps its text after the drop",
     h.el("export-out").value === ROW_OK);
  ok("copy disabled again after the drop", h.el("btn-copy").disabled);

  await h.connect();   // reconnect: the stale export must not become copyable
  ok("copy still disabled after reconnecting", h.el("btn-copy").disabled);
  h.inject("EXPORT " + ROW_OK + "\nOK EXPORT 1\n");
  await h.drain();
  ok("copy enabled after a fresh export", !h.el("btn-copy").disabled);
});

// ---------- structure / source-level bans ----------

await test("structure: no confirm/alert/markup-injection APIs in the source; hint bar carries link and go button; serial button before bluetooth", async () => {
  ok("no confirm( anywhere in the page source", !html.includes("confirm("));
  ok("no alert( anywhere in the page source", !html.includes("alert("));
  ok("no innerHTML anywhere in the page source", !html.includes("innerHTML"));

  const m = /<div id="pair-hint"[^>]*>([\s\S]*?)<\/div>/.exec(html);
  ok("pair-hint element exists", !!m);
  ok("hint bar contains the ms-settings link",
     !!m && m[1].includes('href="ms-settings:bluetooth"'));
  ok("hint bar contains the go button",
     !!m && /<button id="btn-bt-go">已配对，继续连接<\/button>/.test(m[1]));
  ok("hint bar covers the forgotten-pairing case",
     !!m && m[1].includes("删除") && m[1].includes("重新配对"));
  ok("hint bar points at the data-wire alternative",
     !!m && m[1].includes("数据线连接"));
  ok("resident hint names the pairing steps",
     html.includes("蓝牙需先在系统设置里配对：添加设备 → 蓝牙 → OTP-LINK"));
  ok(".sub covers the data wire, nRF Connect and windows pairing",
     html.includes("无需配对") && html.includes("nRF Connect") &&
     html.includes("先在系统蓝牙设置里配对 OTP-LINK"));
  ok("serial button sits before the bluetooth button in the static markup",
     html.indexOf('id="btn-serial"') >= 0 &&
     html.indexOf('id="btn-serial"') < html.indexOf('id="btn-connect"'));
  const atState = html.indexOf('id="state"');
  const atHint = m ? m.index : -1;
  const atAdd = html.indexOf('id="add-name"');
  ok("pair-hint sits after the connect row and before the import row",
     atState >= 0 && atHint > atState && atAdd >= 0 && atHint < atAdd);
  ok("pair-hint carries a standalone hidden attribute",
     !!m && /(^|\s)hidden(?=$|[\s=>])/.test(m[0].replace(/>$/, "").slice(0, 40)), m && m[0]);

  const h = makeHarness();
  eq("btn-serial shown with navigator.serial", h.el("btn-serial").hidden, false);
  eq("serial button placed before the bluetooth button",
     h.el("btn-connect").beforeArg, "btn-serial");
  eq("bluetooth button starts as 蓝牙连接", h.el("btn-connect").textContent, "蓝牙连接");
  const h2 = makeHarness({ serial: false });
  eq("btn-serial hidden without navigator.serial", h2.el("btn-serial").hidden, true);
  eq("no reorder without serial support", h2.el("btn-connect").beforeArg, undefined);
});

// ---------- summary ----------

console.log("\n" + passed + " passed, " + failed + " failed");
if (failed) {
  console.log("failed:", failures.join("; "));
  process.exit(1);
}
