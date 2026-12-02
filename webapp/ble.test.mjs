import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import test from "node:test";
import vm from "node:vm";
import { BleConsole, motorCommand, servoCommand } from "./dist/ble.mjs";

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
