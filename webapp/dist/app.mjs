import { BleConsole, isAuthenticatedStatus, motorCommand, servoCommand } from "./ble.mjs";

const byId = (id) => document.getElementById(id);
const connectButton = byId("connect");
const disconnectButton = byId("disconnect");
const statusButton = byId("status");
const stopButton = byId("stop");
const connection = byId("connection");
const feedback = byId("feedback");
const log = byId("log");
const servoForms = [...document.querySelectorAll("form[data-servo]")];
const motionGroups = [byId("motors"), ...servoForms.map((form) => form.querySelector("fieldset"))];

const supported = window.isSecureContext && Boolean(navigator.bluetooth);
let session;
let phase = "idle";
let pending;
let lines = [];

function render() {
  connection.textContent = {
    idle: "Nincs kapcsolat",
    connecting: "Kapcsolódás és párosítás…",
    ready: "Bluetooth csatlakoztatva",
  }[phase];
  connection.dataset.connected = phase === "ready";
  connectButton.disabled = !supported || phase !== "idle";
  disconnectButton.disabled = phase !== "ready";
  stopButton.disabled = phase !== "ready" || pending?.kind === "stop";
  statusButton.disabled = phase !== "ready" || Boolean(pending);
  for (const group of motionGroups) group.disabled = statusButton.disabled;
}

function setFeedback(message) {
  feedback.textContent = message;
}

function showStatus(line) {
  setFeedback(line.includes("fault=ACTIVE") ? "Az ESP motorhibát jelez. Nézd meg a firmware válaszát." : "Az ESP állapotválasza megérkezett.");
}

function clearPending() {
  clearTimeout(pending?.timer);
  pending = undefined;
}

function disconnected(message) {
  const active = session;
  session = undefined;
  active?.disconnect();
  phase = "idle";
  clearPending();
  render();
  setFeedback(message);
}

function receiveLine(line) {
  if (!line) return;
  lines.push(line);
  if (lines.length > 60) lines.shift();
  log.textContent = lines.join("\n");

  if (pending?.kind === "status" && isAuthenticatedStatus(line)) {
    clearPending();
    render();
    showStatus(line);
  } else if (pending?.kind === "stop" && line.startsWith("STOP all ")) {
    clearPending();
    render();
    setFeedback(line === "STOP all acknowledged" ? "Az ESP visszaigazolta a leállítást." : "Az ESP leállítási hibát jelez. Válaszd le a motortápot.");
  } else if (pending?.kind === "motion") {
    if (/^(STOP (left|right|arm): timeout|SERVO (bucket|fork): signal timeout)/.test(line)) {
      clearPending();
      render();
      setFeedback(line.includes("FAILED") ? "Az ESP kimeneti hibát jelez. Válaszd le a motortápot." : "A próba véget ért.");
    } else if (line.startsWith("Command rejected:")) {
      clearPending();
      render();
      setFeedback("Az ESP elutasította a próbát. A részlet a firmware válaszai között látható.");
    } else if (line.startsWith("ERROR ")) {
      clearPending();
      render();
      setFeedback("Az ESP kimeneti hibát jelez. Nézd meg a firmware válaszát.");
    }
  }
}

connectButton.addEventListener("click", async () => {
  phase = "connecting";
  render();
  lines = [];
  log.textContent = "Még nincs válasz.";
  setFeedback("Válaszd a Mini Skidi V3.1 eszközt. Ha az Android kéri, add meg a párosítási kódot.");
  const attempt = new BleConsole(receiveLine, () => {
    if (session !== attempt) return;
    disconnected(phase === "connecting" ?
      "A kapcsolat párosítás közben megszakadt. Új kapcsolódáskor az ESP aktuális, hatjegyű kódját add meg. USB-parancs: ble passkey." :
      "A Bluetooth-kapcsolat megszakadt. Új kapcsolódás szükséges.");
  });
  session = attempt;
  try {
    await attempt.connect(navigator.bluetooth);
    if (session !== attempt) return;
    setFeedback("Az Android párosítási ablakába az ESP aktuális, hatjegyű kódját írd be. USB-parancs: ble passkey.");
    const status = await attempt.authenticate();
    if (session !== attempt) return;
    phase = "ready";
    render();
    showStatus(status);
  } catch (error) {
    if (session !== attempt) return;
    const messages = {
      NotFoundError: "Nem lett eszköz kiválasztva. Ellenőrizd, hogy a markoló be van kapcsolva.",
      TimeoutError: "A párosítás nem fejeződött be. Legyen kéznél a hatjegyű kód, majd kapcsolódj újra.",
    };
    disconnected(messages[error.name] ?? "A kapcsolat vagy a párosítás sikertelen. Ellenőrizd a Bluetooth-t és a párosítási kódot.");
  }
});

disconnectButton.addEventListener("click", () => disconnected("A Bluetooth-kapcsolat le lett választva."));
window.addEventListener("pagehide", () => {
  if (session) disconnected("A Bluetooth-kapcsolat le lett választva.");
});

async function send(command, kind) {
  if (phase !== "ready" || (pending && kind !== "stop")) return;
  clearPending();
  const active = session;
  const operation = { kind };
  pending = operation;
  const requested = {
    status: "Állapot lekérve, várakozás az ESP válaszára…",
    motion: "Próbamozgás kérése…",
    stop: "STOP kérése…",
  };
  setFeedback(requested[kind]);
  render();
  operation.timer = setTimeout(() => {
    if (pending !== operation) return;
    if (kind === "stop") {
      disconnected("A STOP nem kapott visszaigazolást. A Bluetooth-kapcsolat bontva.");
    } else {
      clearPending();
      render();
      setFeedback("Nem érkezett a parancshoz tartozó válasz. Ellenőrizd a firmware válaszait.");
    }
  }, 3500);
  try {
    if (kind === "stop") await active.stop();
    else await active.send(command);
  } catch {
    if (pending !== operation) return;
    if (kind === "stop") {
      disconnected("A STOP küldése sikertelen. A Bluetooth-kapcsolat bontva.");
      return;
    }
    clearPending();
    render();
    setFeedback(command.length > 20 ?
      "A motorparancs BLE-írása sikertelen. A telefon és az ESP kapcsolatának hosszabb GATT-írást kell támogatnia." :
      "A BLE-írás sikertelen. Ellenőrizd a kapcsolatot és a firmware válaszát.");
  }
}

statusButton.addEventListener("click", () => send("status", "status"));
stopButton.addEventListener("click", () => send("stop all", "stop"));
for (const button of document.querySelectorAll("[data-motor]")) {
  button.addEventListener("click", () => send(motorCommand(button.dataset.motor, button.dataset.direction), "motion"));
}
for (const form of servoForms) {
  form.addEventListener("submit", (event) => {
    event.preventDefault();
    if (!form.reportValidity()) return;
    const input = form.elements.namedItem("angle");
    send(servoCommand(form.dataset.servo, input.valueAsNumber), "motion");
  });
}

render();
if (!supported) setFeedback("A BLE-vezérléshez nyisd meg a HTTPS-oldalt Androidon, Chrome-ban.");
if ("serviceWorker" in navigator) {
  navigator.serviceWorker.register("./sw.js")
    .then(() => navigator.serviceWorker.ready)
    .then(() => { byId("offline").textContent = "A felület offline is megnyitható."; })
    .catch(() => { byId("offline").textContent = "Offline mentés sikertelen. Nyisd meg az oldalt később újra internetkapcsolattal."; });
} else {
  byId("offline").textContent = "Ebben a böngészőben nem érhető el az offline mentés.";
}
