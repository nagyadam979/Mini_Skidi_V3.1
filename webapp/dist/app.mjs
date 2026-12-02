import { BleConsole, JogSender, isAuthenticatedStatus, motorCommand, parseServoLimits, parseServoStatus, servoCalCommand, servoCommand, sliderRate } from "./ble.mjs";

const byId = (id) => document.getElementById(id);
const connectButton = byId("connect");
const disconnectButton = byId("disconnect");
const statusButton = byId("status");
const stopButton = byId("stop");
const connection = byId("connection");
const feedback = byId("feedback");
const log = byId("log");
const servoForms = [...document.querySelectorAll("form[data-servo]")];
const servos = ["bucket", "fork"];
// One vertical joystick per servo. `pointer` is the pointerId that holds it and
// `position` the deflection -1..1 (up positive); both are 0/undefined at rest.
const sticks = Object.fromEntries(servos.map((servo) => [servo, {
  track: byId(`${servo}-track`),
  knob: byId(`${servo}-knob`),
  value: byId(`${servo}-value`),
  pointer: undefined,
  position: 0,
}]));
const jogAngles = byId("jog-angles");
const speedSet = byId("speed");
const speedInputs = [...document.querySelectorAll('input[name="jog-speed"]')];
const calRadios = [...document.querySelectorAll('input[name="cal-servo"]')];
const calSelect = byId("cal-select");
const calNote = byId("cal-note");
const calAngle = byId("cal-angle");
const calLimits = byId("cal-limits");
const calHint = byId("cal-hint");
const calMin = byId("cal-min");
const calMax = byId("cal-max");
const calReset = byId("cal-reset");
const calButtons = [calMin, calMax, calReset];
const slowSpeed = 25;
const resetArmMs = 4000;
const motionGroups = [byId("motors"), ...servoForms.map((form) => form.querySelector("fieldset"))];

const supported = window.isSecureContext && Boolean(navigator.bluetooth);
let session;
let phase = "idle";
let pending;
let lines = [];
let jog;
let angleRequestBusy = false;
let angles = { bucket: undefined, fork: undefined };
let limits = { bucket: undefined, fork: undefined };
let calServo;
let savedSpeed;
let resetArmed = false;
let resetTimer;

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
  const enabled = sticksUsable();
  for (const servo of servos) sticks[servo].track.setAttribute("aria-disabled", String(!enabled));
  if (!enabled && sticksHeld()) releaseAll();
  renderCal();
}

function sticksUsable() {
  return phase === "ready" && Boolean(jog) && !pending;
}

function sticksHeld() {
  return servos.some((servo) => sticks[servo].pointer !== undefined);
}

function padBusy() {
  return sticksHeld() || Boolean(jog?.active);
}

function speedPercent() {
  const chosen = Number(document.querySelector('input[name="jog-speed"]:checked')?.value ?? slowSpeed);
  // While a servo is selected for calibration the joysticks never exceeds "lassú".
  return calServo ? Math.min(chosen, slowSpeed) : chosen;
}

function signed(value) {
  return value > 0 ? `+${value}` : String(value);
}

// Signed jog rates (percent of the firmware's maximum) of both joysticks.
function currentRates() {
  const capPercent = speedPercent();
  return {
    bucket: sliderRate(sticks.bucket.position, { capPercent }),
    fork: sliderRate(sticks.fork.position, { capPercent }),
  };
}

function stickTravel(stick) {
  return ((stick.track.clientHeight || 0) - (stick.knob.offsetHeight || 0)) / 2;
}

function renderSticks() {
  const rates = currentRates();
  for (const servo of servos) {
    const stick = sticks[servo];
    stick.knob.style.transform = `translateY(${(-stick.position * stickTravel(stick)).toFixed(1)}px)`;
    stick.track.dataset.held = String(stick.pointer !== undefined);
    stick.track.setAttribute("aria-valuenow", String(rates[servo]));
    stick.value.textContent = `${signed(rates[servo])} %`;
  }
  renderCal(); // the calibration buttons wait while a joystick is held
  return rates;
}

function renderAngles() {
  const show = (servo) => {
    const value = angles[servo];
    const limit = limits[servo];
    return `${typeof value === "number" ? `${Math.round(value)}°` : "ismeretlen"}${limit ? ` [${limit.min}–${limit.max}°]` : ""}`;
  };
  jogAngles.textContent = `Kanál ≈ ${show("bucket")} · Villa ≈ ${show("fork")}`;
  renderCal();
}

function disarmReset() {
  clearTimeout(resetTimer);
  resetTimer = undefined;
  resetArmed = false;
}

function calUsable() {
  return phase === "ready" && Boolean(jog) && Boolean(calServo) && !pending && !padBusy() && !angleRequestBusy &&
    typeof angles[calServo] === "number";
}

function renderCal() {
  const angle = calServo ? angles[calServo] : undefined;
  const limit = calServo ? limits[calServo] : undefined;
  const usable = calUsable();
  if (!usable) disarmReset();
  calNote.hidden = !calServo;
  calAngle.textContent = calServo ?
    `Becsült szög: ${typeof angle === "number" ? `${Math.round(angle)}°` : "ismeretlen"}` :
    "Válassz szervót a kalibráláshoz.";
  calLimits.hidden = !calServo;
  calLimits.textContent = limit ?
    `Határok: ${limit.min}°–${limit.max}° (${limit.calibrated ? "kalibrált" : "gyári"})` : "Határok: ismeretlen";
  calHint.hidden = !(phase === "ready" && calServo && typeof angle !== "number");
  for (const button of calButtons) button.disabled = !usable;
  for (const radio of calRadios) radio.disabled = phase !== "ready";
  calSelect.disabled = phase !== "ready";
  calReset.textContent = resetArmed ? "Biztos?" : "Gyári határok";
  calReset.dataset.armed = String(resetArmed);
}

// Selecting a servo caps the joysticks at the slow speed; deselecting restores the
// user's own speed choice.
function setCalServo(servo) {
  const previous = calServo;
  calServo = servo || undefined;
  if (calServo && !previous) {
    savedSpeed = speedInputs.find((input) => input.checked)?.value;
    for (const input of speedInputs) input.checked = input.value === String(slowSpeed);
  } else if (!calServo && previous && savedSpeed !== undefined) {
    for (const input of speedInputs) input.checked = input.value === savedSpeed;
    savedSpeed = undefined;
  }
  speedSet.disabled = Boolean(calServo);
  for (const radio of calRadios) radio.checked = radio.value === (calServo ?? "");
  disarmReset();
  const rates = renderSticks();
  if (sticksHeld()) jog?.set(rates.bucket, rates.fork);
  renderAngles();
}

function calibrate(action) {
  if (!calUsable()) return;
  send(servoCalCommand(calServo, action), "cal");
}

// Visual and state reset only, writes nothing.
function centreSticks() {
  for (const servo of servos) {
    sticks[servo].pointer = undefined;
    sticks[servo].position = 0;
  }
  renderSticks();
}

// Both joysticks are let go: centre them and send the single zero command.
function releaseAll() {
  const wasHeld = sticksHeld();
  centreSticks();
  jog?.set(0, 0);
  return wasHeld;
}

// One joystick is let go: it springs back to the centre and the other one's
// current rate keeps being sent (zero only if nothing is held any more).
function releaseStick(servo) {
  const stick = sticks[servo];
  stick.pointer = undefined;
  stick.position = 0;
  const rates = renderSticks();
  jog?.set(rates.bucket, rates.fork);
}

function moveStick(servo, event) {
  const stick = sticks[servo];
  const travel = stickTravel(stick);
  if (!(travel > 0)) return;
  const rect = stick.track.getBoundingClientRect();
  const offset = ((rect.top + rect.height / 2) - event.clientY) / travel;
  stick.position = Math.max(-1, Math.min(1, offset));
  const rates = renderSticks();
  jog?.set(rates.bucket, rates.fork);
}

// One read-only status to refresh the estimated angles. Never while the stick
// is held or any other write may be in flight.
function requestAngles() {
  const active = session;
  if (phase !== "ready" || !active || !jog || padBusy() || pending || angleRequestBusy) return;
  angleRequestBusy = true;
  renderCal();
  active.send("status").catch(() => {}).finally(() => { angleRequestBusy = false; renderCal(); });
}

function receiveServoLine(line) {
  const servo = parseServoStatus(line);
  if (!servo) return;
  angles[servo.servo] = servo.degrees ?? undefined;
  renderAngles();
}

function receiveLimitsLine(line) {
  const parsed = parseServoLimits(line);
  if (!parsed) return;
  limits = parsed;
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

// The reply (or a timeout) and the completed write must both be in before the
// one follow-up status goes out, so it never collides with the command write.
function finishCal(operation, message) {
  if (pending !== operation) return;
  operation.replied = true;
  setFeedback(message);
  if (operation.written) completeCal(operation);
}

function completeCal(operation) {
  if (pending !== operation) return;
  clearPending();
  render();
  requestAngles();
}

function disconnected(message) {
  const active = session;
  session = undefined;
  jog?.close();
  jog = undefined;
  angleRequestBusy = false;
  angles = { bucket: undefined, fork: undefined };
  limits = { bucket: undefined, fork: undefined };
  phase = "idle";
  setCalServo(undefined);
  centreSticks();
  active?.disconnect();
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
  receiveLimitsLine(line);

  if (pending?.kind === "status" && isAuthenticatedStatus(line)) {
    clearPending();
    render();
    showStatus(line);
  } else if (pending?.kind === "stop" && line.startsWith("STOP all ")) {
    clearPending();
    render();
    setFeedback(line === "STOP all acknowledged" ? "Az ESP visszaigazolta a leállítást." : "Az ESP leállítási hibát jelez. Válaszd le a motortápot.");
    requestAngles();
  } else if (pending?.kind === "cal") {
    if (/^(CAL |Command rejected:|ERROR )/.test(line)) finishCal(pending, `ESP: ${line}`);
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
    jog = new JogSender(attempt, { onSettled: () => { renderCal(); requestAngles(); } });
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
  releaseAll();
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
    cal: "Kalibrálás kérése…",
    stop: "STOP kérése…",
  };
  setFeedback(requested[kind]);
  if (kind === "stop") centreSticks();
  render();
  operation.timer = setTimeout(() => {
    if (pending !== operation) return;
    if (kind === "stop") {
      disconnected("A STOP nem kapott visszaigazolást. A Bluetooth-kapcsolat bontva.");
    } else if (kind === "cal") {
      finishCal(operation, "Nem érkezett válasz a kalibrálási parancsra. Az állapot frissítése következik.");
    } else {
      clearPending();
      render();
      setFeedback("Nem érkezett a parancshoz tartozó válasz. Ellenőrizd a firmware válaszait.");
    }
  }, 3500);
  try {
    if (kind === "stop") await (jog ? jog.stop() : active.stop());
    else await active.send(command);
    if (kind === "cal") {
      operation.written = true;
      if (operation.replied) completeCal(operation);
    }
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

for (const servo of servos) {
  const stick = sticks[servo];
  stick.track.addEventListener("pointerdown", (event) => {
    if (!sticksUsable() || stick.pointer !== undefined || (event.pointerType === "mouse" && event.button !== 0)) return;
    event.preventDefault();
    stick.pointer = event.pointerId;
    try { stick.track.setPointerCapture(event.pointerId); } catch { /* the joystick still works inside the track */ }
    moveStick(servo, event);
  });
  stick.track.addEventListener("pointermove", (event) => {
    if (event.pointerId !== stick.pointer) return;
    event.preventDefault();
    moveStick(servo, event);
  });
  for (const name of ["pointerup", "pointercancel", "lostpointercapture"]) {
    stick.track.addEventListener(name, (event) => {
      if (event.pointerId === stick.pointer) releaseStick(servo);
    });
  }
  stick.track.addEventListener("contextmenu", (event) => event.preventDefault());
}
document.addEventListener("visibilitychange", () => { if (document.visibilityState === "hidden") releaseAll(); });
window.addEventListener("blur", releaseAll);
window.addEventListener("resize", renderSticks);
for (const radio of calRadios) radio.addEventListener("change", () => { if (radio.checked) setCalServo(radio.value); });
for (const [button, action] of [[calMin, "min"], [calMax, "max"]]) {
  button.addEventListener("click", () => {
    disarmReset();
    calibrate(action);
  });
}
calReset.addEventListener("click", () => {
  if (!calUsable()) return;
  if (!resetArmed) {
    resetArmed = true;
    resetTimer = setTimeout(() => { disarmReset(); renderCal(); }, resetArmMs);
    renderCal();
    return;
  }
  disarmReset();
  calibrate("reset");
});
for (const input of speedInputs) {
  input.addEventListener("change", () => {
    const rates = renderSticks();
    if (sticksHeld()) jog?.set(rates.bucket, rates.fork);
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
renderSticks();
renderAngles();
if (!supported) setFeedback("A BLE-vezérléshez nyisd meg a HTTPS-oldalt Androidon, Chrome-ban.");
if ("serviceWorker" in navigator) {
  // A new worker takes over at once; reload so the page matches its cache (only if one controlled us).
  const hadController = Boolean(navigator.serviceWorker.controller);
  navigator.serviceWorker.addEventListener?.("controllerchange", () => { if (hadController) location.reload(); });
  navigator.serviceWorker.register("./sw.js")
    .then(() => navigator.serviceWorker.ready)
    .then(() => { byId("offline").textContent = "A felület offline is megnyitható."; })
    .catch(() => { byId("offline").textContent = "Offline mentés sikertelen. Nyisd meg az oldalt később újra internetkapcsolattal."; });
} else {
  byId("offline").textContent = "Ebben a böngészőben nem érhető el az offline mentés.";
}
