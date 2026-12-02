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
