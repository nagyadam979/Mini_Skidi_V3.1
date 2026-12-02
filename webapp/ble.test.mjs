import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import test from "node:test";
import vm from "node:vm";
import { BleConsole, JogSender, jogRates, motorCommand, parseServoStatus, servoCommand, servoJogCommand } from "./dist/ble.mjs";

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
    self: { registration: { scope }, addEventListener(name, callback) { handlers[name] = callback; } },
    URL,
    Request,
    caches: { async open() { return cache; } },
    fetch() { throw new Error("offline"); },
  });
  let installed;
  handlers.install({ waitUntil(promise) { installed = promise; } });
  await installed;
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

test("jogRates has a rescaled radial deadzone, a squared curve and independent axes", () => {
  assert.deepEqual(jogRates(0, 0), { bucket: 0, fork: 0 });
  assert.deepEqual(jogRates(0.07, -0.07), { bucket: 0, fork: 0 });
  assert.deepEqual(jogRates(0.1, 0), { bucket: 0, fork: 0 });
  assert.deepEqual(jogRates(0, 0.11), { bucket: 0, fork: 0 });
  assert.deepEqual(jogRates(0, 1, { speedPercent: 100 }), { bucket: 100, fork: 0 });
  assert.deepEqual(jogRates(0, 1), { bucket: 50, fork: 0 });
  assert.deepEqual(jogRates(0, -1, { speedPercent: 25 }), { bucket: -25, fork: 0 });
  assert.deepEqual(jogRates(1, 0, { speedPercent: 25 }), { bucket: 0, fork: 25 });
  assert.deepEqual(jogRates(-1, 0, { speedPercent: 100 }), { bucket: 0, fork: -100 });
  const half = jogRates(0, 0.5, { speedPercent: 100 }).bucket;
  assert.ok(half > 0 && half < 50, `half deflection gave ${half}`);
  assert.ok(jogRates(0, 0.5, { speedPercent: 100, curve: 1 }).bucket > half);
  // Monotonic in deflection and sign-symmetric.
  let previous = 0;
  for (let y = 0.1; y <= 1.0001; y += 0.05) {
    const { bucket } = jogRates(0, y, { speedPercent: 100 });
    assert.ok(bucket >= previous);
    assert.equal(jogRates(0, -y, { speedPercent: 100 }).bucket, -bucket || 0);
    previous = bucket;
  }
  // Outside the unit circle is clamped to full deflection.
  assert.deepEqual(jogRates(0, 5, { speedPercent: 100 }), { bucket: 100, fork: 0 });
  assert.deepEqual(jogRates(3, 4, { speedPercent: 100 }), { bucket: 64, fork: 36 });
  const diagonal = jogRates(0.7071, 0.7071, { speedPercent: 100 });
  assert.equal(diagonal.bucket, diagonal.fork);
  assert.ok(diagonal.bucket > 0 && diagonal.bucket <= 100);
  assert.deepEqual(jogRates(NaN, undefined), { bucket: 0, fork: 0 });
  assert.equal(Object.is(jogRates(-0.2, -0.2).bucket, -0), false);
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
