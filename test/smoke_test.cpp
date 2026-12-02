#include "platform_stubs.hpp"
#include "../src/main.cpp"
#include <iostream>
#include <regex>

#ifdef MINI_SKIDI_BLE_CONSOLE
namespace ble_console {

Inbox testInbox;
bool testEnabled;

bool begin() { testEnabled = true; testInbox.beginSession(); return true; }
uint32_t passkey() { return 123456; }
Status status() { return {testEnabled, testEnabled, testEnabled, 24, 600, {-1, -1, 0, -1, 0, -1}}; }
Stop takeStop() { return testInbox.takeStop(); }
bool takeCommand(Command& command) { return testInbox.take(command, millis(), testEnabled); }
bool commandAllowed(uint32_t session) { return testEnabled && testInbox.canRun(session); }
void append(const char*, size_t) {}
void pump() {}

}  // namespace ble_console
#endif

// Power-cycle stand-in for the servos: fresh objects with the compile-time limits (flash is kept).
void rebootServos() {
  bucketServo = InteractiveServo("bucket", smoke::PIN_BUCKET_SERVO, smoke::BUCKET_MIN_ANGLE,
                                 smoke::BUCKET_MAX_ANGLE, smoke::BUCKET_MIN_PULSE_US, smoke::BUCKET_MAX_PULSE_US,
                                 smoke::BUCKET_JOG_START_ANGLE);
  forkServo = InteractiveServo("fork", smoke::PIN_FORK_SERVO, smoke::FORK_MIN_ANGLE,
                               smoke::FORK_MAX_ANGLE, smoke::FORK_MIN_PULSE_US, smoke::FORK_MAX_PULSE_US,
                               smoke::FORK_JOG_START_ANGLE);
}

void reset() {
  Diagnostics.stopTransport();
  Diagnostics = diagnostic::Log();
  diagnostic::retained.magic = 0;
  udpInput.clear(); udpOutput.clear();
  failUdpSocket = failUdpBind = failUdpSend = false;
  udpReceiveError = EAGAIN;
  udpSocketCalls = udpRecvCalls = udpSendCalls = udpCloseCalls = 0;
  failAttach = failWrite = failDetach = false;
  leftMotor = InteractiveMotor("left", "forward", "reverse", smoke::PIN_LEFT_IN1,
                               smoke::PIN_LEFT_IN2, false, smoke::LEFT_RAMP_MS);
  rightMotor = InteractiveMotor("right", "forward", "reverse", smoke::PIN_RIGHT_IN1,
                                smoke::PIN_RIGHT_IN2, false, smoke::RIGHT_RAMP_MS);
  armMotor = InteractiveMotor("arm", "up", "down", smoke::PIN_ARM_IN1,
                              smoke::PIN_ARM_IN2, false, smoke::ARM_RAMP_MS);
  rebootServos();
  Preferences::store.clear();
  Preferences::failBegin = Preferences::failPut = false;
  Preferences::puts = Preferences::removes = 0;
  Console = MirroredConsole();
  ledcFailureLatched = faultInterruptSeen = faultObservedThisLoop = otaInProgress = wirelessReady = false;
  telnetConnected = wifiDisconnectSeen = bleMotionActive = false;
  wifiEventsRegistered = false;
#ifdef MINI_SKIDI_BLE_CONSOLE
  monitorRequested = monitorActive = false;
  monitorStopAttemptedAtMs = 0;
  ble_console::testInbox = {};
  ble_console::testEnabled = false;
#endif
  reportedWifiReason = lastWifiDisconnectReason = 0;
  telnetServer.begins = telnetServer.ends = 0;
  serialInput = telnetInput = {};
  Serial = Stream();
  telnetClient = NetworkClient();
  WiFi = FakeWiFi();
  ArduinoOTA = FakeOTA();
  clockMs = wifiStartedAtMs = 0;
  faultPinValue = HIGH;
  faultLevelKnown = lastFaultLow = false;
  observedFaultEvents = lastFaultEventAtMs = 0;
  afterCriticalExit = nullptr;
  ledcReadOverride = -1;
  padLevelOverride = -1;
  padInputEnableCalls = 0;
  attachCalls = detachCalls = ledcReadCalls = ledcReadFreqCalls = 0;
  for (unsigned i = 0; i < 32; ++i) { pinDuty[i] = 0; pinAttached[i] = false; }
  electricalEvents.clear();
  serialSpace = tcpWriteLimit = 128;
  tcpOutput.clear();
}
void command(const char* text, ConsoleSource source = ConsoleSource::Usb) {
  std::string line(text);
  handleCommand(line.data(), source);
}
void input(const std::string& text) {
  Serial.feed(text);
  while (Serial.available()) serviceSerial();
}
void stopped() {
  assert(!anyMotorActive() && !anyServoActive());
  for (auto pin : {3, 4, 5, 6, 7, 10, 20, 21}) assert(pinDuty[pin] == 0);
}

void udpControl(const std::string& text, uint32_t address = 0x01020304, uint16_t port = 43210) {
  sockaddr_in peer = {}; peer.sin_family = AF_INET; peer.sin_addr.s_addr = address; peer.sin_port = htons(port);
  udpInput.push_back({text, peer});
}
bool diagnosticContains(const std::string& fragment) {
  for (const auto& packet : udpOutput) if (packet.text.find(fragment) != std::string::npos) return true;
  return false;
}
void drainDiagnostics() { for (unsigned i = 0; i < 20; ++i) Diagnostics.pump(); }
void diagnosticTests() {
  reset(); Diagnostics.begin(); Diagnostics.startTransport();
  clockMs = 1000; Diagnostics.pump(); assert(udpOutput.empty()); // No watcher, no heartbeat traffic.
  udpControl("SKIDI_DIAG KEEP\n"); Diagnostics.pump(); assert(udpOutput.empty());
  udpControl("SKIDI_DIAG WATCH\n"); Diagnostics.pump();
  assert(udpOutput.size() <= 4 && diagnosticContains("BOOT "));
  drainDiagnostics(); assert(diagnosticContains("HEARTBEAT ") && diagnosticContains("COUNTERS "));
  for (const auto& packet : udpOutput) {
    unsigned long boot = 0, seq = 0, ms = 0; int consumed = 0;
    assert(std::sscanf(packet.text.c_str(), "SKIDI_DIAG boot=%lx seq=%lu ms=%lu %n", &boot, &seq, &ms, &consumed) == 3);
    assert(boot != 0 && seq != 0 && consumed > 0 && packet.text.size() <= 512 && packet.text.back() == '\n');
    assert(packet.text.find('\n') == packet.text.size() - 1);
    assert(packet.text.find(smoke::WIFI_STA_PASSWORD) == std::string::npos);
  }
  udpOutput.clear(); udpControl("SKIDI_DIAG WATCH\n"); Diagnostics.pump(); assert(udpOutput.empty()); // Renewal is not replay.
  udpControl("SKIDI_DIAG STOP\n", 99); Diagnostics.pump();
  Diagnostics.event("STILL_SUBSCRIBED"); Diagnostics.pump(); assert(diagnosticContains("STILL_SUBSCRIBED"));
  udpControl("SKIDI_DIAG STOP\n"); Diagnostics.pump(); udpOutput.clear();
  clockMs = 5000; Diagnostics.pump(); assert(udpOutput.empty());
  udpControl("SKIDI_DIAG WATCH\n", 99); Diagnostics.pump();
  assert(!udpOutput.empty()); for (const auto& packet : udpOutput) assert(packet.peer.sin_addr.s_addr == 99);

  reset(); Diagnostics.begin(); Diagnostics.startTransport(); clockMs = UINT32_MAX - 999;
  udpControl("SKIDI_DIAG WATCH\n"); drainDiagnostics(); udpOutput.clear();
  clockMs = 10000; udpControl("SKIDI_DIAG KEEP\n"); drainDiagnostics(); udpOutput.clear();
  clockMs = 39999; Diagnostics.pump(); assert(!udpOutput.empty()); udpOutput.clear();
  clockMs = 40000; Diagnostics.pump(); assert(udpOutput.empty()); // Expiry survives millis wrap.
  udpControl("SKIDI_DIAG KEEP\n"); Diagnostics.pump(); assert(udpOutput.empty());

  reset(); Diagnostics.begin(); Diagnostics.startTransport();
  for (unsigned i = 0; i < 100; ++i) Diagnostics.event("HISTORY item=%u", i);
  udpControl("SKIDI_DIAG WATCH\n"); drainDiagnostics();
  assert(diagnosticContains("BOOT ") && diagnosticContains("HISTORY item=99"));
  assert(!diagnosticContains("HISTORY item=0 ") && !diagnosticContains("HISTORY item=0\n"));
  char summary[384]; Diagnostics.summary(summary, sizeof(summary));
  assert(std::string(summary).find("overwritten=0 ") == std::string::npos);
  udpOutput.clear();
  for (unsigned i = 0; i < 100; ++i) Diagnostics.event("FLOOD item=%u", i);
  failUdpSend = true; const auto sendsBefore = udpSendCalls; Diagnostics.pump();
  assert(udpSendCalls - sendsBefore <= 4 && udpOutput.empty());
  failUdpSend = false; drainDiagnostics(); clockMs = 1000; drainDiagnostics();
  assert(diagnosticContains("COUNTERS "));
  Diagnostics.summary(summary, sizeof(summary));
  assert(std::string(summary).find("send_drops=0 ") == std::string::npos);
  assert(std::string(summary).find("replay_lost=0 ") == std::string::npos);

  reset(); Diagnostics.begin(); Diagnostics.startTransport();
  failUdpSend = true; udpControl("SKIDI_DIAG WATCH\n"); Diagnostics.pump();
  assert(udpSendCalls == 1 && udpOutput.empty());
  const auto failedBoot = udpLastAttempt;
  assert(failedBoot.find("BOOT ") != std::string::npos);
  clockMs = 9; drainDiagnostics(); assert(udpSendCalls == 1);
  clockMs = 10; failUdpSend = false; drainDiagnostics();
  assert(udpOutput.front().text == failedBoot); // Boot pending survives failure.
  udpOutput.clear(); Diagnostics.event("RETRY_ORIGINAL"); failUdpSend = true;
  Diagnostics.pump(); const auto original = udpLastAttempt; const auto failedCalls = udpSendCalls;
  clockMs = 19; drainDiagnostics(); assert(udpSendCalls == failedCalls);
  clockMs = 20; failUdpSend = false; Diagnostics.pump();
  assert(udpOutput.front().text == original); // Original history seq/time is retried.
  Diagnostics.summary(summary, sizeof(summary));
  assert(std::string(summary).find("last_send_errno=" + std::to_string(EAGAIN)) != std::string::npos);
  udpOutput.clear(); Diagnostics.priority("URGENT_RETRY"); failUdpSend = true;
  Diagnostics.pump(); const auto failedUrgent = udpLastAttempt;
  clockMs = 30; failUdpSend = false; Diagnostics.pump();
  assert(udpOutput.front().text == failedUrgent); // Urgent record survives failure too.
  drainDiagnostics(); udpOutput.clear();
  Diagnostics.event("BLOCKED_HISTORY"); failUdpSend = true; Diagnostics.pump();
  clockMs = 31; failUdpSend = false; Diagnostics.priority("NEW_OTA_ERROR_PRIORITY"); Diagnostics.pump();
  assert(udpOutput.front().text.find("NEW_OTA_ERROR_PRIORITY") != std::string::npos); // New urgent bypasses history backoff.
  drainDiagnostics(); udpOutput.clear();
  Diagnostics.event("LOST_WHILE_BLOCKED"); failUdpSend = true; Diagnostics.pump();
  for (unsigned i = 0; i < 100; ++i) Diagnostics.event("BLOCKED_FLOOD item=%u", i);
  clockMs = 41; failUdpSend = false; drainDiagnostics();
  assert(!diagnosticContains("LOST_WHILE_BLOCKED") && diagnosticContains("BLOCKED_FLOOD item=99"));
  Diagnostics.summary(summary, sizeof(summary)); assert(std::string(summary).find("replay_lost=0 ") == std::string::npos);

  for (const auto& expected : {std::pair<esp_reset_reason_t, const char*>{ESP_RST_USB, "USB"},
                             {ESP_RST_JTAG, "JTAG"}, {ESP_RST_EFUSE, "EFUSE"},
                             {ESP_RST_PWR_GLITCH, "PWR_GLITCH"}, {ESP_RST_CPU_LOCKUP, "CPU_LOCKUP"}}) {
    reset(); fakeResetReason = expected.first; Diagnostics.begin(); Diagnostics.startTransport();
    udpControl("SKIDI_DIAG WATCH\n"); drainDiagnostics();
    assert(diagnosticContains("reset=" + std::to_string(expected.first) + "(" + expected.second + ")"));
  }
  fakeResetReason = ESP_RST_POWERON;

  reset(); Diagnostics.begin(); Diagnostics.startTransport();
  for (const std::string& invalid : {std::string("SKIDI_DIAG WATCH"), std::string("SKIDI_DIAG WATCH\r\n"),
       std::string("SKIDI_DIAG WATCH\n\0", 18), std::string(1024, 'x'), std::string("SKIDI_DIAG KEEP\n"), std::string("SKIDI_DIAG STOP\n")}) udpControl(invalid);
  const auto receivedBefore = udpRecvCalls; Diagnostics.pump();
  assert(udpRecvCalls - receivedBefore == 2 && udpInput.size() == 4 && udpOutput.empty());
  drainDiagnostics(); Diagnostics.summary(summary, sizeof(summary));
  assert(std::string(summary).find("rejected=6 ") != std::string::npos);
  udpReceiveError = EIO; Diagnostics.pump(); udpReceiveError = EAGAIN;
  Diagnostics.summary(summary, sizeof(summary)); assert(std::string(summary).find("rx_errors=1 ") != std::string::npos);

  reset(); Diagnostics.begin(); failUdpSocket = true; Diagnostics.startTransport(); Diagnostics.startTransport();
  assert(udpSocketCalls == 1);
  clockMs = 1000; failUdpSocket = false; failUdpBind = true; Diagnostics.startTransport(); assert(udpCloseCalls == 1);
  clockMs = 2000; failUdpBind = false; Diagnostics.startTransport();
  udpControl("SKIDI_DIAG WATCH\n"); drainDiagnostics(); assert(diagnosticContains("socket_failed") && diagnosticContains("bind_failed"));

  reset(); setup(); WiFi.state = WL_CONNECTED; serviceWireless(); Diagnostics.loopEntered();
  udpControl("SKIDI_DIAG WATCH\n"); drainDiagnostics(); udpOutput.clear();
  for (unsigned i = 0; i < 100; ++i) Diagnostics.event("BACKLOG item=%u", i);
  ArduinoOTA.start(); assert(!udpOutput.empty() && udpOutput.front().text.find("OTA_START") != std::string::npos); stopped();
  udpOutput.clear(); clockMs = 300; ArduinoOTA.progress(100, 1000);
  drainDiagnostics(); assert(diagnosticContains("OTA_PROGRESS bytes=100 total=1000 elapsed_ms=300"));
  for (unsigned i = 0; i < 100; ++i) Diagnostics.event("BACKLOG item=%u", i);
  clockMs = 400; WiFi.event(ARDUINO_EVENT_WIFI_STA_DISCONNECTED, {{36}});
  udpOutput.clear(); clockMs = 1300; ArduinoOTA.error(OTA_CONNECT_ERROR);
  assert(!udpOutput.empty() && udpOutput.front().text.find("OTA_ERROR error=2(CONNECT) phase=transfer") != std::string::npos);
  assert(udpOutput.front().text.find("wifi_reason=36") != std::string::npos);
  drainDiagnostics(); assert(diagnosticContains("event_ms=400"));
  udpOutput.clear(); clockMs = 1310; ArduinoOTA.error(OTA_END_ERROR);
  assert(!udpOutput.empty());
  assert(udpOutput.front().text.find("error=4(END) phase=transfer bytes=100 total=1000 elapsed_ms=1310") != std::string::npos);
  assert(diagnostic::readRetained().stage == 4 && diagnostic::readRetained().bytes == 100);
  const auto previousBoot = diagnostic::readRetained().boot;
  Diagnostics.stopTransport(); Diagnostics = diagnostic::Log(); fakeResetReason = ESP_RST_SW; clockMs = 0;
  Diagnostics.begin(); Diagnostics.startTransport(); udpOutput.clear();
  for (unsigned i = 0; i < 100; ++i) Diagnostics.event("AFTER_BOOT item=%u", i);
  udpControl("SKIDI_DIAG WATCH\n"); drainDiagnostics();
  assert(diagnosticContains("rtc_valid=1") && diagnosticContains("prev_ota_stage=4 prev_bytes=100 prev_total=1000"));
  assert(diagnostic::readRetained().boot != previousBoot);
  diagnostic::retained.bytes ^= 1; // Even paired byte/total corruption cannot cancel in FNV.
  diagnostic::retained.total ^= 1;
  Diagnostics.stopTransport(); Diagnostics = diagnostic::Log(); Diagnostics.begin(); Diagnostics.startTransport(); udpOutput.clear();
  udpControl("SKIDI_DIAG WATCH\n"); drainDiagnostics(); assert(diagnosticContains("rtc_valid=0"));

  reset(); setup(); WiFi.state = WL_CONNECTED; serviceWireless();
  udpControl("SKIDI_DIAG WATCH\n"); drainDiagnostics();
  ArduinoOTA.start(); clockMs = 500; ArduinoOTA.progress(1000, 1000);
  udpOutput.clear(); ArduinoOTA.endCallback(); assert(!udpOutput.empty()); assert(udpOutput.front().text.find("OTA_END") != std::string::npos);
  udpOutput.clear(); clockMs = 9000; ArduinoOTA.error(OTA_AUTH_ERROR);
  assert(udpOutput.front().text.find("error=0(AUTH) phase=prestart bytes=0 total=0 elapsed_ms=0") != std::string::npos);
  udpOutput.clear(); clockMs = 9500; ArduinoOTA.error(OTA_BEGIN_ERROR);
  assert(!udpOutput.empty());
  assert(udpOutput.front().text.find("error=1(BEGIN) phase=prestart bytes=0 total=0 elapsed_ms=0") != std::string::npos);
  stopped();

  reset(); setup(); WiFi.state = WL_CONNECTED; serviceWireless();
  for (unsigned i = 0; i < 100; ++i) Diagnostics.event("HISTORY item=%u", i);
  udpControl("SKIDI_DIAG WATCH\n"); // Subscription still pending when the OTA callback runs.
  ArduinoOTA.error(OTA_AUTH_ERROR);
  assert(!udpOutput.empty() && udpOutput.front().text.find("OTA_ERROR") != std::string::npos);

  reset(); Diagnostics.begin(); Diagnostics.startTransport();
  for (unsigned i = 0; i < 100; ++i) Diagnostics.wifiEvent(ARDUINO_EVENT_WIFI_STA_DISCONNECTED, 36);
  clockMs = 1000; udpControl("SKIDI_DIAG WATCH\n"); drainDiagnostics();
  assert(diagnosticContains("wifi_queue_drops=92"));
  // Large transport counters remain visible in COUNTERS, without truncating its tail.
  udpOutput.clear(); Diagnostics.consoleDrop(UINT32_MAX); Diagnostics.consoleTransportDrop(true, UINT32_MAX);
  Diagnostics.consoleTransportDrop(false, UINT32_MAX); clockMs = 2000; drainDiagnostics();
  assert(diagnosticContains("console_drop_bytes=4294967295") && diagnosticContains("tcp_drop_bytes=4294967295"));
  assert(diagnosticContains("text_truncated=0 rx_errors=0 socket_errors=0"));
  reset();
}

void motorDriverTests() {
  reset(); command("motor arm up 100 100");
  assert(ledcReadCalls == 1 && ledcReadFreqCalls == 1);
  clockMs = 50; serviceSafety(); assert(pinDuty[4] == 255 && ledcReadCalls == 1);
  serviceSafety(); assert(ledcReadCalls == 1); // Same millisecond is too soon to sample.
  clockMs = 51; serviceSafety(); assert(ledcReadCalls == 2);
  for (clockMs = 52; clockMs < 100; ++clockMs) serviceSafety();
  serviceSafety(); stopped(); assert(ledcReadCalls == 2 && ledcReadFreqCalls == 2);
  printStatus(); for (unsigned i = 0; i < 40; ++i) Console.flush();
  assert(Serial.output.find("stage=start mode=pwm pin=4 cmd=0 reg=0 expected=0 freq=0 expected_freq=0 pad=0 idle_pad=0") != std::string::npos);
  assert(Serial.output.find("stage=target mode=pwm pin=4 cmd=255 reg=256 expected=256 freq=20000 expected_freq=20000 pad=1 idle_pad=0") != std::string::npos);
  assert(Serial.output.find("stage=stop dir=up elapsed_ms=100 cmd=255 target=255 target_sampled=1") != std::string::npos);
  assert(Serial.output.find("sample=target reg=256 freq=20000 pad=1 idle_pad=0 sample_ms=51 zero=1 detach=1") != std::string::npos);
  assert(Serial.output.find("stage=last_pulse") != std::string::npos);

  // A command may reach its target immediately before expiry, without a settled sample.
  reset(); command("motor left forward 100 51");
  clockMs = 50; serviceSafety(); clockMs = 51; serviceSafety(); stopped();
  assert(ledcReadCalls == 1);
  for (unsigned i = 0; i < 40; ++i) Console.flush();
  assert(Serial.output.find("cmd=255 target=255 target_sampled=0 sample=start") != std::string::npos);

  reset(); clockMs = UINT32_MAX - 50; command("motor right forward 100 100");
  clockMs = UINT32_MAX; serviceSafety(); clockMs = 0; serviceSafety();
  assert(ledcReadCalls == 2 && rightMotor.isActive());
  ledcReadOverride = 123; printStatus(); assert(!ledcFailureLatched && rightMotor.isActive());
  clockMs = 49; serviceSafety(); stopped();
  for (unsigned i = 0; i < 40; ++i) Console.flush();
  assert(Serial.output.find("stage=status mode=pwm pin=7 cmd=255 reg=123") != std::string::npos);

  reset(); faultPinValue = LOW; serviceSafety(); assert(observedFaultEvents == 1);
  for (unsigned i = 0; i < 1000; ++i) serviceSafety();
  assert(observedFaultEvents == 1 && !anyMotorActive());
  faultPinValue = HIGH; serviceSafety(); printStatus();
  for (unsigned i = 0; i < 40; ++i) Console.flush();
  const auto asserted = Serial.output.find("event=ASSERTED");
  assert(asserted != std::string::npos && Serial.output.find("event=ASSERTED", asserted + 1) == std::string::npos);
  assert(Serial.output.find("event=CLEARED observed=1") != std::string::npos);
  assert(Serial.output.find("connection unverified") != std::string::npos);

  reset(); command("motor left forward 100 100"); clockMs = 50; serviceSafety();
  clockMs = 51; faultPinValue = LOW; serviceSafety(); stopped();
  assert(observedFaultEvents == 1 && electricalEvents.back() != "log");
  for (unsigned i = 0; i < 40; ++i) Console.flush();
  assert(Serial.output.find("stage=stop") < Serial.output.find("event=ASSERTED"));

  reset(); command("motor right forward 100 100");
  onFaultFalling(); onFaultFalling(); serviceSafety(); stopped();
  assert(observedFaultEvents == 1 && !faultPending()); // Coalesced ISR edges are one observation.
  command("motor arm up"); stopped(); // The same-loop safety guard remains active.
  for (unsigned i = 0; i < 40; ++i) Console.flush();
  assert(Serial.output.find("level=HIGH event=SHORT_PULSE observed=1") != std::string::npos);
  onFaultFalling(); serviceSafety(); assert(observedFaultEvents == 2);

  reset(); afterCriticalExit = onFaultFalling; serviceSafety();
  assert(faultPending() && observedFaultEvents == 0); // IRQ immediately after atomic consume survives.
  serviceSafety(); assert(!faultPending() && observedFaultEvents == 1);
}


void levelProbeTests() {
  // The PWM path must enable the pad input buffer, or every pad readback lies.
  reset(); command("motor arm up 100 100");
  assert(padInputEnableCalls == 1);
  clockMs = 100; serviceSafety(); stopped();

  // A pad stuck low while the LEDC register reads FULL ON is the case the
  // register-only diagnostics could not see.
  reset(); padLevelOverride = 0; command("motor arm up 100 100");
  clockMs = 50; serviceSafety(); clockMs = 51; serviceSafety();
  for (int i = 0; i < 40; ++i) Console.flush();
  assert(Serial.output.find("stage=target mode=pwm pin=4 cmd=255 reg=256 expected=256 "
                            "freq=20000 expected_freq=20000 pad=0 idle_pad=0") != std::string::npos);
  clockMs = 100; serviceSafety(); stopped();

  // level: static digitalWrite drive, no LEDC channel at all.
  reset(); command("level arm up");
  assert(armMotor.isActive() && attachCalls == 0 && padInputEnableCalls == 0);
  assert(pinDuty[smoke::PIN_ARM_IN1] == HIGH && pinDuty[smoke::PIN_ARM_IN2] == LOW);
  assert(!pinAttached[smoke::PIN_ARM_IN1] && ledcReadCalls == 0);
  for (int i = 0; i < 40; ++i) Console.flush();
  assert(Serial.output.find("MOTOR arm up: mode=level target=255/255, timeout=3000 ms")
         != std::string::npos);
  assert(Serial.output.find("stage=start mode=level pin=4 cmd=255 reg=0 expected=0 freq=0 "
                            "expected_freq=0 pad=1 idle_pad=0") != std::string::npos);
  clockMs = smoke::LEVEL_DEFAULT_DURATION_MS - 1; serviceSafety();
  assert(armMotor.isActive() && pinDuty[smoke::PIN_ARM_IN1] == HIGH);
  clockMs = smoke::LEVEL_DEFAULT_DURATION_MS; serviceSafety();
  stopped(); assert(allOutputsReleased() && detachCalls == 0);

  reset(); command("level arm down 5000");
  assert(pinDuty[smoke::PIN_ARM_IN2] == HIGH && pinDuty[smoke::PIN_ARM_IN1] == LOW);
  clockMs = 5000; serviceSafety(); stopped();

  // The probe obeys every existing stop, fault, servo and OTA guard.
  reset(); command("level left forward"); assert(leftMotor.isActive());
  command("stop left"); stopped();
  reset(); command("level right reverse"); command("stop all"); stopped();
  reset(); command("level arm up"); faultPinValue = LOW; serviceSafety(); stopped();
  reset(); command("servo bucket 90"); command("level arm up");
  assert(bucketServo.isActive() && !anyMotorActive() && pinDuty[smoke::PIN_ARM_IN1] == 0);
  command("stop all"); stopped();
  reset(); setup(); WiFi.state = WL_CONNECTED; serviceWireless();
  ArduinoOTA.start(); command("level arm up"); stopped(); ArduinoOTA.error(1);

  // A running probe refuses new commands and keeps the same 1000 ms cooldown.
  reset(); command("level arm up 1000");
  command("motor arm up 100 200"); command("level arm down");
  assert(armMotor.isActive() && pinDuty[smoke::PIN_ARM_IN1] == HIGH && attachCalls == 0);
  clockMs = 1000; serviceSafety(); stopped();
  clockMs = 1999; command("level arm up"); stopped();
  clockMs = 2000; command("level arm up"); assert(armMotor.isActive());
  command("stop arm"); stopped();

  for (auto bad : {"level", "level arm", "level bogus up", "level arm sideways",
                   "level left up", "level arm forward", "level arm up 0",
                   "level arm up 5001", "level arm up -1", "level arm up 100 extra"}) {
    reset(); command(bad); stopped();
    assert(attachCalls == 0 && pinDuty[smoke::PIN_ARM_IN1] == 0);
  }
}

#ifdef MINI_SKIDI_BLE_CONSOLE
void bleCommand(const char* text) {
  ble_console::Command command{};
  std::snprintf(command.text, sizeof(command.text), "%s", text);
  assert(ble_console::testInbox.enqueue(command, millis()));
  loop();
}

void monitorModeTests() {
  reset(); setup(); loop();
  assert(ble_console::status().enabled && !monitorActive && !monitorRequested);
  assert(WiFi.begins == 0 && WiFi.getMode() == WIFI_OFF && ArduinoOTA.handles == 0 && udpSocketCalls == 0);
  command("monitor on", ConsoleSource::Tcp); loop(); assert(!monitorRequested && WiFi.begins == 0);

  bleCommand("motor left forward");
  assert(leftMotor.isActive());
  bleCommand("monitor on");
  assert(monitorRequested && !monitorActive && WiFi.begins == 0);
  command("motor right forward");
  assert(!rightMotor.isActive());
  clockMs += 500; loop(); stopped();
  assert(monitorActive && WiFi.begins == 1 && WiFi.eventRegistrations == 1 && ArduinoOTA.begins == 0);
  clockMs += smoke::WIFI_RETRY_INTERVAL_MS; loop();
  assert(WiFi.begins == 2 && ArduinoOTA.begins == 0 && WiFi.eventRegistrations == 1);
  WiFi.state = WL_CONNECTED; loop();
  assert(wirelessReady && telnetServer.begins == 1 && ArduinoOTA.begins == 1 && udpSocketCalls == 1);
  udpControl("SKIDI_DIAG WATCH\n"); loop(); drainDiagnostics();
  assert(diagnosticContains("WIFI_CONNECTED"));

  const unsigned otaHandles = ArduinoOTA.handles;
  bleCommand("motor right forward");
  assert(rightMotor.isActive() && ArduinoOTA.handles == otaHandles);
  bleCommand("monitor off");
  assert(!monitorRequested && monitorActive && ArduinoOTA.handles == otaHandles);
  WiFi.failModeOff = true;
  clockMs += 500; loop(); stopped();
  assert(WiFi.offAttempts == 1 && monitorActive && !wirelessReady);
  assert(ArduinoOTA.ends == 1 && telnetServer.ends == 1 && udpCloseCalls == 1);
  loop(); assert(WiFi.offAttempts == 1);
  WiFi.failModeOff = false;
  clockMs += MonitorStopRetryMs; loop();
  assert(!monitorActive && WiFi.getMode() == WIFI_OFF && WiFi.offAttempts == 2);

  bleCommand("monitor on");
  WiFi.state = WL_CONNECTED; loop();
  assert(wirelessReady && WiFi.begins == 3 && ArduinoOTA.begins == 2 && WiFi.eventRegistrations == 1);
  ArduinoOTA.start();
  bleCommand("monitor off"); assert(monitorRequested && monitorActive && otaInProgress);
  bleCommand("motor left forward"); stopped();
  ArduinoOTA.error(OTA_RECEIVE_ERROR);
  // An intentional switch off clears the parser/client even for a live TCP connection.
  telnetConnected = telnetClient.online = true;
  telnetInput.length = 5;
  bleCommand("monitor off");
  assert(!monitorActive && !telnetConnected && !telnetClient.online && telnetInput.length == 0);
  assert(ArduinoOTA.ends == 2 && telnetServer.ends == 2 && udpCloseCalls == 2);
}
#endif

// ---- servojog: slow joystick-like rate control of the estimated servo angle ----

// Parses the "last signal=NNN.NNN deg" status line (milli-degrees); -1 if absent.
long estimateMdeg(const char* name) {
  for (int i = 0; i < 80; ++i) Console.flush();
  Serial.output.clear();
  printStatus();
  for (int i = 0; i < 120; ++i) Console.flush();
  const std::string out = Serial.output;
  Serial.output.clear();
  const std::string key = std::string("  servo ") + name + ": ";
  const auto line = out.find(key);
  if (line == std::string::npos) return -1;
  const auto at = out.find("last signal=", line);
  long whole = 0, fraction = 0;
  if (at == std::string::npos || std::sscanf(out.c_str() + at, "last signal=%ld.%ld deg", &whole, &fraction) != 2) return -1;
  return whole * 1000 + fraction;
}
std::string drainOutput() {
  for (int i = 0; i < 120; ++i) Console.flush();
  const std::string out = Serial.output;
  Serial.output.clear();
  return out;
}
// Only the servojog lines (the first safety pass also prints one FAULT INITIAL line).
std::string drainJog() {
  const std::string out = drainOutput();
  std::string jog;
  for (size_t at = 0; at < out.size();) {
    const auto end = out.find('\n', at);
    const std::string line = out.substr(at, end == std::string::npos ? std::string::npos : end - at + 1);
    if (line.compare(0, 4, "JOG ") == 0) jog += line;
    if (end == std::string::npos) break;
    at = end + 1;
  }
  return jog;
}
int dutyFor(long mdeg) {  // Same integer math as the firmware (1000..2000 us over 0..180 deg).
  const long pulse = 1000 + mdeg * 1000 / 180000;
  return static_cast<int>((pulse * 16384 + 10000) / 20000);
}
// Sends `text` now and every `refreshMs`, stepping the safety loop every `stepMs`.
void jogFor(const char* text, uint32_t durationMs, uint32_t refreshMs = 100, uint32_t stepMs = 1,
            ConsoleSource source = ConsoleSource::Usb) {
  const uint32_t end = clockMs + durationMs;
  uint32_t nextCommand = clockMs;
  while (clockMs < end) {
    if (clockMs >= nextCommand) { command(text, source); nextCommand += refreshMs; }
    clockMs += stepMs;
    serviceSafety();
  }
}

void servoJogTests() {
  // Rate integration: 100% = exactly 60 deg/s from the 90 deg bucket start estimate.
  reset(); command("servojog 100 0");
  assert(bucketServo.isJogging() && !forkServo.isActive() && !pinAttached[21]);
  assert(pinDuty[20] == dutyFor(90000) && attachCalls == 1); // First engagement writes the start directly.
  jogFor("servojog 100 0", 1000);
  assert(estimateMdeg("bucket") == 150000 && pinDuty[20] == dutyFor(150000));
  reset(); jogFor("servojog 10 0", 1000); assert(estimateMdeg("bucket") == 96000);
  reset(); jogFor("servojog 1 0", 1000); assert(estimateMdeg("bucket") == 90600); // Sub-step remainders accumulate.
  reset(); jogFor("servojog -1 0", 1000); assert(estimateMdeg("bucket") == 89400);
  reset(); jogFor("servojog -100 0", 500); assert(estimateMdeg("bucket") == 60000);
  reset(); jogFor("servojog +100 -0", 500); assert(estimateMdeg("bucket") == 120000);
  reset(); jogFor("servojog 60 0", 1001, 100, 7); // Coarse loop steps integrate the same way.
  assert(estimateMdeg("bucket") == 90000 + 36036);
  reset(); jogFor("servojog 0 100", 500); assert(estimateMdeg("fork") == 45000 + 30000 && !bucketServo.isActive());
  reset(); jogFor("servojog 100 -50", 1000); // Both axes at once, each with its own rate.
  assert(estimateMdeg("bucket") == 150000 && estimateMdeg("fork") == 45000 - 30000);

  // Nothing is printed on engage-refresh or per-step updates; only one engage line.
  reset(); jogFor("servojog 20 0", 450);
  assert(drainJog() == "JOG bucket engaged\n");

  // Calibration limits: bucket 0..180, fork 0..90; a pushed stick just stays at the limit.
  reset(); jogFor("servojog -100 0", 3000);
  assert(estimateMdeg("bucket") == 0 && pinDuty[20] == 819 && bucketServo.isJogging());
  reset(); jogFor("servojog 100 0", 3000);
  assert(estimateMdeg("bucket") == 180000 && pinDuty[20] == 1638 && bucketServo.isJogging());
  reset(); jogFor("servojog 0 100", 1000);
  assert(estimateMdeg("fork") == 90000 && pinDuty[21] == 1229 && forkServo.isJogging());
  jogFor("servojog 0 100", 1000); assert(estimateMdeg("fork") == 90000);
  jogFor("servojog 0 -100", 100); assert(estimateMdeg("fork") == 84000); // Leaves the limit at once.
  reset(); jogFor("servojog 0 -100", 1000);
  assert(estimateMdeg("fork") == 0 && pinDuty[21] == 819);
  reset(); command("servo fork 120"); stopped(); assert(attachCalls == 0);
  command("servo fork 91"); stopped(); assert(attachCalls == 0);
  command("servo fork 90"); assert(forkServo.isActive() && pinDuty[21] == 1229);
  command("stop all"); stopped();

  // Hold: the signal stays on for 500 ms after the last accepted jog, then is released.
  reset(); command("servojog 50 0");
  clockMs = 499; serviceSafety(); assert(bucketServo.isJogging() && pinAttached[20]);
  clockMs = 500; serviceSafety(); stopped(); assert(allOutputsReleased() && pinAttached[20] == false);
  assert(drainJog() == "JOG bucket engaged\nJOG bucket released at 105.0 deg\n");
  assert(estimateMdeg("bucket") == 105000);
  // A late loop does not integrate past the deadline.
  reset(); command("servojog 50 0"); clockMs = 499; serviceSafety(); clockMs = 800; serviceSafety(); stopped();
  assert(estimateMdeg("bucket") == 105000);
  // 0% holds the position (signal stays on) until the deadline.
  reset(); command("servojog 50 0"); clockMs = 200; command("servojog 0 0");
  assert(bucketServo.isJogging() && !forkServo.isActive());
  clockMs = 699; serviceSafety(); assert(bucketServo.isJogging() && estimateMdeg("bucket") == 96000);
  assert(pinDuty[20] == dutyFor(96000));
  clockMs = 700; serviceSafety(); stopped(); assert(estimateMdeg("bucket") == 96000);
  // Idle servos are not engaged by 0%, and status keeps its format.
  reset(); command("servojog 0 0"); stopped(); assert(attachCalls == 0);
  command("servojog 10 0"); clockMs = 500; serviceSafety(); stopped();
  Serial.output.clear(); printStatus(); for (int i = 0; i < 120; ++i) Console.flush();
  assert(Serial.output.find("  servo bucket: signal off, last signal=93.000 deg/1516 us (not measured), GPIO20") != std::string::npos);
  assert(Serial.output.find("  servo fork: signal off, last signal=0.000 deg/0 us (position unknown), GPIO21") != std::string::npos);
  reset(); command("servojog 10 0"); Serial.output.clear(); printStatus(); for (int i = 0; i < 120; ++i) Console.flush();
  assert(Serial.output.find("  servo bucket: signal active, last signal=90.000 deg/1500 us (not measured), GPIO20") != std::string::npos);

  // A refresh extends the deadline silently.
  reset(); command("servojog 20 0"); clockMs = 400; command("servojog 20 0");
  assert(drainJog() == "JOG bucket engaged\n");
  clockMs = 899; serviceSafety(); assert(bucketServo.isJogging() && drainJog().empty());
  clockMs = 900; serviceSafety(); stopped();
  assert(drainJog() == "JOG bucket released at 100.8 deg\n");
  // Every accepted servojog refreshes both engaged servos, including one held at 0%.
  reset(); command("servojog 20 20"); clockMs = 300; command("servojog 0 20");
  clockMs = 500; serviceSafety(); assert(bucketServo.isJogging() && forkServo.isJogging());
  clockMs = 799; serviceSafety(); assert(bucketServo.isJogging() && forkServo.isJogging());
  clockMs = 800; serviceSafety(); stopped();
  assert(estimateMdeg("bucket") == 90000 + 3600 && estimateMdeg("fork") == 45000 + 3600 + 6000);
  // Invalid arguments never extend or change a running jog.
  reset(); command("servojog 50 0"); clockMs = 400; command("servojog 50 101");
  clockMs = 500; serviceSafety(); stopped(); assert(estimateMdeg("bucket") == 105000);
  // The deadline also holds across millis() wrap.
  reset(); clockMs = UINT32_MAX - 200; command("servojog 50 0");
  clockMs = 298; serviceSafety(); assert(bucketServo.isJogging());
  clockMs = 299; serviceSafety(); stopped(); assert(estimateMdeg("bucket") == 105000);

  // Re-engage after release: same estimate, no jump, no rest.
  reset(); jogFor("servojog 100 0", 500); clockMs += 500; serviceSafety(); stopped();
  // 500 ms jogged, then the last rate (refreshed at 400 ms) runs on until the 900 ms deadline.
  assert(estimateMdeg("bucket") == 90000 + 54000);
  drainOutput(); attachCalls = 0; command("servojog 10 0");
  assert(bucketServo.isJogging() && attachCalls == 1 && pinDuty[20] == dutyFor(144000));
  assert(drainJog() == "JOG bucket engaged\n" && estimateMdeg("bucket") == 144000);
  clockMs += 1; serviceSafety(); command("stop all"); stopped();
  // The plain command keeps its 1 s rest after a jog release.
  reset(); command("servojog 50 0"); clockMs = 500; serviceSafety(); stopped();
  clockMs = 1499; command("servo bucket 60"); stopped();
  clockMs = 1500; command("servo bucket 60"); assert(bucketServo.isActive() && !bucketServo.isJogging());
  clockMs = 1500 + 1000; serviceSafety(); stopped();
  // A plain command also sets the estimate that a later jog starts from.
  clockMs += 1000; command("servo bucket 30"); assert(bucketServo.isActive());
  clockMs += 600; serviceSafety(); clockMs += 400; serviceSafety(); stopped();
  command("servojog 10 0"); assert(pinDuty[20] == dutyFor(30000)); command("stop all");

  // First engagement uses the per-servo default start estimate.
  reset(); command("servojog 0 10"); assert(forkServo.isJogging() && !bucketServo.isActive());
  assert(pinDuty[21] == dutyFor(45000) && estimateMdeg("fork") == 45000);
  assert(estimateMdeg("bucket") == 0);  // Bucket stays "position unknown".
  command("stop all"); stopped();

  // Stop paths: stop all, servo off, fault, OTA and WiFi/BLE-independent state all clear the jog.
  reset(); command("servojog 50 50"); clockMs = 100; serviceSafety();
  command("stop all"); stopped(); clockMs = 200; serviceSafety(); stopped();
  assert(estimateMdeg("bucket") == 93000 && estimateMdeg("fork") == 48000);
  command("servojog 0 0"); stopped(); // Rate 0 after stop all: nothing re-engages.
  reset(); command("servojog 50 50"); clockMs = 100; serviceSafety();
  command("servo bucket off"); assert(!bucketServo.isActive() && forkServo.isJogging() && !pinAttached[20]);
  clockMs = 300; serviceSafety(); assert(!bucketServo.isActive() && estimateMdeg("bucket") == 93000);
  command("servo fork off"); stopped();
  reset(); command("servojog 50 50"); faultPinValue = LOW; serviceSafety(); stopped();
  command("servojog 50 50"); stopped(); faultPinValue = HIGH; faultObservedThisLoop = false; serviceSafety();
  command("servojog 50 50"); assert(anyServoActive()); command("stop all");
  reset(); setup(); WiFi.state = WL_CONNECTED; serviceWireless();
  command("servojog 50 50"); assert(anyServoActive());
  ArduinoOTA.start(); stopped(); command("servojog 50 50"); stopped(); ArduinoOTA.error(1); stopped();
  reset(); wirelessReady = true; WiFi.state = WL_CONNECTED; command("servojog 50 0"); WiFi.state = 0;
  serviceSafety(); stopped();

  // BLE: a jog is a BLE motion; the 500 ms hold equals the BLE signal limit.
  reset(); command("servojog 50 0", ConsoleSource::Ble);
  assert(bleMotionActive && bucketServo.isJogging());
  clockMs = 499; serviceSafety(); assert(bleMotionActive);
  clockMs = 500; serviceSafety(); stopped(); assert(!bleMotionActive);
  reset(); command("servojog 0 0", ConsoleSource::Ble); assert(!bleMotionActive); // Nothing engaged.

  // Mutual exclusion with DC motors and plain servo commands.
  reset(); command("motor left forward"); command("servojog 10 10");
  assert(!anyServoActive() && attachCalls == 1 && leftMotor.isActive());
  command("stop all"); stopped();
  reset(); command("servojog 10 0"); command("motor left forward"); command("level arm up");
  assert(!anyMotorActive() && attachCalls == 1);
  command("servo fork 30"); assert(!forkServo.isActive() && attachCalls == 1);
  command("servo bucket 30"); assert(bucketServo.isJogging() && attachCalls == 1);
  command("stop all"); stopped();
  reset(); command("servo bucket 90"); command("servojog 10 10");
  assert(bucketServo.isActive() && !bucketServo.isJogging() && !forkServo.isActive() && attachCalls == 1);
  clockMs = 1000; serviceSafety(); stopped();

  // Invalid arguments change nothing.
  for (auto bad : {"servojog", "servojog 10", "servojog 10 20 30", "servojog 101 0", "servojog -101 0",
                   "servojog 0 101", "servojog 0 -101", "servojog a 0", "servojog 1.5 0", "servojog 5x 0",
                   "servojog 0x10 0", "servojog 10 --5", "servojog 99999999999999999999 0",
                   "servojog bucket fork", "servojog 10 1e1"}) {
    reset(); command(bad); stopped(); assert(attachCalls == 0);
    assert(drainOutput().find("Command rejected") != std::string::npos && estimateMdeg("bucket") == 0);
  }
  reset(); command("servojog 20 0"); clockMs = 200; command("servojog 20 200"); command("servojog x");
  assert(bucketServo.isJogging() && !forkServo.isActive()); // Rejected lines leave the running jog alone.
  clockMs = 500; serviceSafety(); stopped(); assert(estimateMdeg("bucket") == 96000);
  reset(); command("servojog 10 200"); assert(drainOutput().find("Command rejected") != std::string::npos);

  // LEDC failures latch and stop jogging; the pulse is only written when the duty changes.
  reset(); failAttach = true; command("servojog 10 0"); assert(ledcFailureLatched); stopped();
  reset(); failWrite = true; command("servojog 10 0"); assert(ledcFailureLatched); stopped();
  reset(); command("servojog 1 0"); failWrite = true;
  for (int i = 0; i < 60; ++i) { ++clockMs; serviceSafety(); }  // 1% moves <0.1 deg: same duty, no write.
  assert(!ledcFailureLatched && bucketServo.isJogging());
  command("servojog 100 0");
  for (int i = 0; i < 20; ++i) { ++clockMs; serviceSafety(); }  // 100% crosses a duty step: write fails.
  assert(ledcFailureLatched); stopped();
  reset(); command("servojog 50 0"); failDetach = true; command("servo bucket off");
  assert(ledcFailureLatched && !allOutputsReleased());
  failDetach = false; serviceSafety(); stopped();

  // Help documents the command.
  reset(); command("help");
  const std::string help = drainOutput();
  assert(help.find("servojog <bucket> <fork>") != std::string::npos && help.find("60 deg/s") != std::string::npos);
  assert(help.find("fork 0..90 deg") != std::string::npos);
}

// ---- servocal: calibrated end stops from the estimated angle, kept in flash ----

std::string cal(const char* text) {
  drainOutput();
  command(text);
  return drainOutput();
}
bool has(const std::string& text, const char* fragment) { return text.find(fragment) != std::string::npos; }
// The status line parsed by the webapp (format must not change).
std::string limitsLine() {
  printStatus();
  const std::string out = drainOutput();
  static const std::regex pattern(R"(servo limits: bucket (\d+)\.\.(\d+) \((calibrated|default)\), fork (\d+)\.\.(\d+) \((calibrated|default)\))");
  std::smatch match;
  assert(std::regex_search(out, match, pattern));
  return match.str(0);
}
// Plain `servo <name> <deg>` that finishes its ramp, then releases the signal: the estimate is
// exactly `deg`, the servo is idle and has a position.
void moveTo(const char* name, int degrees) {
  clockMs += 1100;
  command((std::string("servo ") + name + " " + std::to_string(degrees)).c_str());
  clockMs += 600; serviceSafety();
  command((std::string("servo ") + name + " off").c_str());
  stopped();
}
unsigned occurrences(const std::string& text, const char* fragment) {
  unsigned count = 0;
  for (auto at = text.find(fragment); at != std::string::npos; at = text.find(fragment, at + 1)) ++count;
  return count;
}

void servoCalTests() {
  // Defaults, the status line and `servocal` without arguments (changes and stores nothing).
  reset();
  assert(limitsLine() == "servo limits: bucket 0..180 (default), fork 0..90 (default)");
  command("motor left forward"); // Even with a DC motor running, the read-only form works.
  std::string out = cal("servocal");
  assert(has(out, "  servo limits: bucket 0..180 (default), fork 0..90 (default)\n") && occurrences(out, "CAL ") == 0);
  assert(Preferences::store.empty() && Preferences::puts == 0 && Preferences::removes == 0);
  command("stop all");

  // min/max take the estimate and pull it inward by 2 degrees; the estimate is clamped.
  reset(); moveTo("bucket", 100);
  out = cal("servocal bucket min");
  assert(out == "CAL bucket min=102\n"); // Exactly one line.
  assert(bucketServo.minAngle() == 102 && bucketServo.maxAngle() == 180 && bucketServo.isCalibrated());
  assert(estimateMdeg("bucket") == 102000 && !pinAttached[20]); stopped();
  assert(limitsLine() == "servo limits: bucket 102..180 (calibrated), fork 0..90 (default)");
  assert(Preferences::store.size() == 2 && Preferences::store["bucketMin"] == 102 && Preferences::store["bucketMax"] == 180);
  out = cal("servocal bucket max"); // Estimate 102 would make max 100 < min: crossing.
  assert(has(out, "Command rejected") && !has(out, "CAL ") && bucketServo.maxAngle() == 180);
  reset(); moveTo("bucket", 100);
  assert(cal("servocal bucket max") == "CAL bucket max=98\n" && bucketServo.maxAngle() == 98 && bucketServo.minAngle() == 0);
  assert(estimateMdeg("bucket") == 98000);
  // Rounding of the fractional estimate to the nearest degree (jog: 90.6 -> 91, 89.4 -> 89).
  reset(); jogFor("servojog 1 0", 1000); command("servojog 0 0");
  assert(cal("servocal bucket min") == "CAL bucket min=93\n");
  reset(); jogFor("servojog 1 0", 1000); command("servojog 0 0");
  assert(cal("servocal bucket max") == "CAL bucket max=89\n");
  reset(); jogFor("servojog -1 0", 1000); command("servojog 0 0");
  assert(cal("servocal bucket min") == "CAL bucket min=91\n");
  // Fork: absolute ceiling stays 90 and the span rule applies.
  reset(); moveTo("fork", 90);
  assert(cal("servocal fork max") == "CAL fork max=88\n" && forkServo.maxAngle() == 88);
  assert(limitsLine() == "servo limits: bucket 0..180 (default), fork 0..88 (calibrated)");
  assert(Preferences::store["forkMax"] == 88 && Preferences::store["forkMin"] == 0);

  // Rejections change neither the limits nor the flash.
  reset();
  out = cal("servocal bucket min"); // No estimate yet.
  assert(has(out, "position unknown; move the servo first") && !bucketServo.isCalibrated());
  assert(has(cal("servocal fork max"), "position unknown") && !forkServo.isCalibrated());
  moveTo("fork", 89); // min would be 91, above the absolute maximum 90.
  out = cal("servocal fork min");
  assert(has(out, "Command rejected") && !has(out, "CAL ") && !forkServo.isCalibrated());
  moveTo("bucket", 1); // max would be -1, below the absolute minimum 0.
  out = cal("servocal bucket max");
  assert(has(out, "Command rejected") && !has(out, "CAL ") && !bucketServo.isCalibrated());
  assert(Preferences::store.empty() && Preferences::puts == 0);
  // Minimum span of 10 degrees against the other limit (boundary: 10 accepted, 9 rejected).
  reset(); moveTo("bucket", 15);
  assert(cal("servocal bucket max") == "CAL bucket max=13\n");
  moveTo("bucket", 2);
  out = cal("servocal bucket min"); // 4..13 = 9
  assert(has(out, "Command rejected") && bucketServo.minAngle() == 0 && bucketServo.maxAngle() == 13);
  moveTo("bucket", 1);
  assert(cal("servocal bucket min") == "CAL bucket min=3\n"); // 3..13 = 10
  assert(bucketServo.minAngle() == 3 && bucketServo.maxAngle() == 13);
  moveTo("bucket", 11);
  out = cal("servocal bucket min"); // 13..13: crossing/degenerate
  assert(has(out, "Command rejected") && bucketServo.minAngle() == 3);
  // Malformed arguments.
  for (auto bad : {"servocal bucket", "servocal arm min", "servocal bucket mid", "servocal bucket min extra",
                   "servocal min bucket", "servocal bucket 5", "servocal bucket MIN2"}) {
    reset(); moveTo("bucket", 90);
    out = cal(bad);
    assert(has(out, "Command rejected: use: servocal") && !has(out, "CAL ") && !bucketServo.isCalibrated());
  }

  // reset restores the compile-time defaults and removes the stored values.
  reset(); moveTo("bucket", 100); moveTo("fork", 50);
  command("servocal bucket min"); command("servocal fork max");
  assert(Preferences::store.size() == 4 && bucketServo.isCalibrated() && forkServo.isCalibrated());
  assert(cal("servocal bucket reset") == "CAL bucket reset\n");
  assert(bucketServo.minAngle() == 0 && bucketServo.maxAngle() == 180 && forkServo.maxAngle() == 48);
  assert(Preferences::store.size() == 2 && Preferences::store.count("bucketMin") == 0 && Preferences::store.count("forkMax") == 1);
  assert(estimateMdeg("bucket") == 102000); // The estimate stays; only the limits widen.
  assert(cal("servocal fork reset") == "CAL fork reset\n" && Preferences::store.empty());
  assert(limitsLine() == "servo limits: bucket 0..180 (default), fork 0..90 (default)");
  assert(cal("servocal bucket reset") == "CAL bucket reset\n"); // Idempotent, no position needed.

  // Plain `servo <angle>` and servojog use the active limits.
  reset(); moveTo("bucket", 100); command("servocal bucket min"); // 102..180
  clockMs += 1100; attachCalls = 0;
  out = cal("servo bucket 101"); // Between the old (0) and the new (102) limit.
  assert(has(out, "calibrated limits") && attachCalls == 0); stopped();
  command("servo bucket 102"); assert(bucketServo.isActive() && attachCalls == 1); command("servo bucket off");
  reset(); moveTo("bucket", 100); command("servocal bucket max"); // 0..98
  clockMs += 1100; assert(has(cal("servo bucket 99"), "calibrated limits")); stopped();
  command("servo bucket 98"); assert(bucketServo.isActive()); command("servo bucket off");
  reset(); moveTo("bucket", 100); command("servocal bucket min"); // jog can not go below 102
  clockMs += 100; jogFor("servojog -100 0", 1000);
  assert(estimateMdeg("bucket") == 102000 && pinDuty[20] == dutyFor(102000));
  jogFor("servojog 100 0", 100); assert(estimateMdeg("bucket") == 108000);
  reset(); moveTo("fork", 90); command("servocal fork max"); // 0..88
  jogFor("servojog 0 100", 1000); assert(estimateMdeg("fork") == 88000 && pinDuty[21] == dutyFor(88000));
  // First jog engagement clamps the default start estimates into the active limits.
  reset(); assert(bucketServo.setLimits(100, 170) && forkServo.setLimits(10, 30));
  command("servojog 10 10");
  assert(estimateMdeg("bucket") == 100000 && estimateMdeg("fork") == 30000);
  assert(pinDuty[20] == dutyFor(100000) && pinDuty[21] == dutyFor(30000)); command("stop all");
  reset(); assert(bucketServo.setLimits(0, 80)); command("servojog 10 0");
  assert(estimateMdeg("bucket") == 80000);

  // Allowed while the servo is jog-engaged: the estimate is clamped and rewritten at once.
  reset(); command("servojog 10 0"); // Engaged, estimate 90 (start).
  out = cal("servocal bucket min");
  assert(out == "CAL bucket min=92\n" && bucketServo.isJogging() && pinDuty[20] == dutyFor(92000));
  assert(estimateMdeg("bucket") == 92000);
  reset(); command("servojog 10 0");
  out = cal("servocal bucket max");
  assert(out == "CAL bucket max=88\n" && bucketServo.isJogging() && pinDuty[20] == dutyFor(88000));
  out = cal("servocal bucket reset");
  assert(out == "CAL bucket reset\n" && bucketServo.isJogging() && !bucketServo.isCalibrated());
  command("stop all");
  // The jog hold time keeps running: calibrating does not extend it.
  reset(); command("servojog 10 0"); clockMs = 300; command("servocal bucket min"); clockMs = 499; serviceSafety();
  assert(bucketServo.isJogging()); clockMs = 500; serviceSafety(); stopped();
  // BLE-originated calibration is accepted like a USB one.
  reset(); command("servojog 10 0", ConsoleSource::Ble);
  command("servocal bucket min", ConsoleSource::Ble); assert(bucketServo.minAngle() == 92);

  // Guards: DC motor, plain servo command, OTA, fault, LEDC latch, monitor transition.
  reset(); moveTo("bucket", 100); command("servocal bucket min");
  command("motor left forward"); assert(leftMotor.isActive());
  out = cal("servocal bucket max");
  assert(has(out, "release active DC motor") && bucketServo.maxAngle() == 180);
  out = cal("servocal bucket reset");
  assert(has(out, "release active DC motor") && bucketServo.minAngle() == 102 && Preferences::store.size() == 2);
  command("stop all");
  reset(); command("servo bucket 100"); assert(bucketServo.isActive() && !bucketServo.isJogging());
  out = cal("servocal bucket min");
  assert(has(out, "servo busy with a servo command") && !bucketServo.isCalibrated());
  command("servo bucket off"); assert(cal("servocal bucket min") == "CAL bucket min=102\n");
  reset(); moveTo("bucket", 100); otaInProgress = true;
  out = cal("servocal bucket min"); assert(has(out, "disabled during OTA") && !bucketServo.isCalibrated());
  otaInProgress = false;
  faultPinValue = LOW; out = cal("servocal bucket min");
  assert(has(out, "DRV8833 fault") && !bucketServo.isCalibrated()); faultPinValue = HIGH; faultObservedThisLoop = false;
  serviceSafety();
  ledcFailureLatched = true; out = cal("servocal bucket min");
  assert(has(out, "LEDC failure latched") && !bucketServo.isCalibrated()); ledcFailureLatched = false;
  assert(Preferences::store.empty());

  // Persistence across a reboot (stubbed flash); invalid stored values fall back to the defaults.
  reset(); moveTo("bucket", 100); moveTo("fork", 50);
  command("servocal bucket min"); command("servocal fork max");
  assert(Preferences::store["bucketMin"] == 102 && Preferences::store["bucketMax"] == 180);
  assert(Preferences::store["forkMin"] == 0 && Preferences::store["forkMax"] == 48);
  rebootServos(); assert(!bucketServo.isCalibrated() && !forkServo.hasPosition());
  loadServoLimits();
  assert(bucketServo.minAngle() == 102 && bucketServo.maxAngle() == 180 && forkServo.minAngle() == 0 && forkServo.maxAngle() == 48);
  assert(limitsLine() == "servo limits: bucket 102..180 (calibrated), fork 0..48 (calibrated)");
  assert(Preferences::puts == 4); // Loading never writes flash.
  command("servojog 10 10"); // Start estimates are clamped into the loaded limits.
  assert(estimateMdeg("bucket") == 102000 && estimateMdeg("fork") == 45000); command("stop all");
  struct Stored { uint8_t bucketMin, bucketMax, forkMin, forkMax; };
  for (const Stored bad : {Stored{100, 105, 0, 90},    // bucket span 5
                           Stored{150, 100, 0, 90},    // bucket min > max
                           Stored{10, 181, 0, 90},     // bucket max above the absolute ceiling
                           Stored{0, 180, 0, 91},      // fork max above the absolute ceiling
                           Stored{0, 180, 50, 50},     // fork min == max
                           Stored{255, 255, 255, 255}}) {
    reset();
    Preferences::store = {{"bucketMin", bad.bucketMin}, {"bucketMax", bad.bucketMax},
                          {"forkMin", bad.forkMin}, {"forkMax", bad.forkMax}};
    loadServoLimits();
    assert(!bucketServo.isCalibrated() && !forkServo.isCalibrated());
  }
  reset(); Preferences::store = {{"bucketMin", 20}, {"bucketMax", 160}, {"forkMin", 5}}; // fork incomplete
  loadServoLimits();
  assert(bucketServo.minAngle() == 20 && bucketServo.maxAngle() == 160 && !forkServo.isCalibrated());
  reset(); Preferences::store = {{"bucketMin", 20}, {"bucketMax", 160}};
  Preferences::failBegin = true; loadServoLimits(); assert(!bucketServo.isCalibrated()); // Flash unavailable.
  // A flash failure still applies the limit for this session and says so.
  reset(); moveTo("bucket", 100); Preferences::failPut = true;
  assert(cal("servocal bucket min") == "CAL bucket min=102 (not saved)\n" && bucketServo.minAngle() == 102);
  Preferences::failPut = false; Preferences::failBegin = true;
  assert(cal("servocal bucket reset") == "CAL bucket reset (not saved)\n" && !bucketServo.isCalibrated());
  // Flash is written only by an accepted min/max/reset.
  reset(); moveTo("bucket", 100);
  command("servocal bucket mid"); command("servocal"); command("servocal fork min"); command("servocal bucket min x");
  command("status"); command("servojog 10 0");
  assert(Preferences::puts == 0 && Preferences::removes == 0);
  command("stop all");

  // Help documents the command.
  reset(); command("help");
  out = drainOutput();
  assert(has(out, "servocal bucket|fork min|max|reset") && has(out, "fork 0..90 deg"));
}

#ifdef MINI_SKIDI_BLE_CONSOLE
void bleJogTests() {
  reset(); Preferences::store = {{"bucketMin", 10}, {"bucketMax", 170}};
  setup(); assert(bucketServo.minAngle() == 10 && bucketServo.maxAngle() == 170 && !forkServo.isCalibrated()); // Boot loads the limits.
  reset(); setup(); loop();
  bleCommand("servojog 50 50");
  assert(bucketServo.isJogging() && forkServo.isJogging() && bleMotionActive);
  ble_console::testInbox.endSession(); ble_console::testInbox.beginSession();
  loop(); stopped(); assert(!bleMotionActive); // Link loss releases the jog at once.
  bleCommand("servojog 50 0"); assert(bucketServo.isJogging());
  ble_console::testInbox.requestStop(); loop(); stopped();
  bleCommand("servojog 50 0"); assert(bucketServo.isJogging());
  bleCommand("servocal bucket min"); assert(bucketServo.isJogging() && bucketServo.minAngle() >= 92);
  bleCommand("servocal bucket reset"); assert(!bucketServo.isCalibrated() && Preferences::store.empty());
  // A monitor request stops the jog at once, so the transition does not wait for the hold time.
  bleCommand("monitor on"); assert(monitorRequested && monitorActive && !anyServoActive()); stopped();
}
#endif

int main() {
#ifdef MINI_SKIDI_BLE_CONSOLE
  monitorModeTests();
  std::cout << "PASS: BLE monitor mode, WiFi/UDP/TCP lifecycle, radio-off retry and OTA interlock\n";
  bleJogTests();
  std::cout << "PASS: BLE servojog link-loss, stop and monitor-transition release\n";
#else
  diagnosticTests();
  motorDriverTests();
  levelProbeTests();
  for (auto ending : {"\r", "\n", "\r\n"}) {
    reset();
    input(std::string("MoToR left forward 20") + ending);
    assert(leftMotor.isActive() && attachCalls == 1);
    clockMs = 25; serviceSafety(); assert(pinDuty[5] == 25);
    clockMs = 50; serviceSafety(); assert(pinDuty[5] == 51);
    clockMs = 499; serviceSafety(); assert(leftMotor.isActive());
    clockMs = 500; serviceSafety(); stopped();
    assert(Serial.output.empty()); // No blocking output while the pulse is powered.
    for (int i = 0; i < 40; ++i) Console.flush();
    assert(Serial.output.find("timeout=500 ms") != std::string::npos);
    assert(electricalEvents.back() == "log");
  }
  reset(); input("motor left forwardx\b\r"); assert(leftMotor.isActive());
  reset(); input("motor arm upx\x7f 20 100\n");
  clockMs = 50; serviceSafety(); assert(pinDuty[4] == 51);
  clockMs = 100; serviceSafety(); stopped();

  for (const std::string& bad : {std::string("motor left forward\0evil\n", 24),
                                std::string("motor left forward\xff\n"),
                                std::string(110, 'x') + "\n"}) {
    reset(); input(bad); stopped(); assert(attachCalls == 0);
    command("motor right forward");
    input(bad); stopped();
    for (int i = 0; i < 40; ++i) Console.flush(); assert(Serial.output.find("rejected") != std::string::npos);
  }
  for (auto bad : {"motor left forward 20 0", "motor left forward 20 1001",
                   "motor left forward 101 100", "motor arm up 101 100",
                   "motor arm up 20 3001", "motor arm up 20", "motor left forward 20 -1",
                   "motor left forward 20 100 extra", "motor left forward 99999999999999999999999"}) {
    reset(); command(bad); stopped(); assert(attachCalls == 0);
  }
  reset(); Serial.feed(std::string(1000, 'x')); serviceSerial();
  assert(Serial.position == 32); // Flood work bound.
  reset(); command("motor left forward 25 1000");
  for (clockMs = 50; clockMs < 1000; clockMs += 50) {
    serviceSafety();
    command("motor left reverse 25 1000");
    command("motor left forward 25 1000");
    assert(attachCalls == 1 && leftMotor.isActive());
  }
  serviceSafety(); stopped();
  command("motor left forward"); stopped();
  clockMs = 1999; command("motor left forward"); stopped();
  clockMs = 2000; command("motor left forward"); assert(leftMotor.isActive());
  command("stop left"); command("motor left reverse"); stopped();
  clockMs = 3000; command("motor left reverse 20");
  clockMs = 3050; serviceSafety(); assert(pinDuty[5] == 0 && pinDuty[6] == 51);

  reset(); clockMs = UINT32_MAX - 49; command("motor arm up 20 100");
  clockMs = 0; serviceSafety(); assert(armMotor.isActive() && pinDuty[4] == 51);
  clockMs = 50; serviceSafety(); stopped(); // millis wraparound.

  reset(); command("motor left forward"); command("motor right forward");
  command("motor arm up"); faultPinValue = LOW;
  input("motor left reverse\n"); stopped();
  assert(attachCalls == 3);
  reset(); command("motor left forward"); onFaultFalling();
  Serial.feed("motor right forward\n"); loop(); stopped();
  assert(attachCalls == 1); // A short fault edge also wins over pending motor input.

  for (int failure = 0; failure < 3; ++failure) {
    reset();
    if (failure == 0) failAttach = true;
    if (failure == 1) failWrite = true;
    command("motor left forward");
    if (failure == 2) {
      clockMs = 50; serviceSafety();
      failWrite = true; clockMs = 500; serviceSafety();
    }
    assert(ledcFailureLatched); stopped();
    unsigned prior = attachCalls;
    failAttach = failWrite = false;
    command("motor right forward"); assert(attachCalls == prior); stopped();
  }
  reset(); command("motor left forward"); clockMs = 50; serviceSafety();
  failDetach = true; command("stop all");
  assert(ledcFailureLatched && pinAttached[5]);
  for (int i = 0; i < 40; ++i) Console.flush();
  assert(Serial.output.find("STOP all acknowledged") == std::string::npos);
  assert(Serial.output.find("FAILED") != std::string::npos);
  failWrite = true;
  const auto otaBefore = ArduinoOTA.handles;
  const auto wifiBefore = WiFi.begins;
  wirelessReady = true;
  loop();
  assert(!allOutputsReleased());
  assert(ArduinoOTA.handles == otaBefore && WiFi.begins == wifiBefore);
  failWrite = false;
  auto beforeRetry = detachCalls;
  serviceSafety(); assert(detachCalls > beforeRetry);
  failDetach = false; serviceSafety(); assert(!pinAttached[5]);
  command("motor right forward"); stopped();

  reset(); command("motor left forward 20"); clockMs = 50; serviceSafety();
  assert(pinDuty[5] == 51);
  failWrite = failDetach = true; command("stop all");
  assert(pinDuty[5] == 51 && !allOutputsReleased() && ledcFailureLatched);
  wirelessReady = true;
  loop(); assert(ArduinoOTA.handles == 0 && WiFi.begins == 0);
  unsigned startsBefore = attachCalls;
  command("motor right forward"); assert(attachCalls == startsBefore);
  failWrite = failDetach = false; serviceSafety(); stopped();
  assert(allOutputsReleased());

  reset(); setup(); stopped();
  assert(clockMs == 0 && WiFi.begins == 1 && !wirelessReady);
  assert(WiFi.powerSets == 1 && WiFi.txPower == 34);
  input("motor left forward\r"); assert(leftMotor.isActive());
  WiFi.state = WL_CONNECTED; clockMs = 50; loop();
  assert(ArduinoOTA.handles == 0 && !wirelessReady);
  clockMs = 500; loop(); stopped(); assert(wirelessReady && ArduinoOTA.handles == 1);
  ArduinoOTA.start(); assert(otaInProgress); command("motor right forward"); stopped();
  ArduinoOTA.error(1); assert(!otaInProgress); stopped();
  reset(); setup();
  assert(!WiFi.autoReconnect && !WiFi.persist && WiFi.modeValue == WIFI_STA);
  assert(WiFi.configuredSSID == smoke::WIFI_STA_SSID && WiFi.configuredPassword == smoke::WIFI_STA_PASSWORD);
  clockMs = smoke::WIFI_RETRY_INTERVAL_MS - 1; loop(); assert(WiFi.begins == 1);
  for (unsigned attempt = 1; attempt <= 4; ++attempt) {
    clockMs = attempt * smoke::WIFI_RETRY_INTERVAL_MS;
    loop(); assert(!wirelessReady && WiFi.begins == attempt + 1); stopped();
    assert(WiFi.powerSets == WiFi.begins && WiFi.txPower == smoke::WIFI_TX_POWER_QUARTER_DBM);
  }
  input("motor left forward\r"); assert(leftMotor.isActive());
  const auto retriesBefore = WiFi.begins;
  clockMs += smoke::WIFI_RETRY_INTERVAL_MS;
  serviceWireless(); assert(WiFi.begins == retriesBefore); // Even overdue, no radio work powered.
  serviceSafety(); stopped();
  WiFi.state = WL_CONNECTED; loop(); assert(wirelessReady);
  assert(telnetServer.begins == 1 && ArduinoOTA.begins == 1);
  telnetConnected = true; telnetClient.online = true;
  command("motor right forward");
  telnetInput.length = 5; // Stale partial TCP input must be discarded.
  Serial.feed("motor arm up\n");
  const auto startsBeforeLoss = attachCalls;
  WiFi.state = 0;
  WiFi.event(ARDUINO_EVENT_WIFI_STA_DISCONNECTED, {{36}});
  loop(); assert(!wirelessReady && !telnetConnected && !telnetClient.online);
  stopped(); assert(attachCalls == startsBeforeLoss && telnetInput.length == 0);
  assert(telnetServer.ends == 1 && ArduinoOTA.ends == 1);
  const auto disconnectedAt = wifiStartedAtMs;
  clockMs = disconnectedAt + smoke::WIFI_RETRY_INTERVAL_MS - 1;
  loop(); assert(WiFi.begins == retriesBefore);
  clockMs = disconnectedAt + smoke::WIFI_RETRY_INTERVAL_MS;
  loop(); assert(WiFi.begins == retriesBefore + 1);
  WiFi.state = WL_CONNECTED; loop();
  assert(wirelessReady && telnetServer.begins == 2 && ArduinoOTA.begins == 2); stopped();
  for (int i = 0; i < 40; ++i) Console.flush();
  assert(Serial.output.find("36 (STA_LEAVING)") != std::string::npos);
  assert(Serial.output.find(smoke::WIFI_STA_PASSWORD) == std::string::npos);

  reset(); WiFi.state = WL_CONNECTED; wirelessReady = true; telnetConnected = true; telnetClient.online = true;
  telnetClient.feed("motor right forward\r\n"); serviceTelnet();
  assert(rightMotor.isActive());
  clockMs = 50; serviceSafety(); telnetClient.online = false; serviceTelnet(); stopped();

  reset(); command("motor left forward");
  for (int i = 0; i < 100; ++i) command("help");
  assert(Serial.output.empty());
  clockMs = 500; loop(); stopped();
  for (int i = 0; i < 40; ++i) Console.flush();
  assert(Serial.output.size() < 4200);
  assert(Serial.output.find("output truncated") != std::string::npos);
  for (int absentSpace : {0, -1}) {
    reset(); serialSpace = absentSpace; telnetClient.online = true;
    tcpWriteLimit = 7; // Partial TCP writes must retain the remaining bytes.
    for (int i = 0; i < 200; ++i) {
      Console.println("remote-console-still-responsive");
      for (int j = 0; j < 8; ++j) Console.flush();
    }
    assert(tcpOutput.size() == 200 * std::strlen("remote-console-still-responsive\n"));
    Console.println("last-response");
    for (int j = 0; j < 8; ++j) Console.flush();
    assert(tcpOutput.find("last-response\n") != std::string::npos);
  }
  reset(); telnetClient.online = true; tcpWriteLimit = -1;
  for (int i = 0; i < 200; ++i) {
    Console.println("serial-console-still-responsive"); Console.flush();
  }
  assert(Serial.output.size() > 4096);
  Console.println("last-response"); Console.flush();
  assert(Serial.output.find("last-response\n") != std::string::npos);
  reset(); setup(); stopped(); assert(attachCalls == 0 && allOutputsReleased());
  for (auto bad : {"servo", "servo bucket", "servo bucket -1", "servo bucket 181",
                   "servo fork -1", "servo fork 181", "servo bucket 90 extra", "servo arm 90",
                   "servo fork 90.5", "servo bucket stop"}) {
    command(bad); stopped(); assert(attachCalls == 0);
  }
  input("SeRvO bucket 90\r\n");
  assert(bucketServo.isActive() && pinDuty[20] == 1229 && !allOutputsReleased());
  assert(pinFrequency[20] == 50 && pinResolution[20] == 14);
  command("motor left forward"); command("servo fork 90"); command("servo bucket 120");
  assert(attachCalls == 1 && !anyMotorActive() && !forkServo.isActive());
  clockMs = 999; serviceSafety(); assert(bucketServo.isActive());
  clockMs = 1000; serviceSafety(); stopped(); assert(allOutputsReleased());
  clockMs = 1999; command("servo bucket 120"); stopped();
  clockMs = 2000; command("servo bucket 120"); assert(pinDuty[20] == 1229);
  clockMs = 2250; serviceSafety(); assert(pinDuty[20] == 1297); // 105deg / 1583us.
  clockMs = 2500; serviceSafety(); assert(pinDuty[20] == 1365); // 120deg / 1666us.
  command("stop all"); stopped();
  command("servo fork 60"); assert(pinDuty[21] == 1092); // First target directly:1333us.
  otaInProgress = true; command("servo fork off"); stopped(); // Release is always available.
  command("servo bucket 90"); stopped(); otaInProgress = false;
  command("motor left forward"); assert(leftMotor.isActive());
  assert(pinFrequency[5] == 20000 && pinResolution[5] == 8);
  const auto beforeServoBusy = attachCalls; command("servo fork 90");
  assert(attachCalls == beforeServoBusy && !anyServoActive()); command("stop all"); stopped();

  reset(); clockMs = UINT32_MAX - 499; command("servo fork 90");
  clockMs = 0; serviceSafety(); assert(forkServo.isActive());
  clockMs = 500; serviceSafety(); stopped();
  reset(); command("servo bucket 90"); faultPinValue = LOW;
  input("servo fork 90\n"); stopped(); assert(attachCalls == 1);
  reset(); setup(); WiFi.state = WL_CONNECTED; serviceWireless();
  command("servo bucket 90"); ArduinoOTA.start(); stopped();
  command("servo fork 90"); stopped(); ArduinoOTA.error(1); stopped();
  reset(); WiFi.state = WL_CONNECTED; wirelessReady = telnetConnected = telnetClient.online = true;
  telnetClient.feed("servo fork 90\r"); serviceTelnet(); assert(forkServo.isActive());
  telnetClient.online = false; serviceTelnet(); stopped();
  reset(); WiFi.state = WL_CONNECTED; wirelessReady = true;
  command("servo bucket 90"); WiFi.state = 0;
  Serial.feed("servo fork 90\n"); loop(); stopped(); assert(attachCalls == 1);

  for (int failure = 0; failure < 3; ++failure) {
    reset();
    if (failure == 0) failAttach = true;
    if (failure == 1) failWrite = true;
    command("servo bucket 90");
    if (failure == 2) {
      clockMs = 1000; serviceSafety(); clockMs = 2000; command("servo bucket 120");
      failWrite = true; clockMs = 2250; serviceSafety();
    }
    assert(ledcFailureLatched); stopped();
    failWrite = failAttach = false;
    const auto beforeFailedStart = attachCalls;
    command("servo fork 90"); command("motor left forward");
    assert(attachCalls == beforeFailedStart); stopped();
  }
  reset(); command("servo fork 90"); failWrite = failDetach = true;
  command("servo fork off"); assert(pinDuty[21] == 1229 && !allOutputsReleased());
  assert(ledcFailureLatched);
  wirelessReady = true; loop(); assert(ArduinoOTA.handles == 0);
  for (int i = 0; i < 40; ++i) Console.flush();
  assert(Serial.output.find("signal off acknowledged") == std::string::npos);
  assert(Serial.output.find("FAILED") != std::string::npos);
  failWrite = failDetach = false; serviceSafety(); stopped(); assert(allOutputsReleased());

  for (const std::string& name : {std::string("left"), std::string("right"), std::string("arm")}) {
    const bool arm = name == "arm";
    const int pin = arm ? smoke::PIN_ARM_IN1 : (name == "left" ? smoke::PIN_LEFT_IN1 : smoke::PIN_RIGHT_IN1);
    const std::string base = "motor " + name + (arm ? " up" : " forward");
    for (bool explicitDuty : {false, true}) {
      reset();
      const uint32_t duration = explicitDuty ? (arm ? 3000 : 1000) : (arm ? 1000 : 500);
      command((base + (explicitDuty ? " 100 " + std::to_string(duration) : "")).c_str());
      assert(anyMotorActive());
      clockMs = 25; serviceSafety(); assert(pinDuty[pin] == 127);
      clockMs = 50; serviceSafety(); assert(pinDuty[pin] == 255);
      clockMs = duration - 1; serviceSafety(); assert(anyMotorActive() && pinDuty[pin] == 255);
      clockMs = duration; serviceSafety(); stopped(); assert(allOutputsReleased());
    }
    for (auto invalidDuty : {" 101 100", " 0 100"}) {
      reset(); command((base + invalidDuty).c_str()); stopped(); assert(attachCalls == 0);
    }
  }
  for (const std::string& name : {std::string("bucket"), std::string("fork")}) {
    const int pin = name == "bucket" ? smoke::PIN_BUCKET_SERVO : smoke::PIN_FORK_SERVO;
    const int maxAngle = name == "bucket" ? smoke::BUCKET_MAX_ANGLE : smoke::FORK_MAX_ANGLE;
    for (int angle : {0, maxAngle}) {
      reset(); command(("servo " + name + " " + std::to_string(angle)).c_str());
      assert(anyServoActive() && pinDuty[pin] == (angle == 0 ? 819 : (maxAngle == 180 ? 1638 : 1229)));
      clockMs = 999; serviceSafety(); assert(anyServoActive());
      clockMs = 1000; serviceSafety(); stopped(); assert(allOutputsReleased());
    }
    for (auto angle : {"-1", "181", name == "fork" ? "91" : "182", name == "fork" ? "120" : "999"}) {
      reset(); command(("servo " + name + " " + angle).c_str()); stopped(); assert(attachCalls == 0);
    }
  }

  for (bool mismatch : {false, true}) {
    reset();
    WiFi.failPowerSet = !mismatch;
    WiFi.mismatchPowerReadback = mismatch;
    setup();
    for (int i = 0; i < 40; ++i) Console.flush();
    assert(Serial.output.find("ERROR WiFi TX power") != std::string::npos);
    assert(Serial.output.find("TX=failed/78") != std::string::npos);
    stopped();
  }
  // BLE shares the parser but keeps powered pulses independent of the link timeout.
  for (const char* frame : {"motor left forward 20 501", "motor arm up 20 1000", "level right forward 500"}) {
    reset(); command(frame, ConsoleSource::Ble); stopped(); assert(attachCalls == 0);
  }
  for (const char* frame : {"motor left forward 20 500", "motor arm up", "servo bucket 90", "servojog 50 0"}) {
    reset(); command(frame, ConsoleSource::Ble);
    assert(!allOutputsReleased() && bleMotionActive);
    clockMs = 499; serviceSafety(); assert(!allOutputsReleased());
    clockMs = 500; serviceSafety(); stopped(); assert(allOutputsReleased() && !bleMotionActive);
  }

  // This is the real BLE host-to-loop inbox, driven without a radio or RTOS.
  ble_console::Inbox inbox;
  ble_console::Command received{};
  const ble_console::Command movement{"motor left forward", 0};
  inbox.beginSession();
  assert(inbox.enqueue(movement, 0));
  assert(!inbox.enqueue(movement, 1));
  assert(!inbox.take(received, 2, false));
  assert(!inbox.take(received, 3, true));

  assert(inbox.enqueue(movement, UINT32_MAX - 100));
  assert(inbox.take(received, 99, true));
  assert(inbox.canRun(received.session));
  assert(inbox.enqueue(movement, 100));
  inbox.requestStop();
  assert(!inbox.canRun(received.session) && !inbox.enqueue(movement, 101));
  assert(inbox.takeStop() == ble_console::Stop::Requested);
  assert(!inbox.canRun(received.session) && !inbox.take(received, 102, true));

  assert(inbox.enqueue(movement, 103));
  inbox.endSession();
  inbox.beginSession();
  assert(inbox.takeStop() == ble_console::Stop::LinkLost);
  assert(!inbox.canRun(received.session) && !inbox.take(received, 104, true));
  assert(inbox.enqueue(movement, 105));
  assert(!inbox.take(received, 306, true));
  assert(inbox.enqueue(movement, 307));
  assert(inbox.take(received, 308, true) && inbox.canRun(received.session));

  // Unauthenticated-link watchdog: strict 45 s boundary, wrap-safe, per connection.
  ble_console::AuthWatchdog watchdog;
  constexpr uint32_t limit = ble_console::AuthWatchdog::UnauthenticatedTimeoutMs;
  static_assert(limit == 45000 && limit > 30000, "must outlast the webapp authenticate window");
  assert(!watchdog.expired(UINT32_MAX, false));  // never connected
  watchdog.connect(1000);
  assert(!watchdog.expired(1000, false) && !watchdog.expired(1000 + limit, false));
  assert(watchdog.expired(1000 + limit + 1, false));
  assert(!watchdog.expired(1000 + limit + 1, true) && !watchdog.expired(1000 + 10 * limit, true));
  assert(!watchdog.expired(999, false));  // `now` sampled just before connect()
  watchdog.disconnect();
  assert(!watchdog.expired(1000 + 10 * limit, false));
  watchdog.connect(1000 + 10 * limit);  // the timer restarts for the next link
  assert(!watchdog.expired(1000 + 10 * limit + limit, false));
  assert(watchdog.expired(1000 + 10 * limit + limit + 1, false));
  watchdog.connect(UINT32_MAX - 100);  // millis() wrap
  assert(!watchdog.expired(limit - 101, false) && watchdog.expired(limit - 100, false));
  servoJogTests();
  servoCalTests();
  std::cout << "PASS: real firmware parser, ramp/deadlines, servojog rate/hold/limits, servocal calibration and persistence, cooldown, fault/LEDC failures, WiFi/OTA/TCP, BLE inbox/pulse limits and unauthenticated-link watchdog\n";
#endif
}
