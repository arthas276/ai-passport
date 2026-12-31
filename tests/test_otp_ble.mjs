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
//   - review p1 §1: leaving the online page on the device sends CLOSE and
//     then tears the link down, so the disconnect event arrives right after
//     CLOSE; the guidance decision uses subscribedOnce (「本次连接订阅成
//     功过」, set only by a successful subscription, cleared only by
//     handleDisconnected) instead of linkReady, so a normal page exit only
//     logs the leaving and disconnected lines and never the forgotten-
//     pairing guidance (async disconnect delivery, like real browsers)
//   - review p1 §4: an aborted/dead generation can no longer log a refusal
//     or leave pairWait set — the subscribeTx catch exits on a stale
//     generation / disconnected gatt before anything else; a windows peer
//     drop with the subscription in flight yields exactly one guidance line
//   - review p1 §3: the success log is neutral (「可以发送指令」, no
//     encrypted-link claim anywhere in the source), a v1.7 device that
//     accepts an unencrypted subscription connects normally, and a first
//     write rejected with a pairing error is retried once after
//     PAIRING.sendRetryMs
//   - review p1 §7 (+ main-session decision): the 30 s handshake timeout
//     covers requestDevice-return → first subscription attempt outcome
//     (gatt connect / service discovery / first startNotifications hang →
//     aborted with 「连接超时，请重试」, counted toward the recovery hint,
//     buttons recovered, no forgotten-pairing wording); once the first
//     attempt is refused and the non-windows page enters the pairing wait
//     the watchdog is suspended and the wait loop's own PAIRING.maxWaitMs
//     window governs — pairing completing well past the handshake mark
//     still connects without any timeout log, and the window expiring gives
//     「等待配对超时，请重试」 with one failure counted and no
//     forgotten-pairing wording; every subscription attempt (first and each
//     retry) also carries the same 30 s per-attempt bound via Promise.race —
//     a hung retry counts as this round refused, logs 「订阅无响应，继续等
//     待配对…」 and keeps waiting, so the page never sticks on a hung
//     attempt (late settles are blocked by the generation checks); the
//     serial disconnect window keeps both connect buttons disabled showing
//     「正在断开…」 (serialClosing, reset in a try/finally) until the port
//     is closed
//   - review p2 §1 (R1/R1b/R1c/R2): an eventless failure (gatt.connect()
//     rejected, or a hung flow aborted by the watchdog) leaves connGen
//     untouched, so the dirty userAbortGen would carry into the NEXT flow
//     and swallow the pre-subscription drop guidance (and on windows skip
//     the first-refusal guidance, leaving the page stuck at 连接中…) —
//     bleConnect clears userAbortGen at its entry, and these regressions
//     pin that the next flow's guidance/cleanup still work
//   - review p2 §2 (T-a1/T-a2/T-a3): the watchdog abort action itself is
//     covered for gatt.connect / getPrimaryService / getCharacteristic
//     hangs (the only mechanism that can abort them — the subscription has
//     not started), each counted, torn down, buttons recovered, no
//     forgotten-pairing wording; a stickyConnected stack (gatt.connected
//     stays true across disconnect until the async teardown) exercises the
//     windows user-abort branch inside subscribeTx (review p2 §7 W9)
//   - review p2 §4 (R3): a v1.7 pairing-retry that outlives the connection
//     re-checks connected/linkReady after the sendRetryMs wait and exits
//     quietly (no second → line, no TypeError-style 发送失败, busy released
//     in a finally)
//   - review p2 §8 (R7): the serial read-loop tail also raises serialClosing
//     for its (possibly 1 s hung) teardown window, so a user 断开数据线
//     click inside the window is absorbed at the serialDisconnect entry —
//     one 已断开, one RTS/DTR/close set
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
  // writeErrors is a queue: each queued error makes the next RX writeValue
  // attempt throw before recording anything (no chunk length, no partial
  // line), modelling a v1.7 pairing-not-completed rejection mid-command.
  const writeErrors = [];
  // each complete line written to the RX characteristic pops one queued
  // reply and feeds it back through the TX notification path; during the
  // pairing wait the page never writes, so any line here is a real command.
  // writeChunks records every writeValue byte length (20-byte chunking).
  const rxChar = {
    writeValue: async bytes => {
      if (writeErrors.length) throw writeErrors.shift();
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
  // hangAttempts (opt) — attempt numbers (1-based) whose startNotifications
  // parks FOREVER (never settles, never rejects): a hung subscription the
  // page must survive via its per-attempt bound; the parked promise leaks
  // exactly like a real hung call, and any late settle must be blocked by
  // the page's generation checks.
  const hangAttempts = new Set(opts.hangAttempts || []);
  const subAttempt = async () => {
    if (subError) {
      const e = new Error("notifications not available for this characteristic");
      e.name = subError;
      throw e;
    }
    if (subAttempts <= encryptedAfter) {
      // opts.subMessage models the real browsers: Windows answers an
      // unpaired subscription with "GATT Error: Not paired." (trailing
      // full stop), seen on device 2026-12-31.
      const e = new Error(opts.subMessage || "GATT encryption required before notifications");
      e.name = "NetworkError";
      throw e;
    }
  };
  const txChar = {
    startNotifications: () => {
      subAttempts++;
      if (hangAttempts.has(subAttempts)) return new Promise(() => {});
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
  // asyncDisconnect delivers gattserverdisconnected on the next host timer
  // tick the way real browsers do, instead of synchronously inside
  // gatt.disconnect(). A gatt.disconnect() while never connected (a
  // rejected gatt.connect, or the catch cleanup after one) fires nothing:
  // Chrome only fires the event once a connection is actually lost.
  const asyncDisconnect = !!opts.asyncDisconnect;
  // stickyConnected models a stack that tears the link down asynchronously:
  // gatt.connected stays true after gatt.disconnect() until the event fires
  // on the next host timer tick (real Chrome keeps the property true for a
  // moment; the page's windows user-abort branch inside subscribeTx only
  // runs on such stacks).
  const stickyConnected = !!opts.stickyConnected;
  // gattConnectError makes gatt.connect() reject with that name (a refused
  // or failing link-layer connect, before any service is discovered).
  let gattConnectError = opts.connectError || null;
  const deviceStub = {
    name: "OTP-LINK",
    addEventListener: (t, f) => listeners.set(t, f),
    gatt: {
      connected: false,
      connect: async () => {
        if (gattConnectError) {
          const e = new Error("GATT connect failed: " + gattConnectError);
          e.name = gattConnectError;
          throw e;
        }
        deviceStub.gatt.connected = true;
        return serverStub;
      },
      disconnect: () => {
        const was = deviceStub.gatt.connected;
        if (!was) return;
        if (stickyConnected) {
          setTimeout(() => {
            deviceStub.gatt.connected = false;
            const f = listeners.get("gattserverdisconnected");
            if (f) f();
          }, 0);
          return;
        }
        deviceStub.gatt.connected = false;
        const f = listeners.get("gattserverdisconnected");
        if (!f) return;
        if (asyncDisconnect) setTimeout(f, 0);
        else f();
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
    setGattConnectError: e => { gattConnectError = e; },
    queueWriteError: e => { writeErrors.push(e); },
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
  // HANDSHAKE.timeoutMs 显式写进期望：看门狗在 requestDevice 返回时就
  // 计时（本用例 15ms 内订阅成功，到不了点，finally 里清除，但已记录）
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000; HANDSHAKE.timeoutMs = 30000");
  await h.connect();
  ok("refusal logged with the pairing hint",
     h.logText().some(s => s.includes("通知订阅被拒（链路未加密）") &&
                         s.includes("NetworkError") &&
                         s.includes("请在手机上完成配对")),
     h.logText().join("\n"));
  eq("subscription attempted 2+1 times", h.subAttempts(), 3);
  eq("no bytes written to RX during the pairing wait",
     JSON.stringify(h.written()), JSON.stringify([]));
  eq("each rejection waits one retryMs, the first one included (the schedule is: watchdog arming, then per attempt its 30 s bound timer, then the retryMs sleep)",
     JSON.stringify(h.waits()),
     JSON.stringify([30000, 30000, 5, 30000, 5, 30000]));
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

await test("windows: a browser error that ends with a full stop is not followed by a second 。 (device log 2026-12-31: Not paired.。)", async () => {
  const h = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity,
                          subMessage: "GATT Error: Not paired." });
  await h.connect();   // gate
  await h.go();        // refused once with the real Windows message
  const line = h.logText().find(s => s.includes("通知订阅被拒（链路未加密）")) || "";
  ok("the browser's own full stop is dropped before the Chinese sentence continues",
     line.includes("NetworkError: GATT Error: Not paired。Windows 无法从网页发起配对"),
     line);
  ok("no doubled punctuation", !line.includes(".。") && !line.includes("。。"), line);
});

await test("non-windows: the same full-stop error is clean in the pairing-wait line too", async () => {
  const h = makeHarness({ encryptedAfter: 1, subMessage: "GATT Error: Not paired." });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  await h.connect();
  const line = h.logText().find(s => s.includes("等待配对")) || "";
  ok("dropped before the comma", line.includes("Not paired，等待配对"), line);
  ok("no doubled punctuation", !line.includes(".，"), line);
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
  // 审查 p1 §4：被拒错误落进已作废的代次后必须安静退出——只留断开分支
  // 这一条指引，不得再补「通知订阅被拒…Windows 无法从网页发起配对」，
  // pairWait 也不得残留
  eq("exactly one guidance line for the whole sequence",
     h.logText().filter(s => s.includes("连接刚建立就断开")).length, 1);
  ok("no refusal log from the dead generation",
     !h.logText().some(s => s.includes("通知订阅被拒")));
  ok("no windows re-pair hint from the dead generation",
     !h.logText().some(s => s.includes("Windows 无法从网页发起配对")));
  eq("pairWait left false after the drop", h.run("pairWait"), false);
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

// ---------- review p1 §1: a normal page exit must not read as forgotten pairing ----------
// 固件在设备离开联机页时先发 OK LINK CLOSE 再拆链（main/otp_app.c 的
// link_task），所以 CLOSE 先把 linkReady 清掉，断开事件紧随其后到达。
// 指引判据是 subscribedOnce（「本次连接订阅成功过」，只在订阅成功时置
// 位、只在 handleDisconnected 里清），不能用 linkReady——否则最常见的
// 「在设备上退出联机页」收尾每次都会被误报成「忘记配对」。

await test("device leaves the online page then drops the link: only the leaving and disconnected lines, no forgotten-pairing guidance", async () => {
  // 断开事件走异步派发（asyncDisconnect），贴近真机上事件晚于 CLOSE 到达
  const h = makeHarness({ asyncDisconnect: true });
  await h.connect();
  eq("subscribedOnce set by the successful subscription",
     h.run("subscribedOnce"), true);

  h.inject("OK LINK CLOSE\n");   // 设备离开联机页：CLOSE 先到
  await h.drain();
  ok("CLOSE logged as leaving the online page",
     h.logText().some(s => s.includes("设备已离开联机页")));
  eq("linkReady cleared by CLOSE", h.run("linkReady"), false);
  eq("subscribedOnce survives CLOSE", h.run("subscribedOnce"), true);

  h.deviceStub.gatt.disconnect();   // 固件随即拆链，事件异步到达
  await h.sleep(10);
  ok("disconnect announced", h.logText().some(s => s === "已断开"));
  ok("no forgotten-pairing guidance after a normal page exit",
     !h.logText().some(s => s.includes("连接刚建立就断开")));
  ok("no unpair guidance after a normal page exit",
     !h.logText().some(s => s.includes("取消 OTP-LINK 的配对")));
  eq("state reset by the drop", h.el("state").textContent, "未连接");
  eq("subscribedOnce cleared by the disconnect",
     h.run("subscribedOnce"), false);

  // CLOSE 之后用户自己点「断开」收尾：同样只报「已断开」
  await h.connect();
  eq("reconnected and subscribed again", h.run("subscribedOnce"), true);
  h.inject("OK LINK CLOSE\n");
  await h.drain();
  h.call('$("btn-connect").onclick()');   // 用户主动断开
  await h.sleep(10);
  eq("two 已断开 lines for the two teardowns",
     h.logText().filter(s => s === "已断开").length, 2);
  ok("no guidance after the user abort following CLOSE",
     !h.logText().some(s => s.includes("连接刚建立就断开")));
});

await test("non-windows: clicking 断开 while the first subscription is in flight stays quiet (no refusal log, no pairWait residue)", async () => {
  const h = makeHarness({ encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  h.pendSubscribe();   // 第一次 startNotifications 悬在飞行中
  const conn = h.connect();
  await sleep(20);
  eq("state shows 连接中 while the subscribe is pending",
     h.el("state").textContent, "连接中…");
  eq("pairWait still false before any refusal", h.run("pairWait"), false);
  h.call('$("btn-connect").onclick()');   // 用户点「断开」：断开事件先到
  h.releaseSubscribe(true);               // 被拒随后落进已作废的代次
  await conn;
  ok("no refusal log after the abort",
     !h.logText().some(s => s.includes("通知订阅被拒")));
  ok("no waiting hint after the abort",
     !h.logText().some(s => s.includes("等待配对")));
  eq("pairWait left false by the dead flow", h.run("pairWait"), false);
  ok("disconnect announced", h.logText().some(s => s === "已断开"));
  eq("state reset", h.el("state").textContent, "未连接");
  ok("no forgotten-pairing guidance for a user abort",
     !h.logText().some(s => s.includes("连接刚建立就断开")));
  ok("no 连接失败 for a user abort",
     !h.logText().some(s => s.includes("连接失败")));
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

// ---------- review p1 建议测试 5: gatt.connect() 直接拒绝的回归 ----------
// 连接刚发起就被链路层拒绝（设备不在、配对状态损坏等）：走失败路径计
// 数；第一次失败只有「连接失败」，不带任何「忘记配对」文案（§3.4 的指
// 引只给「linkReady/订阅之前被对端拆链」的断开事件，connect 被拒没有
// 断开事件）；连续两次后追加删除重配提示；连接从未建立，因此没有
// 「已断开」，也不需要拆链。

await test("gatt.connect() rejecting counts as failures; no forgotten-pairing wording on the first, recovery hint on the second", async () => {
  const h = makeHarness();
  h.setGattConnectError("NetworkError");
  await h.connect();   // failure 1: requestDevice resolves, connect rejects
  ok("first failure reported",
     h.logText().some(s => s.includes("连接失败") && s.includes("NetworkError")),
     h.logText().join("\n"));
  ok("no forgotten-pairing guidance on the first connect rejection",
     !h.logText().some(s => s.includes("连接刚建立就断开") || s.includes("忘记")));
  ok("no recovery hint after a single failure",
     !h.logText().some(s => s.includes("已连续")));
  eq("one failure counted", h.run("connFails"), 1);
  eq("state reset", h.el("state").textContent, "未连接");
  ok("connect button usable again", !h.el("btn-connect").disabled);
  eq("no 已断开 for a rejected connect (nothing was ever connected)",
     h.logText().some(s => s === "已断开"), false);

  await h.connect();   // failure 2
  ok("recovery hint after the second consecutive rejection",
     h.logText().some(s => s.includes("已连续 2 次连接失败") &&
                         s.includes("删除") && s.includes("重新配对")),
     h.logText().join("\n"));
  eq("two failures counted", h.run("connFails"), 2);
  ok("still no forgotten-pairing wording",
     !h.logText().some(s => s.includes("连接刚建立就断开")));

  h.setGattConnectError(null);
  await h.connect();   // success clears the counter
  ok("connected after the stub error cleared",
     h.logText().some(s => s.includes("已连接 OTP-LINK")));
  eq("counter cleared by the success", h.run("connFails"), 0);
});

// ---------- 复审 p2 §1: 没有断开事件的失败留下 userAbortGen 脏值 ----------
// gatt.connect() 直接被拒、或悬死流程被看门狗中止：从未连上，Chrome 不
// 发断开事件，connGen 不自增，而失败收尾在 catch 里记了 userAbortGen =
// gen——脏的 userAbortGen === connGen 会留到下一次流程：下一次订阅前被
// 对端拆链被当成页面主动拆链（吞掉「忘记配对」指引）；Windows 上首次
// 被拒走 userAbortGen 的提前返回分支（无日志、指引条不出现、页面卡在
// 「连接中…」）。修法：bleConnect() 入口 userAbortGen = null（能走到说
// 明 device 为空、旧流程的断开事件都已到齐）。

await test("R1 (windows): after an eventless failure (gatt.connect() rejection) the NEXT flow's pre-subscription peer drop still gives the forgotten-pairing guidance", async () => {
  const h = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity });
  h.setGattConnectError("NetworkError");
  await h.connect();   // gate
  await h.go();        // flow A: requestDevice ok, gatt.connect() rejects -> no disconnect event
  ok("flow A: failure logged",
     h.logText().some(s => s.includes("连接失败")));
  eq("flow A: connGen unchanged (no disconnect event)", h.run("connGen"), 0);
  eq("flow A: userAbortGen left at the flow's gen (dirty)", h.run("userAbortGen"), 0);

  h.setGattConnectError(null);
  h.pendSubscribe();
  const conn = h.go();   // flow B: bleConnect clears userAbortGen at the entry
  await sleep(20);
  h.deviceStub.gatt.disconnect();   // peer drop before linkReady
  h.releaseSubscribe(true);
  await conn;
  ok("flow B: the forgotten-pairing guidance is NOT swallowed by the dirty flag",
     h.logText().some(s => s.includes("连接刚建立就断开") &&
                         s.includes("忘记这台电脑的配对")),
     h.logText().join("\n"));
  eq("flow B: state reset", h.el("state").textContent, "未连接");
  eq("flow B: device cleared", h.run("device"), null);
});

await test("R1b (windows): after a watchdog abort of a hung gatt.connect() (no disconnect event) the NEXT flow's peer-drop guidance still appears", async () => {
  const h = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity });
  h.run("HANDSHAKE.timeoutMs = 40; PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  await h.connect();   // gate
  const origConnect = h.deviceStub.gatt.connect;
  h.deviceStub.gatt.connect = () => new Promise(() => {});   // hangs forever
  await h.go();        // flow A: watchdog aborts, never connected -> no disconnect event
  ok("flow A: handshake timeout logged via the failure path",
     h.logText().some(s => s.includes("连接失败") && s.includes("连接超时，请重试")));
  eq("flow A: userAbortGen left dirty", h.run("userAbortGen"), 0);
  h.deviceStub.gatt.connect = origConnect;
  h.pendSubscribe();
  const conn = h.go();   // flow B
  await sleep(20);
  h.deviceStub.gatt.disconnect();
  h.releaseSubscribe(true);
  await conn;
  ok("flow B: the forgotten-pairing guidance is NOT swallowed",
     h.logText().some(s => s.includes("连接刚建立就断开") &&
                         s.includes("忘记这台电脑的配对")),
     h.logText().join("\n"));
  eq("flow B: state reset", h.el("state").textContent, "未连接");
});

await test("R1c (non-windows): after an eventless failure the NEXT flow's unpair guidance still appears", async () => {
  const h = makeHarness({ encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  h.setGattConnectError("NetworkError");
  await h.connect();   // flow A: connect rejected, no disconnect event
  h.setGattConnectError(null);
  h.pendSubscribe();
  const conn = h.connect();   // flow B
  await sleep(20);
  h.deviceStub.gatt.disconnect();
  h.releaseSubscribe(true);
  await conn;
  ok("flow B: the unpair guidance is NOT swallowed",
     h.logText().some(s => s.includes("连接刚建立就断开") &&
                         s.includes("取消 OTP-LINK 的配对")),
     h.logText().join("\n"));
  eq("state reset", h.el("state").textContent, "未连接");
});

await test("R2 (windows): after an eventless failure the next first refusal shows the pairing guidance and cleans up instead of sticking at 连接中…", async () => {
  const h = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 5000");
  h.setGattConnectError("NetworkError");
  await h.connect();   // gate
  await h.go();        // flow A: connect rejected, no disconnect event, userAbortGen dirty
  h.setGattConnectError(null);
  await h.go();        // flow B: same gen, first subscription refused (not paired)
  eq("flow B: subscription attempted once", h.subAttempts(), 1);
  ok("flow B: windows refusal guidance logged",
     h.logText().some(s => s.includes("通知订阅被拒（链路未加密）") &&
                         s.includes("Windows 无法从网页发起配对")),
     h.logText().join("\n"));
  ok("flow B: hint bar shown", !h.el("pair-hint").hidden);
  eq("flow B: device cleared", h.run("device"), null);
  eq("flow B: gatt disconnected by the cleanup", h.deviceStub.gatt.connected, false);
  eq("flow B: state reset (not stuck at 连接中…)", h.el("state").textContent, "未连接");
  eq("flow B: the refusal adds no failure (still the one from flow A)",
     h.run("connFails"), 1);
});

// 复审 p2 §7 疑点 / §2 W9：真机上 gatt.connected 不一定随 disconnect()
// 同步变假——此时订阅被拒的错误会带着 connected===true 落进流程，
// Windows 的用户中止必须由 subscribeTx 里的 userAbortGen 分支挡住
// （安静退出，不给指引、不置 pairWait），否则会打印「还没配对」指引。

await test("windows: clicking 断开 while the first subscription is in flight on an async-teardown stack (gatt.connected stays true) exits through the user-abort branch quietly", async () => {
  const h = makeHarness({ userAgent: WIN_UA, encryptedAfter: Infinity, stickyConnected: true });
  h.run("PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  await h.connect();    // gate
  h.pendSubscribe();    // 第一次订阅悬在飞行中
  const conn = h.go();  // requestDevice → gatt 连接 → 订阅悬住
  await sleep(20);
  eq("state shows 连接中 while parked", h.el("state").textContent, "连接中…");
  h.call('$("btn-connect").onclick()');   // 断开：sticky 桩上 connected 不会同步变假
  h.releaseSubscribe(true);               // 被拒立刻落进流程（异步拆链还没跑）
  await conn;
  await h.sleep(10);                      // 异步拆链完成
  ok("user-abort branch: no windows refusal guidance",
     !h.logText().some(s => s.includes("通知订阅被拒") ||
                         s.includes("Windows 无法从网页发起配对")));
  ok("no 连接失败 on the quiet exit",
     !h.logText().some(s => s.includes("连接失败")));
  ok("no forgotten-pairing guidance",
     !h.logText().some(s => s.includes("连接刚建立就断开")));
  ok("hint bar stays hidden", h.el("pair-hint").hidden);
  ok("disconnect announced by the async teardown",
     h.logText().some(s => s === "已断开"));
  eq("gatt torn down by then", h.deviceStub.gatt.connected, false);
  eq("device cleared", h.run("device"), null);
  eq("state reset", h.el("state").textContent, "未连接");
  eq("pairWait left false", h.run("pairWait"), false);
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

// ---------- review p1 §3: v1.7 firmware compatibility ----------
// v1.7 固件的 TX 不带加密标志：未加密也订阅成功（encryptedAfter 0），页
// 面连接流程照常可用，但成功日志必须保持中性——页面里任何地方都不得
// 出现「链路已加密」（v1.7 显示它是假的，Web Bluetooth 也读不到加密状
// 态）。v1.7 的配对在订阅成功后才进行，安卓上首条指令可能因配对未完
// 成被拒（报错信息带 pair）：send() 等 PAIRING.sendRetryMs 自动重试一
// 次，v1.8 订阅成功即配对完成，走不到这条重试。

await test("v1.7 device: neutral success log without any encrypted-link claim; a pairing-error write is retried once automatically", async () => {
  const h = makeHarness();   // 订阅一次成功（未加密也放行，即 v1.7 形态）
  h.run("PAIRING.sendRetryMs = 5");
  await h.connect();
  eq("subscription succeeded on the first attempt", h.subAttempts(), 1);
  ok("no refusal log at all",
     !h.logText().some(s => s.includes("通知订阅被拒")));
  ok("success log uses the neutral wording",
     h.logText().some(s => s.includes("已连接 OTP-LINK，可以发送指令")),
     h.logText().join("\n"));
  ok("no log line claims an encrypted link",
     !h.logText().some(s => s.includes("链路已加密")));
  ok("the page source never mentions an encrypted-link claim",
     !html.includes("链路已加密"));

  // 首条指令被配对错误拒绝：自动延时重试一次
  const pairErr = new Error("write failed: pairing is not completed");
  pairErr.name = "NetworkError";
  h.queueWriteError(pairErr);
  h.auto("OK TIME\n");
  h.call('$("btn-time").onclick()');
  await h.drain();
  ok("the retry was announced",
     h.logText().some(s => s.includes("配对尚未完成，稍后重试一次")));
  eq("exactly one completed line reached the device",
     h.written().length, 1);
  ok("the completed line is the TIME command",
     (h.written()[0] || "").startsWith("TIME "));
  eq("the command was sent twice (→ logged once per attempt)",
     h.logText().filter(s => s.startsWith("→ TIME ")).length, 2);
  ok("TIME answered after the retry",
     h.logText().some(s => s.includes("← OK TIME")));
  ok("no 发送失败 left after the successful retry",
     !h.logText().some(s => s.includes("发送失败")));
  ok("the sendRetryMs wait was scheduled",
     h.waits().includes(5), JSON.stringify(h.waits()));

  // 与配对无关的错误不重试：直接报「发送失败」
  const plainErr = new Error("write failed for some other reason");
  h.queueWriteError(plainErr);
  h.call('$("btn-list").onclick()');
  await h.drain();
  ok("a non-pairing error reports 发送失败 immediately",
     h.logText().some(s => s.includes("发送失败") && s.includes("some other reason")));
  eq("no retry announcement for a non-pairing error",
     h.logText().filter(s => s.includes("配对尚未完成，稍后重试一次")).length, 1);
});

// ---------- 复审 p2 §4: v1.7 重试等到了链路拆除之后 ----------
// 首写报配对错误进入 sendRetryMs 等待后链路被拆（用户点断开、对端掉
// 线）：等待结束后不能再对着已清空的 rx 重发（旧代码会打出第二条「→」
// 和「发送失败: Cannot read properties of null」）。

await test("R3: a v1.7 pairing-retry that outlives the connection stays quiet after 已断开 (no re-send, no TypeError-style 发送失败)", async () => {
  const h = makeHarness();
  h.run("PAIRING.sendRetryMs = 60");
  await h.connect();
  const pairErr = new Error("write failed: pairing is not completed");
  h.queueWriteError(pairErr);
  h.call('$("btn-time").onclick()');
  await sleep(20);
  ok("the retry was announced and waiting",
     h.logText().some(s => s.includes("配对尚未完成，稍后重试一次")));
  await h.connect();   // 用户在等待期内点「断开」
  await h.drain();
  eq("exactly one → line (the failed attempt; no re-send after the disconnect)",
     h.logText().filter(s => s.startsWith("→ TIME ")).length, 1);
  ok("no 发送失败 after the disconnect (the old code re-sent into the torn link)",
     !h.logText().some(s => s.includes("发送失败")),
     h.logText().join("\n"));
  eq("busy released by the finally despite the early return", h.run("busy"), false);
  eq("state reset", h.el("state").textContent, "未连接");
});

// ---------- review p1 §7: bluetooth handshake timeout ----------
// 握手看门狗只管「requestDevice 返回 → 第一次订阅尝试出结果」这一段
// （gatt 连接、服务/特征发现、第一次 startNotifications 任一卡死，到点
// 中止；参考页在 Windows 上卡过 69 秒只能刷新页面）。第一次订阅被拒
// 进入「等待配对」后看门狗挂起，改由等待窗口管（见下面两个用例）。中
// 止走失败路径：计入连续失败、提示「连接超时，请重试」，绝不出现
// 「忘记配对」文案；按钮恢复可用，gatt 被主动断开（disconnect 同时取
// 消挂起的 connect）。连续两次超时累计出删除重配提示。

await test("handshake timeout (connect/discovery/first subscription hang): a first startNotifications that never settles is aborted after HANDSHAKE.timeoutMs with 连接超时，请重试, counted, no forgotten-pairing wording", async () => {
  const h = makeHarness({ encryptedAfter: Infinity });
  h.run("HANDSHAKE.timeoutMs = 120; PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  h.pendSubscribe();   // 第一次订阅悬死：既不成功也不被拒（卡死形态）
  await h.connect();
  ok("timeout reported through the failure path",
     h.logText().some(s => s.includes("连接失败") && s.includes("连接超时，请重试")),
     h.logText().join("\n"));
  ok("no forgotten-pairing wording anywhere",
     !h.logText().some(s => s.includes("连接刚建立就断开") ||
                         s.includes("忘记这台电脑的配对")));
  eq("timeout counted as one failure", h.run("connFails"), 1);
  ok("no recovery hint after a single timeout",
     !h.logText().some(s => s.includes("已连续")));
  eq("gatt disconnected by the abort", h.deviceStub.gatt.connected, false);
  eq("device cleared by the abort", h.run("device"), null);
  eq("state reset after the abort", h.el("state").textContent, "未连接");
  ok("connect button usable again", !h.el("btn-connect").disabled);
  eq("the watchdog fired exactly at HANDSHAKE.timeoutMs (watchdog arming + the hung attempt's bound timer)",
     JSON.stringify(h.waits()), JSON.stringify([120, 120]));

  // 第二次超时：累计两次，出现删除重配提示
  h.pendSubscribe();
  await h.connect();
  ok("recovery hint after two consecutive timeouts",
     h.logText().some(s => s.includes("已连续 2 次连接失败")),
     h.logText().join("\n"));
  eq("two failures counted", h.run("connFails"), 2);
  ok("still no forgotten-pairing wording after two timeouts",
     !h.logText().some(s => s.includes("连接刚建立就断开")));
  ok("no pairing-wait timeout line on the abort path",
     !h.logText().some(s => s.includes("等待配对超时")));
});

// ---------- 复审 p2 §2: 看门狗中止动作的覆盖（连接/发现卡死） ----------
// 上面用例只钉了「第一次订阅悬死」；这三条让 gatt.connect()、
// getPrimaryService()、getCharacteristic() 分别悬死：中止动作只能由外
// 层看门狗完成（订阅尝试还没开始，内部上界帮不上忙）。T-a2/T-a3 里
// gatt 已连上，中止收尾要把它拆掉（catch 里不再以 connected 为前提的
// disconnect 正是为此）；T-a1 从未连上，没有断开事件，也没有「已断开」。

await test("T-a1: gatt.connect() hanging forever is aborted by the handshake watchdog (counted, torn down, buttons recover, no forgotten-pairing wording)", async () => {
  const h = makeHarness();
  h.run("HANDSHAKE.timeoutMs = 40; PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  h.deviceStub.gatt.connect = () => new Promise(() => {});
  await h.connect();
  ok("timeout via the failure path",
     h.logText().some(s => s.includes("连接失败") && s.includes("连接超时，请重试")),
     h.logText().join("\n"));
  eq("counted as one failure", h.run("connFails"), 1);
  eq("device cleared", h.run("device"), null);
  eq("state reset", h.el("state").textContent, "未连接");
  ok("connect button usable again", !h.el("btn-connect").disabled);
  ok("no forgotten-pairing wording",
     !h.logText().some(s => s.includes("连接刚建立就断开")));
  eq("no 已断开 for a flow that never connected",
     h.logText().some(s => s === "已断开"), false);
});

await test("T-a2: getPrimaryService() hanging forever is aborted by the watchdog (counted, gatt disconnected by the cleanup)", async () => {
  const h = makeHarness();
  h.run("HANDSHAKE.timeoutMs = 40; PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  h.deviceStub.gatt.connect = async () => {
    h.deviceStub.gatt.connected = true;
    return { getPrimaryService: () => new Promise(() => {}) };
  };
  await h.connect();
  ok("timeout via the failure path",
     h.logText().some(s => s.includes("连接失败") && s.includes("连接超时，请重试")),
     h.logText().join("\n"));
  eq("counted as one failure", h.run("connFails"), 1);
  eq("gatt disconnected by the abort", h.deviceStub.gatt.connected, false);
  eq("state reset", h.el("state").textContent, "未连接");
  ok("no forgotten-pairing wording (the page ended the link)",
     !h.logText().some(s => s.includes("连接刚建立就断开")));
  eq("connGen bumped by the disconnect event", h.run("connGen"), 1);
});

await test("T-a3: getCharacteristic() hanging forever is aborted by the watchdog the same way", async () => {
  const h = makeHarness();
  h.run("HANDSHAKE.timeoutMs = 40; PAIRING.retryMs = 5; PAIRING.maxWaitMs = 60000");
  const svc = { getCharacteristic: () => new Promise(() => {}) };
  h.deviceStub.gatt.connect = async () => {
    h.deviceStub.gatt.connected = true;
    return { getPrimaryService: async () => svc };
  };
  await h.connect();
  ok("timeout via the failure path",
     h.logText().some(s => s.includes("连接失败") && s.includes("连接超时，请重试")),
     h.logText().join("\n"));
  eq("gatt disconnected by the abort", h.deviceStub.gatt.connected, false);
  eq("state reset", h.el("state").textContent, "未连接");
  ok("no forgotten-pairing wording",
     !h.logText().some(s => s.includes("连接刚建立就断开")));
});

// ---------- 主会话决定：等待配对不受握手超时约束；每次尝试各有上界 ----------
// 30 秒握手超时只管到「第一次订阅尝试出结果」；第一次被拒进入「等待
// 配对」后看门狗挂起，改由等待循环自己的窗口（PAIRING.maxWaitMs，从
// 第一次被拒起算）管。配对慢（超过握手窗口、在等待窗口内完成）必须成
// 功；等待窗口到期才放弃，报「等待配对超时，请重试」。
// 等待期间的每一次订阅重试另带同一个 30 秒上界（桩里用缩短的
// HANDSHAKE.timeoutMs 作假时钟推进）：悬死（挂起不返回，hangAttempts）
// 按这一轮仍被拒处理，记「订阅无响应，继续等待配对…」后继续等待；总
// 窗口到点仍按「等待配对超时」放弃。第一次尝试挂起走握手超时路径（见
// 上一节的 handshake timeout 用例，即 (d)）。

await test("a refused first subscription suspends the handshake watchdog: pairing completing well past HANDSHAKE.timeoutMs still connects without any timeout log", async () => {
  const h = makeHarness({ encryptedAfter: 5 });   // 前 5 次被拒，第 6 次成功
  // 握手窗口 100ms 就到期；重试每 25ms 一次，第 6 次在 ~125ms 才成功——
  // 若看门狗没被挂起，100ms 时就会以「连接超时」中止
  h.run("HANDSHAKE.timeoutMs = 100; PAIRING.retryMs = 25; PAIRING.maxWaitMs = 60000");
  await h.connect();
  eq("subscription succeeded on attempt 6, past the handshake mark",
     h.subAttempts(), 6);
  ok("connected with the neutral success log",
     h.logText().some(s => s.includes("已连接 OTP-LINK，可以发送指令")));
  ok("no handshake-timeout log although the wait outlasted HANDSHAKE.timeoutMs",
     !h.logText().some(s => s.includes("连接超时")));
  ok("no pairing-wait-timeout log either",
     !h.logText().some(s => s.includes("等待配对超时")));
  eq("no failure counted", h.run("connFails"), 0);
  eq("waits: watchdog arming, then per attempt its 30 s bound timer followed by the retryMs sleep",
     JSON.stringify(h.waits()),
     JSON.stringify([100, 100, 25, 100, 25, 100, 25, 100, 25, 100, 25, 100]));
});

await test("the pairing window outlasts the suspended watchdog: no pairing within PAIRING.maxWaitMs gives 等待配对超时，请重试, one failure counted, no forgotten-pairing wording, buttons recover", async () => {
  const h = makeHarness({ encryptedAfter: Infinity });
  // 等待窗口 250ms，握手窗口 80ms：看门狗在第一次被拒（~0ms）时已挂起，
  // 全程不得报「连接超时」；250ms 到期后由等待窗口放弃
  h.run("HANDSHAKE.timeoutMs = 80; PAIRING.retryMs = 10; PAIRING.maxWaitMs = 250");
  await h.connect();
  ok("pairing-wait timeout guidance logged with the retry prompt",
     h.logText().some(s => s.includes("等待配对超时，请重试") &&
                         s.includes("配对提示") && s.includes("OTP-LINK")),
     h.logText().join("\n"));
  ok("reported through the failure path",
     h.logText().some(s => s.includes("连接失败") && s.includes("等待配对超时")));
  ok("no handshake-timeout message although the wait ran past HANDSHAKE.timeoutMs",
     !h.logText().some(s => s.includes("连接超时")));
  ok("nothing was ever written", h.written().length === 0);
  eq("one failure counted", h.run("connFails"), 1);
  ok("no recovery hint after a single failure",
     !h.logText().some(s => s.includes("已连续")));
  ok("no forgotten-pairing wording anywhere",
     !h.logText().some(s => s.includes("连接刚建立就断开") ||
                         s.includes("忘记这台电脑的配对")));
  eq("gatt disconnected after the pairing timeout", h.deviceStub.gatt.connected, false);
  eq("device cleared", h.run("device"), null);
  eq("state reset", h.el("state").textContent, "未连接");
  ok("connect button usable again", !h.el("btn-connect").disabled);
  eq("the first scheduled wait is the (suspended) watchdog arming",
     h.waits()[0], 80);
  ok("every scheduled wait is a per-attempt bound timer (80) or a retryMs sleep (10) — the pairing window is checked, never scheduled",
     h.waits().every(ms => ms === 80 || ms === 10),
     JSON.stringify(h.waits()));
  eq("attempt-bound timers outnumber retry sleeps by exactly two (watchdog + the final attempt that tripped the window)",
     h.waits().filter(ms => ms === 80).length,
     h.waits().filter(ms => ms === 10).length + 2);
});

// (e) 等待配对期间某次重试挂起 30 秒（假时钟：缩短的 HANDSHAKE.timeoutMs
// 到点）：按这一轮仍被拒处理，记「订阅无响应，继续等待配对…」，等待循
// 环继续，之后配对完成仍能连上——页面不停在「等待配对…」。

await test("a hung retry during the pairing wait logs 订阅无响应，继续等待配对… and the loop keeps going: pairing completing afterwards still connects", async () => {
  const h = makeHarness({ encryptedAfter: 3, hangAttempts: [2] });
  // 第 1 次被拒进入等待；第 2 次挂起到 60ms 上界；第 3 次被拒；第 4 次
  // 成功——全程 60 秒等待窗口（60000）远未到点
  h.run("HANDSHAKE.timeoutMs = 60; PAIRING.retryMs = 20; PAIRING.maxWaitMs = 60000");
  await h.connect();
  eq("four attempts made (refused, hung, refused, success)",
     h.subAttempts(), 4);
  ok("the no-response line was logged for the hung attempt",
     h.logText().some(s => s.includes("订阅无响应，继续等待配对…")));
  ok("the normal retry line still appears for the refused attempt",
     h.logText().some(s => s.includes("通知订阅重试第")));
  ok("connected with the neutral success log after the stall",
     h.logText().some(s => s.includes("已连接 OTP-LINK，可以发送指令")));
  ok("no handshake-timeout log",
     !h.logText().some(s => s.includes("连接超时")));
  ok("no pairing-wait-timeout log",
     !h.logText().some(s => s.includes("等待配对超时")));
  eq("no failure counted", h.run("connFails"), 0);
  eq("state shows 已连接", h.el("state").textContent, "已连接");
  eq("waits: watchdog, then per attempt its bound timer and the retryMs sleep",
     JSON.stringify(h.waits()),
     JSON.stringify([60, 60, 20, 60, 20, 60, 20, 60]));
});

// (f) 等待配对期间重试一直挂起：60 秒总窗口到期后按「等待配对超时」
// 放弃——悬死的重试不能让页面永远停在「等待配对…」，也不能绕过总窗口。

await test("retries that keep hanging during the pairing wait still hit the PAIRING.maxWaitMs window: 等待配对超时，请重试 after no-response lines, one failure, no forgotten-pairing wording", async () => {
  const h = makeHarness({ encryptedAfter: 1, hangAttempts: [2, 3, 4, 5, 6, 7, 8] });
  // 第 1 次被拒进入等待（60 秒窗口缩到 200ms）；之后每次重试都挂起：
  // 60ms 悬死 + 15ms 睡眠一个循环，第 4 次悬死到点时总窗口已过
  h.run("HANDSHAKE.timeoutMs = 60; PAIRING.retryMs = 15; PAIRING.maxWaitMs = 200");
  await h.connect();
  ok("pairing-wait timeout guidance logged",
     h.logText().some(s => s.includes("等待配对超时，请重试")),
     h.logText().join("\n"));
  ok("reported through the failure path",
     h.logText().some(s => s.includes("连接失败") && s.includes("等待配对超时")));
  ok("at least one no-response line before the window expired",
     h.logText().filter(s => s.includes("订阅无响应，继续等待配对…")).length >= 1);
  ok("no normal retry lines (every post-first attempt hung instead of being refused)",
     !h.logText().some(s => s.includes("通知订阅重试第")));
  ok("no handshake-timeout message",
     !h.logText().some(s => s.includes("连接超时")));
  ok("no forgotten-pairing wording anywhere",
     !h.logText().some(s => s.includes("连接刚建立就断开") ||
                         s.includes("忘记这台电脑的配对")));
  eq("one failure counted", h.run("connFails"), 1);
  eq("gatt disconnected", h.deviceStub.gatt.connected, false);
  eq("device cleared", h.run("device"), null);
  eq("state reset", h.el("state").textContent, "未连接");
  ok("connect button usable again", !h.el("btn-connect").disabled);
  eq("waits: watchdog + four hung attempts' bound timers with three retryMs sleeps (deterministic schedule)",
     JSON.stringify(h.waits()),
     JSON.stringify([60, 60, 15, 60, 15, 60, 15, 60]));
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

// ---------- review p1 建议测试 8: 串口先开、设备后进联机页 ----------
// 「设备先开联机页、再插数据线」的顺序里，固件发 OPEN 时 USB 还没连
// 接，横幅到不了电脑，所以页面在串口打开时乐观地按就绪处理，不能等
// OPEN。之后设备进入联机页送来 OPEN（只记日志）、离开送来 CLOSE（清就
// 绪）、重进再送 OPEN（恢复就绪）——整个生命周期横幅与就绪联动正确。

await test("serial: port opened while the device is outside the online page — optimistic readiness stands, OPEN/CLOSE/OPEN cycle keeps the link in step", async () => {
  const h = makeHarness();
  await h.connectSerial();   // 设备还在别的页面：OPEN 在插线前已经错过
  eq("fresh serial link treated as ready without any banner (it must not wait for an OPEN that was already sent)",
     h.run("linkReady"), true);
  ok("action buttons enabled right after open",
     ["btn-time", "btn-list", "btn-export", "btn-add"].every(id => !h.el(id).disabled));

  // 设备这时才进入联机页：横幅只记录，就绪状态不变
  h.serialPush("OK LINK OPEN\n");
  await h.drain();
  ok("OPEN logged as entering the online page",
     h.logText().some(s => s.includes("设备已进入联机页")));
  eq("readiness unchanged by the banner", h.run("linkReady"), true);
  h.call('$("btn-list").onclick()');
  h.serialPush("OK LIST 0\n");
  await h.drain();
  ok("commands flow once the device page is open",
     h.logText().some(s => s.includes("← OK LIST 0")));

  // 设备离开联机页：CLOSE 清就绪、按钮禁用；重进：OPEN 恢复就绪
  h.serialPush("OK LINK CLOSE\n");
  await h.drain();
  eq("CLOSE clears readiness", h.run("linkReady"), false);
  ok("action buttons disabled after CLOSE",
     ["btn-time", "btn-list", "btn-export", "btn-add"].every(id => h.el(id).disabled));
  h.serialPush("OK LINK OPEN\n");
  await h.drain();
  eq("OPEN restores readiness after re-entry", h.run("linkReady"), true);
  ok("action buttons enabled again after re-entry",
     ["btn-time", "btn-list", "btn-export", "btn-add"].every(id => !h.el(id).disabled));
  h.call('$("btn-list").onclick()');
  h.serialPush("OK LIST 1\n");
  await h.drain();
  ok("commands flow again after re-entry",
     h.logText().some(s => s.includes("← OK LIST 1")));
});

// ---------- review p1 §7: serial disconnect window ----------
// serialDisconnect 先摘 serialPort 标志、再异步关端口；关端口期间
// serialClosing 让两个连接按钮保持禁用并显示「正在断开…」（避免撞上
// 「端口已被占用」或拉起另一种传输），try/finally 保证标志一定复位。

await test("serial disconnect window: both connect buttons stay disabled showing 正在断开… until the port closes, flags reset in the finally", async () => {
  const h = makeHarness();
  await h.connectSerial();
  h.pendWriterClose();   // writer.close 悬住：关端口窗口被拉长到 1 秒上限
  const disc = h.connectSerial();   // 点「断开数据线」
  await sleep(20);
  eq("serialClosing set during the close window", h.run("serialClosing"), true);
  eq("bluetooth button disabled while closing", h.el("btn-connect").disabled, true);
  eq("serial button disabled while closing", h.el("btn-serial").disabled, true);
  eq("go button disabled while closing", h.el("btn-bt-go").disabled, true);
  eq("serial button shows 正在断开…", h.el("btn-serial").textContent, "正在断开…");
  eq("state shows 正在断开…", h.el("state").textContent, "正在断开…");
  eq("action buttons disabled while closing", h.el("btn-list").disabled, true);
  await disc;
  await h.drain();
  eq("serialClosing reset by the finally", h.run("serialClosing"), false);
  eq("state back to 未连接 after the close", h.el("state").textContent, "未连接");
  eq("serial button back to 数据线连接", h.el("btn-serial").textContent, "数据线连接");
  ok("bluetooth button usable again", !h.el("btn-connect").disabled);
  eq("port closed despite the hung writer.close", h.serialClosed(), true);
  eq("teardown order intact through the closing window",
     JSON.stringify(h.serialOps()),
     JSON.stringify(["cancel", "readerRelease", "writerClose", "writerRelease",
                     "rts", "dtr", "close"]));
});

// ---------- 复审 p2 §8: 被动掉线的收尾窗口与用户断开撞车 ----------
// 读循环的收尾也要置 serialClosing：writer.close 卡满 1 秒上限期间，用
// 户点「断开数据线」若不挡住会双重收尾（两条「已断开」、两组放线/关
// 闭）。serialClosing 让 serialDisconnect 在入口直接返回，窗口结束由
// try/finally 保证。

await test("R7: a passive serial drop whose writer.close hangs does not double-teardown when the user clicks 断开数据线 inside the closing window (one 已断开, one RTS/DTR/close set)", async () => {
  const h = makeHarness();
  await h.connectSerial();
  h.pendWriterClose();
  h.serialDrop();   // 读循环收尾：占住 closing 窗口，writer.close 卡满 1 秒上限
  await sleep(20);
  eq("state shows 正在断开… during the passive teardown window",
     h.el("state").textContent, "正在断开…");
  eq("serialClosing set by the read-loop tail", h.run("serialClosing"), true);
  eq("serial button disabled while the tail closes", h.el("btn-serial").disabled, true);
  eq("bluetooth button disabled while the tail closes", h.el("btn-connect").disabled, true);
  await h.connectSerial();   // 用户在窗口内点「断开数据线」→ 入口直接返回
  await h.drain();
  await sleep(1200);   // 等 writer.close 的 1 秒上限走完、被动收尾结束
  eq("exactly one 已断开 (the passive tail, not twice)",
     h.logText().filter(s => s === "已断开").length, 1);
  eq("exactly one teardown set, passive order (no cancel — the user click was absorbed)",
     JSON.stringify(h.serialOps()),
     JSON.stringify(["readerRelease", "writerClose", "writerRelease",
                     "rts", "dtr", "close"]));
  eq("serialClosing reset by the tail's finally", h.run("serialClosing"), false);
  eq("state reset", h.el("state").textContent, "未连接");
  eq("serial button back to 数据线连接", h.el("btn-serial").textContent, "数据线连接");
  ok("bluetooth button usable again", !h.el("btn-connect").disabled);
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
