const deviceName = "Mini Skidi V3.1";
const serviceId = "6e400001-b5a3-f393-e0a9-e50e24dcca9e";
const rxId = "6e400002-b5a3-f393-e0a9-e50e24dcca9e";
const txId = "6e400003-b5a3-f393-e0a9-e50e24dcca9e";
const encoder = new TextEncoder();
const directions = { left: ["forward", "reverse"], right: ["forward", "reverse"], arm: ["up", "down"] };

export function isAuthenticatedStatus(line) {
  return /^STATUS fault=(clear|ACTIVE), BLE=authenticated,/.test(line);
}

export function motorCommand(motor, direction) {
  if (!Object.hasOwn(directions, motor) || !directions[motor].includes(direction)) {
    throw new Error("Érvénytelen motor vagy irány.");
  }
  return `motor ${motor} ${direction} 100 250`;
}

export function servoCommand(servo, angle) {
  if (!["bucket", "fork"].includes(servo) || !Number.isInteger(angle) || angle < 0 || angle > 180) {
    throw new Error("Egész szöget adj meg 0 és 180 fok között.");
  }
  return `servo ${servo} ${angle}`;
}

export function servoCalCommand(servo, action) {
  if (!["bucket", "fork"].includes(servo) || !["min", "max", "reset"].includes(action)) {
    throw new Error("Érvénytelen szervó vagy kalibrálási művelet.");
  }
  return `servocal ${servo} ${action}`;
}

const zeroJog = "servojog 0 0";

export function servoJogCommand(bucket, fork) {
  if (!Number.isFinite(bucket) || !Number.isFinite(fork)) throw new Error("Érvénytelen szervósebesség.");
  // `|| 0` turns -0 (from Math.round of small negatives) into 0.
  const percent = (value) => Math.max(-100, Math.min(100, Math.round(value))) || 0;
  return `servojog ${percent(bucket)} ${percent(fork)}`;
}

// One-dimensional joystick deflection x (-1..1, anything non-finite is 0) to a
// signed jog rate in percent of the firmware's maximum. The deadzone around the
// centre stops the servo; outside it the rate grows linearly with the
// deflection from floorPercent (just above the servo's own deadband, so it does
// not hum) to capPercent (the chosen speed) at full deflection.
export function sliderRate(x, { deadzone = 0.08, capPercent = 25, floorPercent = 10 } = {}) {
  const position = Number.isFinite(x) ? Math.max(-1, Math.min(1, x)) : 0;
  const dead = Math.max(0, Math.min(0.99, Number.isFinite(deadzone) ? deadzone : 0));
  const cap = Number.isFinite(capPercent) ? Math.max(0, Math.min(100, capPercent)) : 0;
  const floor = Math.max(0, Math.min(Number.isFinite(floorPercent) ? floorPercent : 0, cap));
  const magnitude = Math.abs(position);
  if (magnitude <= dead) return 0;
  const t = Math.max(0, Math.min(1, (magnitude - dead) / (1 - dead)));
  // `|| 0` turns -0 into 0.
  return Math.sign(position) * Math.round(floor + (cap - floor) * t) || 0;
}

// Parses `  servo bucket: signal off, last signal=100.000 deg/1555 us (position unknown), GPIO20`.
// degrees is null when the position is unknown or there is no last signal.
export function parseServoStatus(line) {
  const head = /^\s*servo (bucket|fork):(.*)$/.exec(line);
  if (!head) return undefined;
  const angle = /last signal=(-?\d+(?:\.\d+)?) deg/.exec(head[2]);
  const known = angle && !/position unknown/.test(head[2]);
  return { servo: head[1], degrees: known ? Number(angle[1]) : null };
}

// Parses `  servo limits: bucket 2..178 (calibrated), fork 0..90 (default)`.
export function parseServoLimits(line) {
  const match = /^\s*servo limits: bucket (\d+)\.\.(\d+) \((calibrated|default)\), fork (\d+)\.\.(\d+) \((calibrated|default)\)/.exec(line);
  if (!match) return undefined;
  return {
    bucket: { min: Number(match[1]), max: Number(match[2]), calibrated: match[3] === "calibrated" },
    fork: { min: Number(match[4]), max: Number(match[5]), calibrated: match[6] === "calibrated" },
  };
}

// Keeps only the latest jog state and writes it every intervalMs while it is
// non-zero, never with two writes in flight. After release it sends one zero
// (retried up to maxZeroRetries times if nothing newer was requested) and then
// goes idle: the firmware releases the servo signal on its own.
export class JogSender {
  #client;
  #intervalMs;
  #maxZeroRetries;
  #onSettled;
  #latest;
  #active = false;
  #zeroOwed = false;
  #zeroRetries = 0;
  #closed = false;
  #inflight = false;
  #timer;
  #lastStart = -Infinity;

  constructor(client, { intervalMs = 100, maxZeroRetries = 3, onSettled } = {}) {
    this.#client = client;
    this.#intervalMs = intervalMs;
    this.#maxZeroRetries = maxZeroRetries;
    this.#onSettled = onSettled;
  }

  get active() {
    return this.#active || this.#zeroOwed || this.#inflight;
  }

  set(bucket, fork) {
    if (this.#closed) return;
    let command;
    try {
      command = servoJogCommand(bucket, fork);
    } catch {
      command = zeroJog; // an unusable state must never keep a servo moving
    }
    if (command === zeroJog) {
      if (!this.#active) return;
      this.#active = false;
      this.#latest = undefined;
      this.#zeroOwed = true;
      this.#zeroRetries = 0;
      this.#schedule();
      return;
    }
    const wasIdle = !this.#active;
    this.#active = true;
    this.#zeroOwed = false;
    this.#latest = command;
    if (wasIdle || !this.#timer) this.#schedule(wasIdle);
  }

  #schedule(immediate = false) {
    if (this.#closed || this.#inflight) return;
    clearTimeout(this.#timer);
    this.#timer = undefined;
    if (!this.#active && !this.#zeroOwed) return;
    if (immediate || (this.#zeroOwed && this.#zeroRetries === 0)) {
      void this.#run();
    } else {
      const wait = Math.max(0, this.#lastStart + this.#intervalMs - performance.now());
      this.#timer = setTimeout(() => void this.#run(), wait);
    }
  }

  async #run() {
    this.#timer = undefined;
    if (this.#closed || this.#inflight) return;
    if (this.#client.connected === false) {
      this.close();
      return;
    }
    const zero = this.#zeroOwed;
    const command = zero ? zeroJog : this.#latest;
    if (!command) return;
    this.#zeroOwed = false;
    this.#lastStart = performance.now();
    this.#inflight = true;
    try {
      await this.#client.send(command);
    } catch {
      // Dropped on purpose: the next tick supersedes an ordinary write. Only a
      // zero is repeated, and only while nothing newer has been requested.
      if (zero && !this.#active && !this.#closed && ++this.#zeroRetries <= this.#maxZeroRetries) this.#zeroOwed = true;
    } finally {
      this.#inflight = false;
    }
    this.#schedule();
    if (zero && !this.active && !this.#closed) {
      try { this.#onSettled?.(); } catch { /* the callback is advisory */ }
    }
  }

  // Forget the state without writing anything (the caller sends STOP itself).
  halt() {
    clearTimeout(this.#timer);
    this.#timer = undefined;
    this.#active = false;
    this.#zeroOwed = false;
    this.#latest = undefined;
  }

  // STOP preempts: no further jog write is started after this call.
  stop() {
    this.halt();
    return this.#client.stop();
  }

  // Disconnect: cancel the loop and never write again.
  close() {
    this.#closed = true;
    this.halt();
  }
}

export class BleConsole {
  #device;
  #rx;
  #tx;
  #decoder = new TextDecoder();
  #partial = "";
  #activeWrite;
  #stopWrite;
  #authentication;
  #didDisconnect;
  #onLine;

  constructor(onLine, didDisconnect) {
    this.#onLine = onLine;
    this.#didDisconnect = didDisconnect;
  }

  #receive = (event) => {
    // The firmware sends a newline stream, split at arbitrary ATT boundaries.
    const lines = (this.#partial + this.#decoder.decode(event.target.value, { stream: true })).split("\n");
    this.#partial = lines.pop().slice(-4096);
    for (const chunk of lines) {
      const line = chunk.trimEnd();
      if (isAuthenticatedStatus(line)) this.#authentication?.confirm(line);
      this.#onLine(line);
    }
  };

  #disconnected = () => {
    this.disconnect();
    this.#didDisconnect();
  };

  async connect(bluetooth) {
    const device = await bluetooth.requestDevice({ filters: [{ name: deviceName, services: [serviceId] }] });
    this.#device = device;
    device.addEventListener("gattserverdisconnected", this.#disconnected);
    const server = await device.gatt.connect();
    const service = await server.getPrimaryService(serviceId);
    const rx = await service.getCharacteristic(rxId);
    const tx = await service.getCharacteristic(txId);
    if (this.#device !== device || !server.connected) throw new Error("A Bluetooth-kapcsolat megszakadt.");
    this.#tx = tx;
    tx.addEventListener("characteristicvaluechanged", this.#receive);
    await tx.startNotifications();
    if (this.#device !== device || !server.connected) throw new Error("A Bluetooth-kapcsolat megszakadt.");
    this.#rx = rx;
  }

  authenticate({ retryMs = 800, timeoutMs = 30000 } = {}) {
    if (!this.#rx || this.#authentication) throw new Error("A párosítás nem indítható.");
    return new Promise((resolve, reject) => {
      let retry;
      let status;
      const finish = (error) => {
        clearTimeout(deadline);
        clearTimeout(retry);
        this.#authentication = undefined;
        if (error) reject(error);
        else resolve(status);
      };
      const attempt = {
        confirm: (line) => {
          status = line;
          if (!this.#activeWrite) finish();
        },
        cancel: () => finish(new Error("A Bluetooth-kapcsolat megszakadt.")),
      };
      const probe = async () => {
        try {
          // RX requires an authenticated bond. Android may still be showing
          // the passkey prompt when a status write first reaches the firmware.
          await this.send("status");
        } catch {
          // Only the read-only status command is retried on this connection.
        }
        if (this.#authentication !== attempt) return;
        if (status) finish();
        else retry = setTimeout(probe, retryMs);
      };
      const deadline = setTimeout(() => {
        finish(new DOMException("Az ESP nem adott hitelesített állapotválaszt.", "TimeoutError"));
      }, timeoutMs);
      this.#authentication = attempt;
      void probe();
    });
  }

  disconnect() {
    const device = this.#device;
    this.#device = undefined;
    this.#rx = undefined;
    this.#authentication?.cancel();
    this.#tx?.removeEventListener("characteristicvaluechanged", this.#receive);
    this.#tx = undefined;
    this.#partial = "";
    this.#decoder = new TextDecoder();
    device?.removeEventListener("gattserverdisconnected", this.#disconnected);
    device?.gatt.disconnect();
  }

  get connected() {
    return Boolean(this.#rx);
  }

  async send(command) {
    if (!this.#rx) throw new Error("Nincs Bluetooth-kapcsolat.");
    if (this.#activeWrite || this.#stopWrite) throw new Error("Egy Bluetooth-parancs már folyamatban van.");
    // One complete command per write. A drive command can exceed 20 bytes.
    // Never split or retry a motion write, since each write can start motion.
    const write = this.#rx.writeValueWithResponse(encoder.encode(command));
    this.#activeWrite = write;
    try {
      await write;
    } finally {
      this.#activeWrite = undefined;
    }
  }

  stop() {
    this.#stopWrite ??= this.#sendStop().finally(() => { this.#stopWrite = undefined; });
    return this.#stopWrite;
  }

  async #sendStop() {
    // Chrome serializes GATT operations. Wait for the write already on air,
    // then send STOP before accepting any new ordinary command.
    if (this.#activeWrite) await this.#activeWrite.catch(() => {});
    if (!this.#rx) throw new Error("Nincs Bluetooth-kapcsolat.");
    await this.#rx.writeValueWithResponse(encoder.encode("stop all"));
  }
}
