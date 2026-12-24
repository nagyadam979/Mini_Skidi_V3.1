import { BleConsole, DriveJogSender, JogSender, driveMix, isAuthenticatedStatus, parseServoStatus, servoCommand, sliderRate } from "./ble.mjs";

const byId = (id) => document.getElementById(id);
const connectButton = byId("connect"), disconnectButton = byId("disconnect"), statusButton = byId("status"), stopButton = byId("stop");
const hotspotOnButton = byId("hotspot-on"), hotspotOffButton = byId("hotspot-off");
const connection = byId("connection"), feedback = byId("feedback"), log = byId("log");
const servoForms = [...document.querySelectorAll("form[data-servo]")];
const servos = ["bucket", "fork"];
const servoSticks = Object.fromEntries(servos.map((name) => [name, { track: byId(`${name}-track`), knob: byId(`${name}-knob`), value: byId(`${name}-value`), pointer: undefined, position: 0 }]));
const drive = { track: byId("drive-track"), knob: byId("drive-knob"), value: byId("drive-value"), pointer: undefined, x: 0, y: 0 };
const arm = { track: byId("arm-track"), knob: byId("arm-knob"), value: byId("arm-value"), pointer: undefined, position: 0 };
const jogAngles = byId("jog-angles");
const motionGroups = [...servoForms.map((form) => form.querySelector("fieldset"))];
const supported = window.isSecureContext && Boolean(navigator.bluetooth);
const portrait = window.matchMedia("(orientation: portrait)");
let session, phase = "idle", pending, lines = [], servoJog, driveJog;
let angleRequestBusy = false;
let angles = { bucket: undefined, fork: undefined };
let viewportBounds;

function syncViewport() {
  if (document.visibilityState === "hidden") return;
  const layoutWidth = window.innerWidth, layoutHeight = window.innerHeight;
  if (![layoutWidth, layoutHeight].every((value) => Number.isFinite(value) && value > 0)) return;
  const viewport = window.visualViewport;
  const zoomed = viewport && Number.isFinite(viewport.scale) && viewport.scale > 0 && viewport.scale !== 1;
  // Pinch zoom must magnify/pan the existing layout, not shrink it to cancel zoom.
  // A rotation while zoomed still needs the new layout viewport dimensions.
  if (zoomed && viewportBounds?.layoutWidth === layoutWidth && viewportBounds?.layoutHeight === layoutHeight &&
      viewportBounds?.portrait === portrait.matches) {
    if (motionBusy()) { releaseAll(); render(); }
    return;
  }
  const visible = !zoomed && viewport?.scale === 1 &&
    [viewport.width, viewport.height].every((value) => Number.isFinite(value) && value > 0);
  const width = visible ? Math.min(viewport.width, layoutWidth) : layoutWidth;
  const height = visible ? Math.min(viewport.height, layoutHeight) : layoutHeight;
  const offset = (value, limit) => Number.isFinite(value) ? Math.max(0, Math.min(value, limit)) : 0;
  const left = visible ? offset(viewport.offsetLeft, layoutWidth - width) : 0;
  const top = visible ? offset(viewport.offsetTop, layoutHeight - height) : 0;
  const changed = viewportBounds && (viewportBounds.width !== width || viewportBounds.height !== height ||
    viewportBounds.left !== left || viewportBounds.top !== top || viewportBounds.portrait !== portrait.matches);
  viewportBounds = { width, height, left, top, layoutWidth, layoutHeight, portrait: portrait.matches };
  for (const [name, value] of Object.entries({ width, height, left, top })) {
    document.documentElement.style.setProperty(`--viewport-${name}`, `${value}px`);
  }
  if (changed && motionBusy()) { releaseAll(); render(); }
  renderSticks();
}

function servoHeld() { return servos.some((name) => servoSticks[name].pointer !== undefined); }
function motorHeld() { return drive.pointer !== undefined || arm.pointer !== undefined; }
function motionBusy() { return servoHeld() || motorHeld() || Boolean(servoJog?.active) || Boolean(driveJog?.active); }
function render() {
  connection.textContent = { idle: "Nincs kapcsolat", connecting: "Kapcsolódás és párosítás…", ready: "Bluetooth csatlakoztatva" }[phase];
  connection.dataset.connected = phase === "ready";
  connectButton.disabled = !supported || phase !== "idle";
  disconnectButton.disabled = phase !== "ready";
  stopButton.disabled = phase !== "ready" || pending?.kind === "stop";
  statusButton.disabled = phase !== "ready" || Boolean(pending) || motionBusy();
  hotspotOnButton.disabled = hotspotOffButton.disabled = statusButton.disabled;
  for (const group of motionGroups) group.disabled = phase !== "ready" || Boolean(pending);
  const servoDisabled = phase !== "ready" || Boolean(pending);
  for (const name of servos) servoSticks[name].track.setAttribute("aria-disabled", String(servoDisabled));
  const motorDisabled = phase !== "ready" || Boolean(pending);
  drive.track.setAttribute("aria-disabled", String(motorDisabled));
  arm.track.setAttribute("aria-disabled", String(motorDisabled));
  if ((phase !== "ready" || pending) && (servoHeld() || motorHeld())) releaseAll();
}
function signed(value) { return value > 0 ? `+${value}` : String(value); }
function servoRates() {
  const options = { capPercent: 100, floorPercent: 8 };
  return { bucket: sliderRate(servoSticks.bucket.position, options), fork: sliderRate(servoSticks.fork.position, options) };
}
function motorRates() {
  const mixed = driveMix(drive.x, drive.y);
  return { left: mixed.left, right: mixed.right, arm: sliderRate(arm.position, { deadzone: 0.08, capPercent: 100, floorPercent: 40 }) };
}
function servoTravel(stick) { return ((stick.track.clientHeight || 0) - (stick.knob.offsetHeight || 0)) / 2; }
function driveTravel() { return ((drive.track.clientWidth || 0) - (drive.knob.offsetWidth || 0)) / 2; }
function renderSticks() {
  const rates = servoRates();
  for (const name of servos) {
    const stick = servoSticks[name];
    stick.knob.style.transform = `translateY(${(-stick.position * servoTravel(stick)).toFixed(1)}px)`;
    stick.track.dataset.held = String(stick.pointer !== undefined);
    stick.track.setAttribute("aria-valuenow", String(rates[name]));
    stick.value.textContent = `${signed(rates[name])} %`;
  }
  const motors = motorRates();
  drive.knob.style.transform = `translate(${(drive.x * driveTravel()).toFixed(1)}px, ${(-drive.y * servoTravel({ track: drive.track, knob: drive.knob })).toFixed(1)}px)`;
  drive.track.dataset.held = String(drive.pointer !== undefined);
  drive.value.textContent = `Bal ${signed(motors.left)} % · Jobb ${signed(motors.right)} %`;
  drive.track.setAttribute("aria-valuenow", String(Math.round(Math.max(Math.abs(drive.x), Math.abs(drive.y)) * 100)));
  arm.knob.style.transform = `translateY(${(-arm.position * servoTravel(arm)).toFixed(1)}px)`;
  arm.track.dataset.held = String(arm.pointer !== undefined);
  arm.track.setAttribute("aria-valuenow", String(motors.arm));
  arm.value.textContent = `${signed(motors.arm)} %`;
  jogAngles.textContent = `Kanál ≈ ${typeof angles.bucket === "number" ? `${Math.round(angles.bucket)}°` : "ismeretlen"} · Villa ≈ ${typeof angles.fork === "number" ? `${Math.round(angles.fork)}°` : "ismeretlen"}`;
  return { rates, motors };
}
function updateServoJog() { const { rates } = renderSticks(); servoJog?.set(rates.bucket, rates.fork); render(); }
function updateDriveJog() { const { motors } = renderSticks(); driveJog?.set(motors.left, motors.right, motors.arm); render(); }
function releaseAll({ sendZeros = true } = {}) {
  for (const name of servos) { servoSticks[name].pointer = undefined; servoSticks[name].position = 0; }
  drive.pointer = undefined; drive.x = drive.y = 0;
  arm.pointer = undefined; arm.position = 0;
  if (sendZeros) { servoJog?.set(0, 0); driveJog?.set(0, 0, 0); }
  renderSticks();
}
function receiveServoLine(line) {
  const parsed = parseServoStatus(line);
  if (!parsed) return;
  angles[parsed.servo] = parsed.degrees ?? undefined;
  renderSticks();
}
function requestAngles() {
  const active = session;
  if (phase !== "ready" || !active || motionBusy() || pending || angleRequestBusy) return;
  angleRequestBusy = true;
  active.send("status").catch(() => {}).finally(() => { angleRequestBusy = false; });
}
function setFeedback(message) { feedback.textContent = message; }
function clearPending() { clearTimeout(pending?.timer); pending = undefined; }
function disconnected(message) {
  const active = session;
  session = undefined;
  servoJog?.close(); servoJog = undefined;
  driveJog?.close(); driveJog = undefined;
  angleRequestBusy = false;
  angles = { bucket: undefined, fork: undefined };
  phase = "idle";
  releaseAll();
  active?.disconnect();
  clearPending(); render(); setFeedback(message);
}
function receiveLine(line) {
  if (!line) return;
  lines.push(line); if (lines.length > 60) lines.shift(); log.textContent = lines.join("\n");
  receiveServoLine(line);
  if (pending?.kind === "status" && isAuthenticatedStatus(line)) { clearPending(); render(); setFeedback("Az ESP állapotválasza megérkezett."); }
  else if (pending?.kind === "hotspot") {
    const ready = pending.command === "hotspot on" && line.startsWith("Hotspot ready:");
    const off = pending.command === "hotspot off" && line.startsWith("Hotspot off:");
    const failed = line.startsWith("Command rejected:") || line.startsWith("ERROR ");
    if (ready || off || failed) {
      clearPending(); render();
      setFeedback(ready ? "A szerviz-hotspot elindult: Mini-Skidi-Service · 192.168.4.1. Internetet nem biztosít." :
        off ? "Az ESP visszaigazolta a hotspot kikapcsolását." : "A hotspot kérése nem sikerült. A részlet a firmware válaszai között látható; az állapot újra lekérhető.");
    }
  }
  else if (pending?.kind === "stop" && line.startsWith("STOP all ")) {
    clearPending(); render(); setFeedback(line === "STOP all acknowledged" ? "Az ESP visszaigazolta a leállítást." : "Az ESP leállítási hibát jelez. Válaszd le a motortápot.");
  } else if (pending?.kind === "motion" && (line.startsWith("Command rejected:") || line.startsWith("ERROR ") || line.startsWith("STOP ") || line.startsWith("SERVO "))) {
    clearPending(); render(); setFeedback(line.startsWith("Command rejected:") ? "Az ESP elutasította a próbát. A részlet a firmware válaszai között látható." : "A próba véget ért.");
  }
}
connectButton.addEventListener("click", async () => {
  phase = "connecting"; render(); lines = []; log.textContent = "Még nincs válasz.";
  setFeedback("Válaszd a Mini Skidi V3.1 eszközt. Ha az Android kéri, add meg a párosítási kódot.");
  const attempt = new BleConsole(receiveLine, () => { if (session === attempt) disconnected("A Bluetooth-kapcsolat megszakadt. Új kapcsolódás szükséges."); });
  session = attempt;
  try {
    await attempt.connect(navigator.bluetooth); if (session !== attempt) return;
    const status = await attempt.authenticate(); if (session !== attempt) return;
    angles = { bucket: undefined, fork: undefined };
    servoJog = new JogSender(attempt, { onSettled: () => { render(); requestAngles(); } });
    driveJog = new DriveJogSender(attempt, { onSettled: render });
    phase = "ready"; render(); setFeedback("Az ESP állapotválasza megérkezett."); requestAngles();
  } catch (error) {
    if (session !== attempt) return;
    disconnected(error.name === "NotFoundError" ? "Nem lett eszköz kiválasztva. Ellenőrizd, hogy a markoló be van kapcsolva." : "A kapcsolat vagy a párosítás sikertelen. Ellenőrizd a Bluetooth-t és a párosítási kódot.");
  }
});
disconnectButton.addEventListener("click", () => disconnected("A Bluetooth-kapcsolat le lett választva."));
window.addEventListener("pagehide", () => { releaseAll(); if (session) disconnected("A Bluetooth-kapcsolat le lett választva."); });
async function send(command, kind) {
  if (phase !== "ready" || pending || (kind !== "stop" && motionBusy())) return;
  const active = session, operation = { kind, command }; pending = operation;
  setFeedback({ status: "Állapot lekérve, várakozás az ESP válaszára…", motion: "Próbamozgás kérése…", stop: "STOP kérése…", hotspot: "Hotspotváltás kérése, várakozás az ESP visszaigazolására…" }[kind]);
  if (kind === "stop") releaseAll({ sendZeros: false });
  render();
  operation.timer = setTimeout(() => {
    if (pending !== operation) return;
    if (kind === "stop") disconnected("A STOP nem kapott visszaigazolást. A Bluetooth-kapcsolat bontva.");
    else { clearPending(); render(); setFeedback("Nem érkezett a parancshoz tartozó válasz. Ellenőrizd a firmware válaszait."); }
  }, 3500);
  try {
    if (kind === "stop") { servoJog?.halt(); await (driveJog ? driveJog.stop() : active.stop()); }
    else await active.send(command);
  } catch {
    if (pending !== operation) return;
    if (kind === "stop") { disconnected("A STOP küldése sikertelen. A Bluetooth-kapcsolat bontva."); return; }
    clearPending(); render(); setFeedback("A BLE-írás sikertelen. Ellenőrizd a kapcsolatot és a firmware válaszát.");
  }
}
function pointerOffset(track, event) {
  const { left, top, width, height } = track.getBoundingClientRect();
  const x = event.clientX - (left + width / 2);
  const y = event.clientY - (top + height / 2);
  // In the portrait fallback the control frame is turned clockwise by 90°.
  return portrait.matches ? { right: y, up: x } : { right: x, up: -y };
}
function stickDeflection(offset, travel) {
  return Math.max(-1, Math.min(1, offset / travel));
}
function moveServo(name, event) {
  const stick = servoSticks[name], travel = servoTravel(stick); if (!(travel > 0)) return;
  stick.position = stickDeflection(pointerOffset(stick.track, event).up, travel);
  updateServoJog();
}
for (const name of servos) {
  const stick = servoSticks[name];
  stick.track.addEventListener("pointerdown", (event) => {
    if (phase !== "ready" || pending || stick.pointer !== undefined || (event.pointerType === "mouse" && event.button !== 0)) return;
    event.preventDefault(); stick.pointer = event.pointerId;
    try { stick.track.setPointerCapture(event.pointerId); } catch {}
    moveServo(name, event);
  });
  stick.track.addEventListener("pointermove", (event) => { if (event.pointerId === stick.pointer) { event.preventDefault(); moveServo(name, event); } });
  for (const nameEvent of ["pointerup", "pointercancel", "lostpointercapture"]) stick.track.addEventListener(nameEvent, (event) => {
    if (event.pointerId !== stick.pointer) return;
    stick.pointer = undefined; stick.position = 0; updateServoJog();
  });
}
drive.track.addEventListener("pointerdown", (event) => {
  if (phase !== "ready" || pending || drive.pointer !== undefined || (event.pointerType === "mouse" && event.button !== 0)) return;
  event.preventDefault(); drive.pointer = event.pointerId;
  try { drive.track.setPointerCapture(event.pointerId); } catch {}
  moveDrive(event);
});
drive.track.addEventListener("pointermove", (event) => { if (event.pointerId === drive.pointer) { event.preventDefault(); moveDrive(event); } });
function moveDrive(event) {
  const tx = driveTravel(), ty = servoTravel(drive);
  if (!(tx > 0 && ty > 0)) return;
  const { right, up } = pointerOffset(drive.track, event);
  drive.x = stickDeflection(right, tx);
  drive.y = stickDeflection(up, ty);
  updateDriveJog();
}
function releaseDrive() { drive.pointer = undefined; drive.x = drive.y = 0; updateDriveJog(); }
for (const nameEvent of ["pointerup", "pointercancel", "lostpointercapture"]) {
  drive.track.addEventListener(nameEvent, (event) => { if (event.pointerId === drive.pointer) releaseDrive(); });
  arm.track.addEventListener(nameEvent, (event) => { if (event.pointerId === arm.pointer) { arm.pointer = undefined; arm.position = 0; updateDriveJog(); } });
}
arm.track.addEventListener("pointerdown", (event) => {
  if (phase !== "ready" || pending || arm.pointer !== undefined || (event.pointerType === "mouse" && event.button !== 0)) return;
  event.preventDefault(); arm.pointer = event.pointerId;
  try { arm.track.setPointerCapture(event.pointerId); } catch {}
  moveArm(event);
});
arm.track.addEventListener("pointermove", (event) => { if (event.pointerId === arm.pointer) { event.preventDefault(); moveArm(event); } });
function moveArm(event) {
  const travel = servoTravel(arm); if (!(travel > 0)) return;
  arm.position = stickDeflection(pointerOffset(arm.track, event).up, travel);
  updateDriveJog();
}
document.addEventListener("visibilitychange", () => {
  if (document.visibilityState === "hidden") releaseAll();
  else syncViewport();
});
window.addEventListener("blur", releaseAll);
window.addEventListener("resize", syncViewport);
window.addEventListener("pageshow", syncViewport);
window.visualViewport?.addEventListener("resize", syncViewport);
window.visualViewport?.addEventListener("scroll", syncViewport);
portrait.addEventListener("change", () => { releaseAll(); render(); syncViewport(); });
statusButton.addEventListener("click", () => send("status", "status"));
stopButton.addEventListener("click", () => send("stop all", "stop"));
hotspotOnButton.addEventListener("click", () => send("hotspot on", "hotspot"));
hotspotOffButton.addEventListener("click", () => send("hotspot off", "hotspot"));
for (const form of servoForms) form.addEventListener("submit", (event) => {
  event.preventDefault(); if (!form.reportValidity()) return;
  const input = form.elements.namedItem("angle"); send(servoCommand(form.dataset.servo, input.valueAsNumber), "motion");
});
render(); syncViewport(); renderSticks();
if (!supported) setFeedback("A BLE-vezérléshez nyisd meg a HTTPS-oldalt Androidon, Chrome-ban.");
if ("serviceWorker" in navigator) {
  const hadController = Boolean(navigator.serviceWorker.controller);
  navigator.serviceWorker.addEventListener?.("controllerchange", () => { if (hadController) location.reload(); });
  navigator.serviceWorker.register("./sw.js").then(() => navigator.serviceWorker.ready)
    .then(() => { byId("offline").textContent = "A felület offline is megnyitható."; })
    .catch(() => { byId("offline").textContent = "Offline mentés sikertelen. Nyisd meg az oldalt később újra internetkapcsolattal."; });
} else byId("offline").textContent = "Ebben a böngészőben nem érhető el az offline mentés.";
