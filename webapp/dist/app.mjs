import { BleConsole, JogSender, isAuthenticatedStatus, jogRates, motorCommand, parseServoStatus, servoCommand } from "./ble.mjs";

const byId = (id) => document.getElementById(id);
const connectButton = byId("connect");
const disconnectButton = byId("disconnect");
const statusButton = byId("status");
const stopButton = byId("stop");
const connection = byId("connection");
const feedback = byId("feedback");
const log = byId("log");
const servoForms = [...document.querySelectorAll("form[data-servo]")];
const pad = byId("pad");
const knob = byId("knob");
const jogRate = byId("jog-rate");
const jogAngles = byId("jog-angles");
const motionGroups = [byId("motors"), ...servoForms.map((form) => form.querySelector("fieldset"))];

const supported = window.isSecureContext && Boolean(navigator.bluetooth);
let session;
let phase = "idle";
let pending;
let lines = [];
let jog;
let padPointer;
let stick = { x: 0, y: 0 };
let angleRequestBusy = false;
let angles = { bucket: undefined, fork: undefined };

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
  const padEnabled = padUsable();
  pad.setAttribute("aria-disabled", String(!padEnabled));
  if (!padEnabled && padPointer !== undefined) releasePad();
}

function padUsable() {
  return phase === "ready" && Boolean(jog) && !pending;
}

function padBusy() {
  return padPointer !== undefined || Boolean(jog?.active);
}

function speedPercent() {
  return Number(document.querySelector('input[name="jog-speed"]:checked')?.value ?? 25);
}

function signed(value) {
  return value > 0 ? `+${value}` : String(value);
}

function renderPad() {
  const { x, y } = stick;
  const travel = (pad.clientWidth - knob.offsetWidth) / 2;
  knob.style.transform = `translate(${(x * travel).toFixed(1)}px, ${(-y * travel).toFixed(1)}px)`;
  pad.dataset.held = String(padPointer !== undefined);
  const rates = jogRates(x, y, { speedPercent: speedPercent() });
  jogRate.textContent = `Kanál: ${signed(rates.bucket)} % · Villa: ${signed(rates.fork)} %`;
  return rates;
}

function renderAngles() {
  const show = (value) => (typeof value === "number" ? `${Math.round(value)}°` : "ismeretlen");
  jogAngles.textContent = `Kanál ≈ ${show(angles.bucket)} · Villa ≈ ${show(angles.fork)}`;
}

// Visual and state reset only, writes nothing.
function centrePad() {
  padPointer = undefined;
  stick = { x: 0, y: 0 };
  renderPad();
}

// The stick is let go: centre it and send the single zero command.
function releasePad() {
  const wasHeld = padPointer !== undefined;
  centrePad();
  jog?.set(0, 0);
  return wasHeld;
}

function moveStick(event) {
  const rect = pad.getBoundingClientRect();
  const travel = (rect.width - knob.offsetWidth) / 2;
  if (travel <= 0) return;
  let x = (event.clientX - (rect.left + rect.width / 2)) / travel;
  let y = ((rect.top + rect.height / 2) - event.clientY) / travel;
  const length = Math.hypot(x, y);
  if (length > 1) {
    x /= length;
    y /= length;
  }
  stick = { x, y };
  const rates = renderPad();
  jog?.set(rates.bucket, rates.fork);
}

// One read-only status to refresh the estimated angles. Never while the stick
// is held or any other write may be in flight.
function requestAngles() {
  const active = session;
  if (phase !== "ready" || !active || !jog || padBusy() || pending || angleRequestBusy) return;
  angleRequestBusy = true;
  active.send("status").catch(() => {}).finally(() => { angleRequestBusy = false; });
}

function receiveServoLine(line) {
  const servo = parseServoStatus(line);
  if (!servo) return;
  angles[servo.servo] = servo.degrees ?? undefined;
  renderAngles();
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
  jog?.close();
  jog = undefined;
  angleRequestBusy = false;
  angles = { bucket: undefined, fork: undefined };
  renderAngles();
  centrePad();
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
  receiveServoLine(line);

  if (pending?.kind === "status" && isAuthenticatedStatus(line)) {
    clearPending();
    render();
    showStatus(line);
  } else if (pending?.kind === "stop" && line.startsWith("STOP all ")) {
    clearPending();
    render();
    setFeedback(line === "STOP all acknowledged" ? "Az ESP visszaigazolta a leállítást." : "Az ESP leállítási hibát jelez. Válaszd le a motortápot.");
    requestAngles();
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
    angles = { bucket: undefined, fork: undefined };
    renderAngles();
    jog = new JogSender(attempt, { onSettled: requestAngles });
    phase = "ready";
    render();
    showStatus(status);
    requestAngles();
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
  releasePad();
  if (session) disconnected("A Bluetooth-kapcsolat le lett választva.");
});

async function send(command, kind) {
  if (phase !== "ready" || (pending && kind !== "stop")) return;
  if (kind !== "stop" && padBusy()) {
    setFeedback("A szervó-joystick használatban van. Engedd el, és várj egy pillanatot, mielőtt másik parancsot küldesz.");
    return;
  }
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
  if (kind === "stop") centrePad();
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
    if (kind === "stop") await (jog ? jog.stop() : active.stop());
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

pad.addEventListener("pointerdown", (event) => {
  if (!padUsable() || padPointer !== undefined || (event.pointerType === "mouse" && event.button !== 0)) return;
  event.preventDefault();
  padPointer = event.pointerId;
  try { pad.setPointerCapture(event.pointerId); } catch { /* the stick still works inside the pad */ }
  moveStick(event);
});
pad.addEventListener("pointermove", (event) => {
  if (event.pointerId !== padPointer) return;
  event.preventDefault();
  moveStick(event);
});
for (const name of ["pointerup", "pointercancel", "lostpointercapture"]) {
  pad.addEventListener(name, (event) => {
    if (event.pointerId === padPointer) releasePad();
  });
}
pad.addEventListener("contextmenu", (event) => event.preventDefault());
document.addEventListener("visibilitychange", () => { if (document.visibilityState === "hidden") releasePad(); });
window.addEventListener("blur", releasePad);
window.addEventListener("resize", renderPad);
for (const input of document.querySelectorAll('input[name="jog-speed"]')) {
  input.addEventListener("change", () => {
    const rates = renderPad();
    if (padPointer !== undefined) jog?.set(rates.bucket, rates.fork);
  });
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
renderPad();
renderAngles();
if (!supported) setFeedback("A BLE-vezérléshez nyisd meg a HTTPS-oldalt Androidon, Chrome-ban.");
if ("serviceWorker" in navigator) {
  navigator.serviceWorker.register("./sw.js")
    .then(() => navigator.serviceWorker.ready)
    .then(() => { byId("offline").textContent = "A felület offline is megnyitható."; })
    .catch(() => { byId("offline").textContent = "Offline mentés sikertelen. Nyisd meg az oldalt később újra internetkapcsolattal."; });
} else {
  byId("offline").textContent = "Ebben a böngészőben nem érhető el az offline mentés.";
}
