import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import test from "node:test";
import vm from "node:vm";
import * as ble from "./dist/ble.mjs";
import { BleConsole, JogSender, motorCommand, parseServoLimits, parseServoStatus, servoCalCommand, servoCommand, servoJogCommand, sliderRate } from "./dist/ble.mjs";

const serviceId = "6e400001-b5a3-f393-e0a9-e50e24dcca9e";
const rxId = "6e400002-b5a3-f393-e0a9-e50e24dcca9e";
const txId = "6e400003-b5a3-f393-e0a9-e50e24dcca9e";

async function connectedConsole(writeResponse = () => Promise.resolve()) {
  const writes = [];
  const lines = [];
  const tx = new EventTarget();
  tx.startNotifications = async () => { tx.subscribed = true; };
  const rx = {
    writeValueWithResponse(bytes) {
      writes.push(new TextDecoder().decode(bytes));
      return writeResponse();
    },
  };
  const device = new EventTarget();
  const connection = new BleConsole((line) => lines.push(line), () => writes.push("disconnected"));
  device.gatt = {
    connected: false,
    async connect() {
      this.connected = true;
      return this;
    },
    async getPrimaryService(uuid) {
      assert.equal(uuid, serviceId);
      return {
        async getCharacteristic(id) {
          assert.ok([rxId, txId].includes(id));
          return id === rxId ? rx : tx;
        },
      };
    },
    disconnect() { this.connected = false; },
  };
  await connection.connect({
    async requestDevice(options) {
      assert.deepEqual(options, { filters: [{ name: "Mini Skidi V3.1", services: [serviceId] }] });
      return device;
    },
  });
  assert.equal(tx.subscribed, true);
  return { connection, device, tx, lines, writes };
}

function notify(tx, payload) {
  tx.value = new DataView(new TextEncoder().encode(payload).buffer);
  tx.dispatchEvent(new Event("characteristicvaluechanged"));
}

test("valid bounded commands use the documented motor and servo syntax", () => {
  assert.equal(motorCommand("left", "reverse"), "motor left reverse 100 250");
  assert.equal(motorCommand("right", "forward"), "motor right forward 100 250");
  assert.equal(motorCommand("arm", "up"), "motor arm up 100 250");
  assert.throws(() => motorCommand("arm", "forward"));
  assert.throws(() => motorCommand("toString", "up"));
  assert.equal(servoCommand("bucket", 0), "servo bucket 0");
  assert.equal(servoCommand("fork", 180), "servo fork 180");
  for (const angle of [-1, 180.5, 181, NaN, "90"]) {
    assert.throws(() => servoCommand("bucket", angle));
  }
});

test("notifications assemble split CRLF lines and drop incomplete data on disconnect", async () => {
  const { connection, device, tx, lines, writes } = await connectedConsole();
  notify(tx, "STATUS fault=clear, B");
  assert.deepEqual(lines, []);
  notify(tx, "LE=authenticated, interval_us=30000\r\nSTOP all acknowledged\npart");
  assert.deepEqual(lines, ["STATUS fault=clear, BLE=authenticated, interval_us=30000", "STOP all acknowledged"]);
  device.dispatchEvent(new Event("gattserverdisconnected"));
  notify(tx, "ial\n");
  assert.equal(lines.length, 2);
  assert.deepEqual(writes, ["disconnected"]);
  await assert.rejects(connection.send("status"), /Nincs Bluetooth/);
});

test("pairing retries only status after a rejected write and requires authenticated firmware status", async () => {
  const { connection, tx, writes } = await connectedConsole(() => {
    if (writes.length === 1) return Promise.reject(new Error("Insufficient authentication"));
    if (writes.length === 2) notify(tx, "STATUS fault=clear, BLE=pairing, interval_us=30000\n");
    if (writes.length === 3) notify(tx, "STATUS fault=clear, BLE=authenticated, interval_us=30000\n");
    return Promise.resolve();
  });
  const status = await connection.authenticate({ retryMs: 1, timeoutMs: 250 });
  assert.equal(status, "STATUS fault=clear, BLE=authenticated, interval_us=30000");
  assert.deepEqual(writes, ["status", "status", "status"]);
});

test("actual disconnection cancels a pairing probe and never writes to the disconnected client", async () => {
  let releaseProbe;
  const { connection, device, writes } = await connectedConsole(() =>
    new Promise((resolve) => { releaseProbe = resolve; }));
  const auth = connection.authenticate({ retryMs: 1, timeoutMs: 250 });
  device.dispatchEvent(new Event("gattserverdisconnected"));
  await assert.rejects(auth, /megszakadt/);
  releaseProbe();
  await new Promise((resolve) => setTimeout(resolve, 10));
  assert.deepEqual(writes, ["status", "disconnected"]);
});

test("pairing expires even while the initial protected write is pending", async () => {
  let releaseProbe;
  const { connection, writes } = await connectedConsole(() =>
    new Promise((resolve) => { releaseProbe = resolve; }));
  await assert.rejects(connection.authenticate({ retryMs: 1, timeoutMs: 10 }), { name: "TimeoutError" });
  releaseProbe();
  await new Promise((resolve) => setTimeout(resolve, 10));
  assert.deepEqual(writes, ["status"]);
  connection.disconnect();
});

test("STOP gets the next write, and a long motion is written once without splitting", async () => {
  let releaseMotion;
  const { connection, writes } = await connectedConsole(() =>
    writes.length === 1 ? new Promise((resolve) => { releaseMotion = resolve; }) : Promise.resolve());
  const motor = motorCommand("right", "reverse");
  assert.ok(motor.length > 20);
  const motion = connection.send(motor);
  const stop = connection.stop();
  assert.equal(connection.stop(), stop);
  await assert.rejects(connection.send("status"), /folyamatban/);
  assert.deepEqual(writes, [motor]);
  releaseMotion();
  await Promise.all([motion, stop]);
  assert.deepEqual(writes, [motor, "stop all"]);
});

test("a disconnection during a write discards the queued STOP and prevents further writes", async () => {
  let failMotion;
  const { connection, device, writes } = await connectedConsole(() =>
    new Promise((_, reject) => { failMotion = reject; }));
  const motion = connection.send("status");
  const stop = connection.stop();
  device.dispatchEvent(new Event("gattserverdisconnected"));
  failMotion(new Error("GATT closed"));
  await assert.rejects(motion, /GATT closed/);
  await assert.rejects(stop, /Nincs Bluetooth/);
  assert.deepEqual(writes, ["status", "disconnected"]);
});

test("the shell caches the canonical root instead of the redirecting index and serves offline navigation", async () => {
  const scope = "https://mini-skidi.example/app/";
  const handlers = {};
  const cached = new Map();
  const events = [];
  const cache = {
    async addAll(requests) {
      for (const request of requests) {
        assert.notEqual(request.url, scope + "index.html");
        const path = new URL(request.url).pathname.replace("/app/", "") || "index.html";
        cached.set(request.url, await readFile(new URL(`./dist/${path}`, import.meta.url)));
      }
    },
    async match(key) { return cached.get(typeof key === "string" ? key : key.url); },
  };
  vm.runInNewContext(await readFile(new URL("./dist/sw.js", import.meta.url), "utf8"), {
    self: {
      registration: { scope },
      addEventListener(name, callback) { handlers[name] = callback; },
      skipWaiting() { events.push("skipWaiting"); },
      clients: { async claim() { events.push("claim"); } },
    },
    URL,
    Request,
    caches: { async open() { return cache; }, async keys() { return []; } },
    fetch() { throw new Error("offline"); },
  });
  let installed;
  handlers.install({ waitUntil(promise) { installed = promise; } });
  await installed;
  let activated;
  handlers.activate({ waitUntil(promise) { activated = promise; } });
  await activated;
  // A new version must take over open pages at once instead of waiting for every tab to close.
  assert.deepEqual(events, ["skipWaiting", "claim"]);
  assert.equal(cached.size, 7);
  assert.ok(cached.has(scope));
  let response;
  const offlineRequest = (url, mode) => handlers.fetch({
    request: { url, mode, method: "GET" },
    respondWith(promise) { response = promise; },
  });
  offlineRequest(scope + "?qr=1", "navigate");
  assert.match((await response).toString(), /Mini Skidi V3\.1/);
  offlineRequest(scope + "index.html", "navigate");
  assert.match((await response).toString(), /Mini Skidi V3\.1/);
  offlineRequest(scope + "ble.mjs", "cors");
  assert.match((await response).toString(), /writeValueWithResponse/);
});

test("servoJogCommand formats, rounds, clamps and normalises negative zero", () => {
  assert.equal(servoJogCommand(0, 0), "servojog 0 0");
  assert.equal(servoJogCommand(12, -34), "servojog 12 -34");
  assert.equal(servoJogCommand(12.4, -33.6), "servojog 12 -34");
  assert.equal(servoJogCommand(250, -250), "servojog 100 -100");
  assert.equal(servoJogCommand(-0.4, -0), "servojog 0 0");
  assert.equal(servoJogCommand(-0, 0.2), "servojog 0 0");
  for (const bad of [NaN, Infinity, -Infinity, undefined, "5"]) {
    assert.throws(() => servoJogCommand(bad, 0), /Érvénytelen/);
    assert.throws(() => servoJogCommand(0, bad), /Érvénytelen/);
  }
});

test("sliderRate has a deadzone, a floor above the servo deadband, a linear ramp and a cap", () => {
  // Deadzone (inclusive) stops the servo.
  for (const x of [0, 0.03, -0.08, 0.08]) assert.equal(sliderRate(x), 0);
  assert.equal(sliderRate(0.09), 10); // just outside: the floor, never below it
  assert.equal(sliderRate(-0.09), -10);
  // Full deflection gives the cap, either way.
  assert.equal(sliderRate(1), 25);
  assert.equal(sliderRate(-1), -25);
  assert.equal(sliderRate(1, { capPercent: 100 }), 100);
  assert.equal(sliderRate(-1, { capPercent: 50 }), -50);
  // Linear: halfway between deadzone and full deflection is halfway floor..cap.
  assert.equal(sliderRate(0.54, { capPercent: 100 }), 55);
  assert.equal(sliderRate(-0.54, { capPercent: 100 }), -55);
  assert.equal(sliderRate(0.54, { capPercent: 50, floorPercent: 0 }), 25);
  // Strictly linear before rounding: equal steps in x give (nearly) equal steps in rate.
  const a = sliderRate(0.3, { capPercent: 100 });
  const b = sliderRate(0.5, { capPercent: 100 });
  const c = sliderRate(0.7, { capPercent: 100 });
  assert.ok(Math.abs((b - a) - (c - b)) <= 1, `${a} ${b} ${c}`);
  // Monotonic and sign-symmetric, always within floor..cap once outside the deadzone.
  let previous = 0;
  for (let x = 0.09; x <= 1.0001; x += 0.01) {
    const rate = sliderRate(x, { capPercent: 60 });
    assert.ok(rate >= previous && rate >= 10 && rate <= 60, `${x} gave ${rate}`);
    assert.equal(sliderRate(-x, { capPercent: 60 }), -rate);
    previous = rate;
  }
  // Out of range deflection is clamped.
  assert.equal(sliderRate(7), 25);
  assert.equal(sliderRate(-7, { capPercent: 100 }), -100);
  // Options: custom deadzone and floor.
  assert.equal(sliderRate(0.2, { deadzone: 0.2 }), 0);
  assert.equal(sliderRate(0.21, { deadzone: 0.2, floorPercent: 5 }), 5);
});

test("sliderRate never returns -0 or a non-finite number and copes with odd input and options", () => {
  for (const x of [NaN, Infinity, -Infinity, undefined, null, "0.5", {}]) {
    const rate = sliderRate(x);
    if (Number.isFinite(x)) continue;
    assert.equal(Object.is(rate, 0), true, `${String(x)} gave ${rate}`);
  }
  assert.equal(Object.is(sliderRate(-0), 0), true);
  assert.equal(Object.is(sliderRate(-0.05), 0), true);
  assert.equal(Object.is(sliderRate(-1, { capPercent: 0 }), 0), true);
  assert.equal(Object.is(sliderRate(-0.5, { capPercent: -5 }), 0), true);
  // A cap below the floor lowers the floor: the result is then the cap everywhere outside the deadzone.
  assert.equal(sliderRate(0.09, { capPercent: 6 }), 6);
  assert.equal(sliderRate(1, { capPercent: 6 }), 6);
  assert.equal(sliderRate(-0.5, { capPercent: 6, floorPercent: 20 }), -6);
  // The cap is clamped to 0..100.
  assert.equal(sliderRate(1, { capPercent: 250 }), 100);
  assert.equal(sliderRate(1, { capPercent: NaN }), 0);
});

test("servo status lines give the last signal angle unless the position is unknown", () => {
  assert.deepEqual(
    parseServoStatus("  servo bucket: signal on, last signal=100.000 deg/1555 us, GPIO20"),
    { servo: "bucket", degrees: 100 });
  assert.deepEqual(
    parseServoStatus("servo fork: signal off, last signal=49.5 deg/1275 us, GPIO21"),
    { servo: "fork", degrees: 49.5 });
  assert.deepEqual(
    parseServoStatus("  servo bucket: signal off, last signal=100.000 deg/1555 us (position unknown), GPIO20"),
    { servo: "bucket", degrees: null });
  assert.deepEqual(parseServoStatus("  servo fork: signal off, no signal yet (position unknown), GPIO21"), { servo: "fork", degrees: null });
  assert.equal(parseServoStatus("SERVO bucket: signal timeout"), undefined);
  assert.equal(parseServoStatus("STATUS fault=clear, BLE=authenticated, interval_us=30000"), undefined);
});

function fakeJogClient({ send = () => Promise.resolve(), connected = true } = {}) {
  const log = [];
  const state = { concurrent: 0, maxConcurrent: 0 };
  const client = {
    connected,
    log,
    state,
    async send(command) {
      if (state.concurrent > 0) throw new Error("Egy Bluetooth-parancs már folyamatban van.");
      state.concurrent += 1;
      state.maxConcurrent = Math.max(state.maxConcurrent, state.concurrent);
      log.push(command);
      try {
        return await send(command, log.length);
      } finally {
        state.concurrent -= 1;
      }
    },
    stop() {
      log.push("stop all");
      return Promise.resolve();
    },
  };
  return client;
}

const wait = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

test("JogSender sends at once, then about every interval, and the same state is resent", async () => {
  const client = fakeJogClient();
  const sender = new JogSender(client, { intervalMs: 20 });
  sender.set(50, 0);
  assert.deepEqual(client.log, ["servojog 50 0"]);
  await wait(110);
  assert.ok(client.log.length >= 4 && client.log.length <= 7, `sent ${client.log.length}`);
  assert.ok(client.log.every((command) => command === "servojog 50 0"));
  sender.set(0, 0);
  await wait(30);
  sender.close();
});

test("JogSender never has two writes in flight and then sends only the latest state", async () => {
  let release;
  const client = fakeJogClient({
    send: (command, count) => (count === 1 ? new Promise((resolve) => { release = resolve; }) : Promise.resolve()),
  });
  const sender = new JogSender(client, { intervalMs: 5 });
  sender.set(10, 0);
  await wait(30);
  for (const value of [20, 30, 40, 50]) sender.set(value, -value);
  await wait(30);
  assert.deepEqual(client.log, ["servojog 10 0"]);
  release();
  await wait(30);
  assert.equal(client.log[1], "servojog 50 -50");
  assert.ok(!client.log.includes("servojog 20 -20") && !client.log.includes("servojog 30 -30"));
  assert.equal(client.state.maxConcurrent, 1);
  sender.set(0, 0);
  await wait(30);
  sender.close();
});

test("JogSender releases with one zero write, waits for a write in flight, then stays idle", async () => {
  let release;
  const client = fakeJogClient({
    send: (command, count) => (count === 1 ? new Promise((resolve) => { release = resolve; }) : Promise.resolve()),
  });
  let settled = 0;
  const sender = new JogSender(client, { intervalMs: 5, onSettled: () => { settled += 1; } });
  sender.set(30, 30);
  sender.set(0, 0);
  sender.set(0, 0);
  await wait(20);
  assert.deepEqual(client.log, ["servojog 30 30"]);
  assert.equal(sender.active, true);
  release();
  await wait(40);
  assert.deepEqual(client.log, ["servojog 30 30", "servojog 0 0"]);
  assert.equal(settled, 1);
  assert.equal(sender.active, false);
  await wait(40);
  sender.set(0, 0);
  await wait(20);
  assert.deepEqual(client.log, ["servojog 30 30", "servojog 0 0"]);
  assert.equal(client.state.maxConcurrent, 1);
  sender.close();
});

test("JogSender sends nothing while idle or for a zero that was never preceded by motion", async () => {
  const client = fakeJogClient();
  const sender = new JogSender(client, { intervalMs: 5 });
  sender.set(0, 0);
  sender.set(-0, 0.3);
  await wait(30);
  assert.deepEqual(client.log, []);
  assert.equal(sender.active, false);
  sender.close();
});

test("JogSender survives rejected writes and keeps the loop running", async () => {
  const client = fakeJogClient({
    send: (command, count) => (count <= 2 ? Promise.reject(new Error("GATT busy")) : Promise.resolve()),
  });
  const sender = new JogSender(client, { intervalMs: 5 });
  sender.set(0, 40);
  await wait(60);
  assert.ok(client.log.length >= 4, `sent ${client.log.length}`);
  assert.ok(client.log.every((command) => command === "servojog 0 40"));
  sender.set(0, 0);
  await wait(30);
  assert.equal(client.log.at(-1), "servojog 0 0");
  sender.close();
});

test("JogSender retries a failed zero at most three times and not when newer motion exists", async () => {
  const client = fakeJogClient({ send: (command) => (command === "servojog 0 0" ? Promise.reject(new Error("fail")) : Promise.resolve()) });
  let settled = 0;
  const sender = new JogSender(client, { intervalMs: 5, onSettled: () => { settled += 1; } });
  sender.set(20, 0);
  sender.set(0, 0);
  await wait(120);
  assert.equal(client.log.filter((command) => command === "servojog 0 0").length, 4); // first try plus 3 retries
  assert.equal(settled, 1);
  assert.equal(sender.active, false);
  sender.close();

  const second = fakeJogClient({ send: (command) => (command === "servojog 0 0" ? Promise.reject(new Error("fail")) : Promise.resolve()) });
  const other = new JogSender(second, { intervalMs: 30 });
  other.set(20, 0);
  await wait(5);
  other.set(0, 0);
  await wait(5);
  other.set(-60, 0); // newer motion supersedes the zero retry
  await wait(10);
  const zeroes = second.log.filter((command) => command === "servojog 0 0").length;
  assert.equal(zeroes, 1);
  assert.ok(second.log.includes("servojog -60 0"));
  other.set(0, 0);
  await wait(200);
  other.close();
});

test("JogSender.stop() preempts: no jog write follows and stop all is sent", async () => {
  const client = fakeJogClient();
  const sender = new JogSender(client, { intervalMs: 5 });
  sender.set(40, 40);
  await wait(12);
  await sender.stop();
  const count = client.log.length;
  assert.equal(client.log.at(-1), "stop all");
  await wait(40);
  assert.equal(client.log.length, count);
  assert.equal(sender.active, false);
  sender.close();
});

test("JogSender stops writing on close or a disconnected client and BleConsole never writes after disconnect", async () => {
  const client = fakeJogClient();
  const sender = new JogSender(client, { intervalMs: 5 });
  sender.set(40, 0);
  await wait(12);
  const before = client.log.length;
  sender.close();
  sender.set(40, 0);
  await wait(30);
  assert.equal(client.log.length, before);

  const dropping = fakeJogClient();
  const second = new JogSender(dropping, { intervalMs: 5 });
  second.set(40, 0);
  await wait(12);
  dropping.connected = false;
  const written = dropping.log.length;
  await wait(30);
  assert.equal(dropping.log.length, written);
  second.set(40, 0);
  second.set(0, 0);
  await wait(20);
  assert.equal(dropping.log.length, written);

  const { connection, device, writes } = await connectedConsole();
  const real = new JogSender(connection, { intervalMs: 5 });
  real.set(0, 70);
  await wait(12);
  assert.ok(connection.connected);
  device.dispatchEvent(new Event("gattserverdisconnected"));
  assert.equal(connection.connected, false);
  const afterDisconnect = writes.length;
  real.set(0, 70);
  await wait(30);
  assert.equal(writes.length, afterDisconnect);
  assert.equal(writes.at(-1), "disconnected");
  assert.ok(writes.slice(0, -1).every((command) => command === "servojog 0 70"));
});

test("JogSender over BleConsole leaves one write in flight and swallows the single-write guard", async () => {
  let release;
  const { connection, writes } = await connectedConsole(() =>
    writes.length === 1 ? new Promise((resolve) => { release = resolve; }) : Promise.resolve());
  const sender = new JogSender(connection, { intervalMs: 5 });
  sender.set(60, 0);
  await wait(25);
  assert.deepEqual(writes, ["servojog 60 0"]);
  await assert.rejects(connection.send("status"), /folyamatban/);
  release();
  await wait(25);
  assert.ok(writes.length >= 2);
  sender.stop();
  await wait(10);
  assert.equal(writes.at(-1), "stop all");
  sender.close();
});

test("servoCalCommand formats the three actions for both servos and rejects anything else", () => {
  assert.equal(servoCalCommand("bucket", "min"), "servocal bucket min");
  assert.equal(servoCalCommand("bucket", "max"), "servocal bucket max");
  assert.equal(servoCalCommand("fork", "reset"), "servocal fork reset");
  for (const [servo, action] of [["arm", "min"], ["bucket", "mid"], ["bucket", undefined], [undefined, "min"], ["bucket", "min 5"], ["Fork", "max"]]) {
    assert.throws(() => servoCalCommand(servo, action), /Érvénytelen/);
  }
});

test("servo limits lines parse calibrated and default entries and nothing else", () => {
  assert.deepEqual(
    parseServoLimits("  servo limits: bucket 2..178 (calibrated), fork 0..90 (default)"),
    { bucket: { min: 2, max: 178, calibrated: true }, fork: { min: 0, max: 90, calibrated: false } });
  assert.deepEqual(
    parseServoLimits("servo limits: bucket 0..180 (default), fork 14..76 (calibrated)"),
    { bucket: { min: 0, max: 180, calibrated: false }, fork: { min: 14, max: 76, calibrated: true } });
  for (const garbage of [
    "", "servo limits: nonsense", "  servo bucket: signal off, last signal=100.000 deg/1555 us, GPIO20",
    "servo limits: bucket 2..178 (calibrated)", "servo limits: bucket 2..178 (custom), fork 0..90 (default)",
    "servo limits: bucket -2..178 (calibrated), fork 0..90 (default)", "CAL bucket min=12",
  ]) assert.equal(parseServoLimits(garbage), undefined, garbage);
});

// Runs the real app.mjs against the real ble.mjs in a fake DOM and a fake BLE device.
const html = await readFile(new URL("./dist/index.html", import.meta.url), "utf8");

async function loadApp({ angles = { bucket: 100, fork: 50 }, limits = "  servo limits: bucket 0..180 (default), fork 0..90 (default)", calReply = (command) => `CAL ${command.split(" ").slice(1, 3).join(" ")}` } = {}) {
  const knownIds = new Set([...html.matchAll(/\bid="([^"]+)"/g)].map((match) => match[1]));
  const element = (id) => {
    const listeners = {};
    return {
      id, listeners, textContent: "", disabled: false, hidden: false, checked: false, value: "", dataset: {}, style: {},
      clientWidth: 72, clientHeight: 200, offsetWidth: 56, offsetHeight: 50,
      addEventListener(name, callback) { (listeners[name] ??= []).push(callback); },
      setAttribute(name, value) { this[`attr:${name}`] = value; },
      getBoundingClientRect: () => ({ left: 0, top: 0, width: 200, height: 200 }),
      setPointerCapture() {},
      async fire(name, event = {}) { for (const callback of listeners[name] ?? []) await callback({ preventDefault() {}, ...event }); },
    };
  };
  const elements = new Map();
  const byId = (id) => {
    assert.ok(knownIds.has(id), `app.mjs uses id "${id}" that index.html lacks`);
    if (!elements.has(id)) elements.set(id, element(id));
    return elements.get(id);
  };
  const radios = (name, values, checked) => values.map((value) => Object.assign(element(`${name}-${value}`), { value, checked: value === checked }));
  const calRadios = radios("cal-servo", ["", "bucket", "fork"], "");
  for (const value of ["", "bucket", "fork"]) assert.ok(html.includes(`name="cal-servo" value="${value}"`));
  const timers = new Map();
  let nextTimer = 1;
  let now = 0;
  const clock = {
    setTimeout(callback, ms) { const id = nextTimer++; timers.set(id, { callback, at: now + ms }); return id; },
    clearTimeout(id) { timers.delete(id); },
    advance(ms) {
      now += ms;
      for (const [id, timer] of [...timers]) if (timer.at <= now && timers.delete(id)) timer.callback();
    },
  };
  const documentListeners = {};
  const document = {
    visibilityState: "visible",
    getElementById: byId,
    addEventListener(name, callback) { (documentListeners[name] ??= []).push(callback); },
    querySelectorAll(selector) {
      assert.equal(selector === 'input[name="jog-speed"]', false, "there is no speed selector any more");
      if (selector === 'input[name="cal-servo"]') return calRadios;
      return [];
    },
  };

  const writes = [];
  const state = { angles: { ...angles }, limits, calReply };
  const tx = new EventTarget();
  tx.startNotifications = async () => {};
  const emit = (lines) => setTimeout(() => {
    tx.value = new DataView(new TextEncoder().encode(lines.map((line) => `${line}\n`).join("")).buffer);
    tx.dispatchEvent(new Event("characteristicvaluechanged"));
  }, 0);
  const statusLines = () => [
    "STATUS fault=clear, BLE=authenticated, interval_us=30000",
    ...["bucket", "fork"].map((servo) => (state.angles[servo] === undefined ?
      `  servo ${servo}: signal off, no signal yet (position unknown), GPIO20` :
      `  servo ${servo}: signal off, last signal=${state.angles[servo].toFixed(3)} deg/1555 us, GPIO20`)),
    ...(state.limits ? [state.limits] : []),
  ];
  const rx = {
    async writeValueWithResponse(bytes) {
      const command = new TextDecoder().decode(bytes);
      writes.push(command);
      if (command === "status") emit(statusLines());
      else if (command.startsWith("servocal ")) { const reply = state.calReply(command); if (reply) emit([reply]); }
    },
  };
  const device = new EventTarget();
  device.gatt = {
    connected: false,
    async connect() { this.connected = true; return this; },
    async getPrimaryService() { return { async getCharacteristic(id) { return id === rxId ? rx : tx; } }; },
    disconnect() { this.connected = false; },
  };
  const navigator = { bluetooth: { requestDevice: async () => device } };
  const windowListeners = {};
  const window = { isSecureContext: true, addEventListener(name, callback) { (windowListeners[name] ??= []).push(callback); } };
  const source = (await readFile(new URL("./dist/app.mjs", import.meta.url), "utf8")).replace(/^import .* from "\.\/ble\.mjs";$/m, `const { ${Object.keys(ble).join(", ")} } = __ble;`);
  assert.ok(source.includes("__ble"), "the import line of app.mjs was not recognised");
  vm.runInNewContext(source, { __ble: ble, document, window, navigator, performance, ...clock });

  const settle = () => wait(25);
  const app = {
    writes, state, clock, document,
    fireWindow(name) { for (const callback of windowListeners[name] ?? []) callback({}); },
    fireDocument(name) { for (const callback of documentListeners[name] ?? []) callback({}); },
 calRadios, settle,
    el: byId,
    text: (id) => byId(id).textContent,
    async connect() { await byId("connect").fire("click"); await settle(); },
    async select(servo) {
      for (const radio of calRadios) radio.checked = radio.value === servo;
      await calRadios.find((radio) => radio.value === servo).fire("change");
    },
    async press(id) { await byId(id).fire("click"); await settle(); },
    // A touch on one joystick: value -1..1 (up positive); the track is 200 px tall, the knob travels +-75 px.
    async hold(servo, value, pointerId = servo === "bucket" ? 1 : 2) {
      await byId(`${servo}-track`).fire("pointerdown", { pointerId, pointerType: "touch", clientX: 36, clientY: 100 - value * 75 });
    },
    async drag(servo, value, pointerId = servo === "bucket" ? 1 : 2) {
      await byId(`${servo}-track`).fire("pointermove", { pointerId, pointerType: "touch", clientX: 36, clientY: 100 - value * 75 });
    },
    async release(servo, pointerId = servo === "bucket" ? 1 : 2, name = "pointerup") {
      await byId(`${servo}-track`).fire(name, { pointerId });
      await settle();
    },
    jogWrites: () => writes.filter((command) => command.startsWith("servojog ")),
    knob: (servo) => byId(`${servo}-knob`).style.transform,
    async refresh() { await byId("status").fire("click"); await settle(); },
  };
  return app;
}

test("page wiring: calibration buttons stay disabled until connected, a servo is selected and its angle is known", async () => {
  const app = await loadApp({ angles: { bucket: undefined, fork: 50 } });
  const buttons = ["cal-min", "cal-max", "cal-reset"];
  const disabled = () => buttons.map((id) => app.el(id).disabled);
  assert.deepEqual(disabled(), [true, true, true]);
  await app.connect();
  assert.equal(app.text("connection"), "Bluetooth csatlakoztatva");
  assert.deepEqual(app.writes, ["status", "status"]); // authentication probe, then one angle and limits refresh
  assert.deepEqual(disabled(), [true, true, true]); // no servo selected yet
  await app.select("bucket");
  assert.equal(app.text("cal-angle"), "Becsült szög: ismeretlen");
  assert.deepEqual(disabled(), [true, true, true]);
  assert.equal(app.el("cal-hint").hidden, false);
  assert.ok(html.includes('id="cal-hint" class="hint" hidden>Előbb mozgasd meg a szervót.<'));
  for (const id of buttons) await app.press(id);
  assert.deepEqual(app.writes, ["status", "status"]); // clicking while unknown writes nothing
  await app.select("fork");
  assert.deepEqual(disabled(), [false, false, false]);
  assert.equal(app.el("cal-hint").hidden, true);
  assert.equal(app.text("cal-angle"), "Becsült szög: 50°");
  assert.equal(app.text("cal-limits"), "Határok: 0°–90° (gyári)");
});

test("page wiring: the main readout shows estimated angles with their limits", async () => {
  const app = await loadApp({ limits: "  servo limits: bucket 2..178 (calibrated), fork 0..90 (default)" });
  assert.equal(app.text("jog-angles"), "Kanál ≈ ismeretlen · Villa ≈ ismeretlen");
  await app.connect();
  assert.equal(app.text("jog-angles"), "Kanál ≈ 100° [2–178°] · Villa ≈ 50° [0–90°]");
  await app.select("bucket");
  assert.equal(app.text("cal-limits"), "Határok: 2°–178° (kalibrált)");
});

test("page wiring: min and max send exactly one servocal command and then exactly one status", async () => {
  const app = await loadApp();
  await app.connect();
  await app.select("bucket");
  app.writes.length = 0;
  app.state.angles.bucket = 12;
  app.state.limits = "  servo limits: bucket 14..180 (calibrated), fork 0..90 (default)";
  await app.press("cal-min");
  assert.deepEqual(app.writes, ["servocal bucket min", "status"]);
  assert.equal(app.text("feedback"), "ESP: CAL bucket min");
  assert.equal(app.text("cal-limits"), "Határok: 14°–180° (kalibrált)");
  assert.equal(app.text("cal-angle"), "Becsült szög: 12°");
  assert.equal(app.el("cal-min").disabled, false); // pending is over
  app.writes.length = 0;
  await app.select("fork");
  await app.press("cal-max");
  assert.deepEqual(app.writes, ["servocal fork max", "status"]);
});

test("page wiring: a rejection is shown as is, still followed by one status, and a missing reply times out into one status", async () => {
  const app = await loadApp({ calReply: () => "Command rejected: position unknown; move the servo first. Type 'help'." });
  await app.connect();
  await app.select("fork");
  app.writes.length = 0;
  await app.press("cal-max");
  assert.deepEqual(app.writes, ["servocal fork max", "status"]);
  assert.equal(app.text("feedback"), "ESP: Command rejected: position unknown; move the servo first. Type 'help'.");

  const silent = await loadApp({ calReply: () => undefined });
  await silent.connect();
  await silent.select("fork");
  silent.writes.length = 0;
  await silent.press("cal-min");
  assert.deepEqual(silent.writes, ["servocal fork min"]);
  assert.equal(silent.el("cal-min").disabled, true); // still waiting for the reply
  silent.clock.advance(3500);
  await silent.settle();
  assert.deepEqual(silent.writes, ["servocal fork min", "status"]);
  assert.match(silent.text("feedback"), /Nem érkezett válasz a kalibrálási parancsra/);
  assert.equal(silent.el("cal-min").disabled, false);
});

test("page wiring: Gyári határok needs two presses within four seconds", async () => {
  const app = await loadApp();
  await app.connect();
  await app.select("bucket");
  app.writes.length = 0;
  assert.equal(app.text("cal-reset"), "Gyári határok");
  await app.press("cal-reset");
  assert.deepEqual(app.writes, []);
  assert.equal(app.text("cal-reset"), "Biztos?");
  app.clock.advance(4000); // the arming expires
  assert.equal(app.text("cal-reset"), "Gyári határok");
  await app.press("cal-reset");
  assert.deepEqual(app.writes, []);
  await app.press("cal-reset");
  assert.deepEqual(app.writes, ["servocal bucket reset", "status"]);
  assert.equal(app.text("feedback"), "ESP: CAL bucket reset");
  assert.equal(app.text("cal-reset"), "Gyári határok");
  // switching the servo or pressing another button disarms
  app.writes.length = 0;
  await app.press("cal-reset");
  assert.equal(app.text("cal-reset"), "Biztos?");
  await app.select("fork");
  assert.equal(app.text("cal-reset"), "Gyári határok");
  await app.press("cal-reset");
  await app.press("cal-min");
  assert.deepEqual(app.writes.filter((command) => command.startsWith("servocal")), ["servocal fork min"]);
  assert.equal(app.text("cal-reset"), "Gyári határok");
});

test("page wiring: full deflection is 100 %, the calibration cap is 20 % and the buttons wait for a held joystick", async () => {
  const app = await loadApp();
  await app.connect();
  await app.hold("bucket", 1);
  assert.equal(app.text("bucket-value"), "+100 %");
  assert.equal(app.text("fork-value"), "0 %");
  await app.release("bucket");
  await app.select("bucket");
  assert.equal(app.el("cal-note").hidden, false);
  assert.ok(!app.el("cal-note").textContent.match(/lassú|közepes|gyors|Sebesség/));
  app.writes.length = 0;
  await app.hold("bucket", 1);
  assert.equal(app.text("bucket-value"), "+20 %");
  await wait(10);
  assert.equal(app.writes[0], "servojog 20 0");
  assert.equal(app.el("cal-min").disabled, true); // held
  await app.press("cal-min");
  assert.ok(!app.writes.some((command) => command.startsWith("servocal")));
  await app.release("bucket");
  assert.deepEqual(app.writes.slice(-2), ["servojog 0 0", "status"]); // one angle refresh after the joysticks settle
  assert.equal(app.el("cal-min").disabled, false);
  await app.select(""); // back to normal
  assert.equal(app.el("cal-note").hidden, true);
  await app.hold("fork", 1);
  assert.equal(app.text("fork-value"), "+100 %");
  await app.release("fork");
});

test("there is no speed selector: no element or radio named speed / jog-speed and no speed words in index.html", () => {
  assert.ok(!/id="speed"/.test(html));
  assert.ok(!/name="jog-speed"/.test(html));
  assert.ok(!/name="[^"]*speed[^"]*"/i.test(html));
  assert.ok(!/<legend>Sebesség<\/legend>/.test(html));
  assert.ok(!/lassú|közepes|\bgyors\b/.test(html));
  assert.ok(html.includes("teljes kitérítésnél legfeljebb 30 °/s"));
});

test("page wiring: the knob position is the amplitude and the percent is linear between the floor and the cap", async () => {
  const app = await loadApp();
  await app.connect();
  assert.equal(app.text("bucket-value"), "0 %");
  await app.hold("bucket", 0.05); // inside the deadzone
  assert.equal(app.text("bucket-value"), "0 %");
  assert.equal(app.knob("bucket"), "translateY(-3.8px)");
  await app.drag("bucket", 0.081); // just outside the deadzone: the 8 % floor
  assert.equal(app.text("bucket-value"), "+8 %");
  await app.drag("bucket", 0.54);
  assert.equal(app.text("bucket-value"), "+54 %");
  assert.equal(app.knob("bucket"), "translateY(-40.5px)");
  await app.drag("bucket", -0.54);
  assert.equal(app.text("bucket-value"), "-54 %");
  assert.equal(app.knob("bucket"), "translateY(40.5px)");
  await app.drag("bucket", 3); // dragging past the end is clamped
  assert.equal(app.text("bucket-value"), "+100 %");
  assert.equal(app.knob("bucket"), "translateY(-75.0px)");
  await wait(120);
  assert.equal(app.jogWrites().at(-1), "servojog 100 0");
  await app.release("bucket");
  assert.equal(app.knob("bucket"), "translateY(0.0px)");
  assert.equal(app.text("bucket-value"), "0 %");
  assert.equal(app.jogWrites().at(-1), "servojog 0 0");
});

test("page wiring: two simultaneous pointers drive both servos, releasing one keeps the other, both released sends 0 0 once", async () => {
  const app = await loadApp();
  await app.connect();
  app.writes.length = 0;
  await app.hold("bucket", 1); // 100
  await app.hold("fork", -0.54); // -54
  assert.equal(app.text("bucket-value"), "+100 %");
  assert.equal(app.text("fork-value"), "-54 %");
  await wait(10);
  assert.deepEqual(app.jogWrites(), ["servojog 100 0"]); // the second write is paced by the single-in-flight sender
  await wait(120);
  assert.equal(app.jogWrites().at(-1), "servojog 100 -54");
  // Moving the first one does not disturb the second one.
  await app.drag("bucket", 0.54);
  await wait(120);
  assert.equal(app.jogWrites().at(-1), "servojog 54 -54");
  assert.equal(app.text("fork-value"), "-54 %");
  // Releasing the bucket keeps the fork value.
  await app.release("bucket");
  await wait(120);
  assert.equal(app.jogWrites().at(-1), "servojog 0 -54");
  assert.equal(app.text("bucket-value"), "0 %");
  assert.equal(app.text("fork-value"), "-54 %");
  assert.ok(!app.jogWrites().includes("servojog 0 0"));
  // A stale pointer id on the released track does nothing; the fork still moves.
  await app.drag("bucket", 1, 1);
  assert.equal(app.text("bucket-value"), "0 %");
  await app.drag("fork", 1);
  await wait(120);
  assert.equal(app.jogWrites().at(-1), "servojog 0 100");
  // Releasing the last one sends exactly one zero, then nothing.
  await app.release("fork");
  await wait(250);
  assert.equal(app.jogWrites().filter((command) => command === "servojog 0 0").length, 1);
  assert.equal(app.jogWrites().at(-1), "servojog 0 0");
});

test("page wiring: each joystick only follows its own pointer", async () => {
  const app = await loadApp();
  await app.connect();
  await app.hold("bucket", 0.54, 7);
  await app.hold("fork", -0.54, 8);
  // Events of the other finger's id on a track are ignored.
  await app.drag("bucket", 1, 8);
  await app.drag("fork", 1, 7);
  assert.equal(app.text("bucket-value"), "+54 %");
  assert.equal(app.text("fork-value"), "-54 %");
  await app.release("bucket", 8); // wrong id: nothing is released
  assert.equal(app.text("bucket-value"), "+54 %");
  await app.release("bucket", 7);
  assert.equal(app.text("bucket-value"), "0 %");
  assert.equal(app.text("fork-value"), "-54 %");
  await app.release("fork", 8);
});

test("page wiring: calibration buttons wait while either joystick is held or settling", async () => {
  const app = await loadApp();
  await app.connect();
  await app.select("bucket");
  const disabled = () => app.el("cal-min").disabled;
  assert.equal(disabled(), false);
  await app.hold("fork", 1);
  assert.equal(disabled(), true);
  await app.hold("bucket", 1);
  await app.release("fork");
  assert.equal(disabled(), true); // the bucket is still held
  await app.release("bucket");
  assert.equal(disabled(), false);
  // Settling: while the zero write is still in flight the buttons stay disabled.
  await app.hold("fork", 1);
  await wait(10);
  await app.el("fork-track").fire("pointerup", { pointerId: 2 });
  assert.equal(disabled(), true);
  await app.settle();
  assert.equal(disabled(), false);
});

test("page wiring: pointercancel and lost capture release only their own joystick", async () => {
  for (const name of ["pointercancel", "lostpointercapture"]) {
    const app = await loadApp();
    await app.connect();
    await app.hold("bucket", 1);
    await app.hold("fork", 1);
    await wait(10);
    await app.release("bucket", 1, name);
    await wait(120);
    assert.equal(app.jogWrites().at(-1), "servojog 0 100", name); // the other one stays
    assert.equal(app.text("bucket-value"), "0 %", name);
    assert.equal(app.text("fork-value"), "+100 %", name);
    await app.release("fork", 2, name);
    await wait(120);
    assert.equal(app.jogWrites().at(-1), "servojog 0 0", name);
    assert.equal(app.jogWrites().filter((command) => command === "servojog 0 0").length, 1, name);
  }
});

test("page wiring: a hidden page and window blur release both joysticks at once", async () => {
  for (const how of ["hidden", "blur"]) {
    const app = await loadApp();
    await app.connect();
    await app.hold("bucket", 1);
    await app.hold("fork", -1);
    await wait(10);
    if (how === "hidden") {
      app.document.visibilityState = "hidden";
      app.fireDocument("visibilitychange");
    } else {
      app.fireWindow("blur");
    }
    await wait(250);
    assert.equal(app.text("bucket-value"), "0 %", how);
    assert.equal(app.text("fork-value"), "0 %", how);
    assert.equal(app.jogWrites().at(-1), "servojog 0 0", how);
    assert.equal(app.jogWrites().filter((command) => command === "servojog 0 0").length, 1, how);
  }
});

test("page wiring: a disconnect centres both joysticks and writes nothing more", async () => {
  const app = await loadApp();
  await app.connect();
  await app.hold("bucket", 1);
  await app.hold("fork", 1);
  await wait(10);
  await app.el("disconnect").fire("click");
  assert.equal(app.text("bucket-value"), "0 %");
  assert.equal(app.text("fork-value"), "0 %");
  assert.equal(app.knob("bucket"), "translateY(0.0px)");
  const count = app.writes.length;
  await wait(250);
  assert.equal(app.writes.length, count);
  await app.hold("bucket", 1); // disabled while disconnected
  assert.equal(app.text("bucket-value"), "0 %");
});

test("page wiring: STOP centres both joysticks and preempts jog writes", async () => {
  const app = await loadApp();
  await app.connect();
  await app.hold("bucket", 1);
  await app.hold("fork", 1);
  await wait(10);
  await app.press("stop");
  assert.equal(app.text("bucket-value"), "0 %");
  assert.equal(app.text("fork-value"), "0 %");
  assert.ok(app.writes.includes("stop all"));
  const jogCount = app.jogWrites().length;
  await wait(250);
  assert.equal(app.jogWrites().length, jogCount);
});

test("page wiring: selecting a servo for calibration while a joystick is held re-applies the lower cap", async () => {
  const app = await loadApp();
  await app.connect();
  await app.hold("fork", 1);
  assert.equal(app.text("fork-value"), "+100 %");
  await app.select("fork");
  assert.equal(app.text("fork-value"), "+20 %");
  await wait(120);
  assert.equal(app.jogWrites().at(-1), "servojog 0 20");
  await app.release("fork");
});

test("page wiring: disconnecting clears the calibration state and the limits", async () => {
  const app = await loadApp();
  await app.connect();
  await app.select("fork");
  await app.el("disconnect").fire("click");
  assert.deepEqual(["cal-min", "cal-max", "cal-reset"].map((id) => app.el(id).disabled), [true, true, true]);
  assert.equal(app.text("jog-angles"), "Kanál ≈ ismeretlen · Villa ≈ ismeretlen");
  assert.equal(app.text("cal-angle"), "Válassz szervót a kalibráláshoz.");
  assert.equal(app.el("cal-select").disabled, true);
});

// A fake clock for ble.mjs (JogSender reads setTimeout/clearTimeout/performance.now from the globals at call time).
function installFakeClock() {
  const real = { setTimeout: globalThis.setTimeout, clearTimeout: globalThis.clearTimeout, now: performance.now };
  const timers = new Map();
  let now = 0;
  let nextId = 1;
  globalThis.setTimeout = (callback, ms = 0) => { const id = nextId++; timers.set(id, { callback, at: now + ms }); return id; };
  globalThis.clearTimeout = (id) => { timers.delete(id); };
  performance.now = () => now;
  const flush = async () => { for (let i = 0; i < 10; i += 1) await Promise.resolve(); };
  return {
    get now() { return now; },
    async advance(ms, step = 5) {
      for (let elapsed = 0; elapsed < ms; elapsed += step) {
        now += step;
        for (const [id, timer] of [...timers].sort((a, b) => a[1].at - b[1].at)) {
          if (timer.at <= now && timers.delete(id)) { timer.callback(); await flush(); }
        }
        await flush();
      }
    },
    restore() {
      globalThis.setTimeout = real.setTimeout;
      globalThis.clearTimeout = real.clearTimeout;
      performance.now = real.now;
    },
  };
}

test("JogSender keeps resending an unchanged state every ~100 ms for 5 s, even when writes are slow or fail now and then", async () => {
  const clock = installFakeClock();
  try {
    const starts = [];
    const client = fakeJogClient({ send: async (command, count) => {
      starts.push(clock.now);
      if (count % 7 === 0) throw new Error("dropped"); // an occasional failed write must not end the loop
    } });
    const sender = new JogSender(client);
    sender.set(50, 0);
    await clock.advance(5000);
    assert.ok(starts.length >= 45 && starts.length <= 52, `sent ${starts.length}`);
    assert.ok(client.log.every((command) => command === "servojog 50 0"));
    for (let i = 1; i < starts.length; i += 1) assert.ok(starts[i] - starts[i - 1] <= 110, `gap ${starts[i] - starts[i - 1]} ms at ${starts[i]}`);
    assert.ok(5000 - starts.at(-1) <= 110);
    assert.equal(client.state.maxConcurrent, 1);
    sender.set(0, 0);
    await clock.advance(300);
    assert.equal(client.log.at(-1), "servojog 0 0");
    sender.close();
  } finally {
    clock.restore();
  }
});

test("page wiring: a joystick held still (no pointermove) keeps sending servojog every ~100 ms for 5 s and other state never releases it", async () => {
  const app = await loadApp();
  await app.connect();
  const clock = installFakeClock();
  try {
    app.writes.length = 0;
    await app.hold("bucket", 1);
    const second = async (label) => {
      const before = app.jogWrites().length;
      await clock.advance(1000);
      const sent = app.jogWrites().length - before;
      assert.ok(sent >= 9 && sent <= 11, `${label}: ${sent} writes in one second`);
    };
    await second("1 s");
    // Other controls and a stray status press while held: refused, the stick stays.
    await app.el("status").fire("click");
    await app.el("cal-min").fire("click");
    await app.el("bucket-track").fire("pointerdown", { pointerId: 9, pointerType: "touch", clientX: 36, clientY: 25 }); // a second finger on the held track
    assert.equal(app.el("bucket-track").dataset.held, "true");
    assert.equal(app.text("bucket-value"), "+100 %");
    await second("2 s");
    await app.hold("fork", -1); // the other stick joins; the first one keeps going
    await second("3 s");
    await app.el("fork-track").fire("pointerup", { pointerId: 2 }); // and leaves
    await second("4 s");
    await second("5 s");
    assert.equal(app.el("bucket-track").dataset.held, "true");
    assert.equal(app.text("bucket-value"), "+100 %");
    assert.equal(app.jogWrites().at(-1), "servojog 100 0");
    assert.ok(!app.writes.includes("status") && !app.writes.includes("stop all"));
    assert.equal(app.jogWrites().filter((command) => command.endsWith(" 0") && command.startsWith("servojog 0")).length, 0);
    await app.el("bucket-track").fire("pointerup", { pointerId: 1 });
    await clock.advance(300);
    assert.equal(app.jogWrites().at(-1), "servojog 0 0");
  } finally {
    clock.restore();
  }
});

test("page wiring: a press during a pending status is ignored (not half-held); after the reply it holds and keeps sending", async () => {
  const app = await loadApp();
  await app.connect();
  const clock = installFakeClock();
  try {
    await app.el("status").fire("click"); // pending until the reply line arrives
    await app.hold("bucket", 1);
    assert.equal(app.el("bucket-track").dataset.held, "false");
    assert.equal(app.text("bucket-value"), "0 %");
    await clock.advance(50); // the reply arrives and clears the pending state
    app.writes.length = 0;
    await app.hold("bucket", 1);
    await clock.advance(1000);
    assert.ok(app.jogWrites().length >= 9, `${app.jogWrites().length}`);
    assert.equal(app.el("bucket-track").dataset.held, "true");
    await app.el("bucket-track").fire("pointerup", { pointerId: 1 });
    await clock.advance(300);
    assert.equal(app.jogWrites().at(-1), "servojog 0 0");
  } finally {
    clock.restore();
  }
});
