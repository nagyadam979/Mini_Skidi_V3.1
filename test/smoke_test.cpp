#include "platform_stubs.hpp"
// AP tests use fixed non-secret credentials and also run without local secrets.hpp.
#if __has_include("secrets.hpp")
#include "secrets.hpp"
#endif
#undef MINI_SKIDI_SERVICE_AP_PASSWORD
#define MINI_SKIDI_SERVICE_AP_PASSWORD "host-test-service"
#include "../src/main.cpp"
#include <iostream>
#include <regex>

constexpr uint8_t kBucketPin = smoke::PIN_BUCKET_SERVO;
constexpr uint8_t kForkPin = smoke::PIN_FORK_SERVO;

#ifdef MINI_SKIDI_BLE_CONSOLE
namespace ble_console {

Inbox testInbox;
bool testEnabled;
bool testAuthenticated = true;
uint16_t testInterval = 24, testSupervision = 600;
int testDisconnectReason = -1;

bool begin() { testEnabled = true; testInbox.beginSession(); return true; }
uint32_t passkey() { return 123456; }
Status status() {
  return {testEnabled, testEnabled, testEnabled && testAuthenticated, testInterval, testSupervision,
          {-1, -1, 0, -1, 0, testDisconnectReason}};
}
InboxCounters inboxCounters() { return testInbox.counters(); }
Stop takeStop() { return testInbox.takeStop(); }
bool takeCommand(Command& command) { return testInbox.take(command, millis(), testEnabled && testAuthenticated); }
bool commandAllowed(uint32_t session) { return testEnabled && testAuthenticated && testInbox.canRun(session); }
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
  Preferences::blobs.clear();
  Preferences::failBegin = Preferences::failPut = Preferences::failBlobPut = false;
  Preferences::puts = Preferences::removes = Preferences::blobPuts = Preferences::blobRemoves = Preferences::blobBegins = Preferences::resetPuts = 0;
  eventLog = EventLog();
  stopCause = evlog::Other; guardReason = evlog::Fault;
  Console = MirroredConsole();
  ledcFailureLatched = faultInterruptSeen = faultObservedThisLoop = otaInProgress = wirelessReady = false;
  telnetConnected = bleMotionActive = driveJogActive = false;
  wifiEventsRegistered = false;
  hotspotRequested = hotspotActive = hotspotStarted = false;
  hotspotStopAttemptedAtMs = 0;
#ifdef MINI_SKIDI_BLE_CONSOLE
  ble_console::testInbox = {};
  ble_console::testEnabled = false;
  ble_console::testAuthenticated = true;
  ble_console::testInterval = 24; ble_console::testSupervision = 600; ble_console::testDisconnectReason = -1;
#endif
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
  for (auto pin : {3, 4, 5, 6, 7, 10, int(kBucketPin), int(kForkPin)}) assert(pinDuty[pin] == 0);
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
    assert(packet.text.find(smoke::SERVICE_AP_PASSWORD) == std::string::npos);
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

  reset(); setup(); command("hotspot on"); serviceNetwork(); Diagnostics.loopEntered();
  udpControl("SKIDI_DIAG WATCH\n"); drainDiagnostics(); udpOutput.clear();
  for (unsigned i = 0; i < 100; ++i) Diagnostics.event("BACKLOG item=%u", i);
  ArduinoOTA.start(); assert(!udpOutput.empty() && udpOutput.front().text.find("OTA_START") != std::string::npos); stopped();
  udpOutput.clear(); clockMs = 300; ArduinoOTA.progress(100, 1000);
  drainDiagnostics(); assert(diagnosticContains("OTA_PROGRESS bytes=100 total=1000 elapsed_ms=300"));
  for (unsigned i = 0; i < 100; ++i) Diagnostics.event("BACKLOG item=%u", i);
  clockMs = 400; Diagnostics.wifiEvent(ARDUINO_EVENT_WIFI_STA_DISCONNECTED, 36);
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

  reset(); setup(); command("hotspot on"); serviceNetwork();
  udpControl("SKIDI_DIAG WATCH\n"); drainDiagnostics();
  ArduinoOTA.start(); clockMs = 500; ArduinoOTA.progress(1000, 1000);
  udpOutput.clear(); ArduinoOTA.endCallback(); assert(!udpOutput.empty()); assert(udpOutput.front().text.find("OTA_END") != std::string::npos);
  udpOutput.clear(); clockMs = 9000; ArduinoOTA.error(OTA_AUTH_ERROR);
  assert(udpOutput.front().text.find("error=0(AUTH) phase=prestart bytes=0 total=0 elapsed_ms=0") != std::string::npos);
  udpOutput.clear(); clockMs = 9500; ArduinoOTA.error(OTA_BEGIN_ERROR);
  assert(!udpOutput.empty());
  assert(udpOutput.front().text.find("error=1(BEGIN) phase=prestart bytes=0 total=0 elapsed_ms=0") != std::string::npos);
  stopped();

  reset(); setup(); command("hotspot on"); serviceNetwork();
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

void driveJogTests() {
  // Signed values map proportionally to duty and use the existing motor ramp.
  reset(); command("drivejog 50 -25 100");
  assert(leftMotor.isActive() && rightMotor.isActive() && armMotor.isActive());
  clockMs = 25; serviceSafety();
  assert(pinDuty[smoke::PIN_LEFT_IN1] == 63 && pinDuty[smoke::PIN_RIGHT_IN2] == 31 &&
         pinDuty[smoke::PIN_ARM_IN1] == 127);
  clockMs = 50; serviceSafety();
  assert(pinDuty[smoke::PIN_LEFT_IN1] == 127 && pinDuty[smoke::PIN_RIGHT_IN2] == 63 &&
         pinDuty[smoke::PIN_ARM_IN1] == 255);

  // Direction reversal takes the existing dead time, but no 1000 ms cooldown.
  clockMs = 60; command("drivejog -50 0 0");
  assert(leftMotor.isActive() && pinAttached[smoke::PIN_LEFT_IN2] && !pinAttached[smoke::PIN_LEFT_IN1]);
  assert(!rightMotor.isActive() && !armMotor.isActive());
  clockMs = 100; command("drivejog 0 0 0"); stopped();

  // A missing refresh kills every drive output at 300 ms (before MotionLimitMs).
  reset(); command("drivejog 100 100 100", ConsoleSource::Ble);
  assert(bleMotionActive);
  clockMs = 200; command("drivejog 100 100 100", ConsoleSource::Ble);
  clockMs = 499; serviceSafety(); assert(anyMotorActive());
  clockMs = 500; serviceSafety(); stopped(); assert(!bleMotionActive && !driveJogActive);

  // Stop all and BLE link loss release drivejog immediately.
  reset(); command("drivejog 100 0 0", ConsoleSource::Ble); command("stop all"); stopped();
#ifdef MINI_SKIDI_BLE_CONSOLE
  reset(); command("drivejog 0 -80 0", ConsoleSource::Ble);
  ble_console::testInbox.endSession(); serviceSafety(); stopped();
#endif

  // Drive and servo jogs can run together, then each command can release its own outputs.
  reset(); command("servojog 20 0", ConsoleSource::Ble); command("drivejog 100 0 0", ConsoleSource::Ble);
  assert(bucketServo.isActive() && anyMotorActive() && bleMotionActive);
  command("drivejog 0 0 0", ConsoleSource::Ble); assert(!anyMotorActive() && bucketServo.isActive() && bleMotionActive);
  command("servojog 0 0", ConsoleSource::Ble); assert(bucketServo.isActive() && bleMotionActive);
  clockMs = smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped(); assert(!anyServoActive() && !bleMotionActive);
  reset(); command("drivejog 0 0 100", ConsoleSource::Ble); command("servojog 20 0", ConsoleSource::Ble);
  assert(anyMotorActive() && anyServoActive() && bleMotionActive);
  command("servojog 0 0", ConsoleSource::Ble); assert(anyMotorActive() && anyServoActive() && bleMotionActive);
  command("drivejog 0 0 0", ConsoleSource::Ble); assert(!anyMotorActive() && anyServoActive() && bleMotionActive);
  reset(); command("drivejog 101 0 0"); stopped(); assert(attachCalls == 0);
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
  assert(bucketServo.isActive() && armMotor.isActive() && pinDuty[smoke::PIN_ARM_IN1] == HIGH);
  command("stop all"); stopped();
  reset(); setup(); command("hotspot on"); serviceNetwork();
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

void hotspotTests() {
  reset(); setup(); loop();
  command("hotspot on", ConsoleSource::Tcp); loop();
  assert(!hotspotActive && WiFi.apBegins == 0);
  command("hotspot invalid"); loop(); assert(!hotspotRequested);
  ble_console::testAuthenticated = false;
  bleCommand("hotspot on"); assert(!hotspotRequested);
  ble_console::testAuthenticated = true;
  bleCommand("drivejog 50 50 0"); assert(anyMotorActive());
  bleCommand("hotspot on"); stopped();
  assert(hotspotActive && hotspotStarted && wirelessReady && WiFi.modeValue == WIFI_AP);
  assert(WiFi.state != WL_CONNECTED && WiFi.begins == 0 && WiFi.apBegins == 1);
  assert(WiFi.configuredSSID == smoke::SERVICE_AP_SSID && WiFi.configuredPassword == smoke::SERVICE_AP_PASSWORD);
  assert(ArduinoOTA.begins == 1 && telnetServer.begins == 1 && udpSocketCalls == 1);
  const auto handles = ArduinoOTA.handles;
  clockMs += smoke::WIFI_RETRY_INTERVAL_MS; loop();
  assert(WiFi.begins == 0 && WiFi.apBegins == 1 && ArduinoOTA.handles > handles);
  // No STA connection is needed; the AP TCP client remains usable.
  telnetConnected = telnetClient.online = true;
  telnetClient.input = "status\n";
  loop(); assert(telnetConnected && wirelessReady);
  udpControl("SKIDI_DIAG WATCH\n"); loop(); drainDiagnostics();
  assert(diagnosticContains("ip=192.168.4.1"));
  bleCommand("hotspot on"); assert(WiFi.apBegins == 1);
  ArduinoOTA.start();
  bleCommand("hotspot on"); assert(hotspotRequested && hotspotActive);
  bleCommand("hotspot off"); assert(hotspotRequested && hotspotActive);
  ArduinoOTA.error(OTA_RECEIVE_ERROR);
  bleCommand("hotspot off"); assert(!hotspotActive && !wirelessReady);
  bleCommand("hotspot on"); assert(hotspotActive && wirelessReady && WiFi.begins == 0);
  // AP loss stops motion and uses a paced AP-only recovery.
  bleCommand("drivejog 50 50 0"); assert(anyMotorActive());
  WiFi.AP.running = false; loop(); stopped();
  assert(!wirelessReady);
  const auto attempts = WiFi.apBegins;
  loop(); assert(WiFi.apBegins == attempts);
  clockMs += smoke::WIFI_RETRY_INTERVAL_MS; loop();
  assert(wirelessReady && WiFi.apBegins == attempts + 1 && WiFi.begins == 0);
  WiFi.failModeOff = true;
  bleCommand("hotspot off");
  assert(hotspotActive && !wirelessReady);
  const auto stops = WiFi.offAttempts;
  loop(); assert(WiFi.offAttempts == stops);
  WiFi.failModeOff = false; clockMs += HotspotStopRetryMs; loop();
  assert(!hotspotRequested && !hotspotActive && WiFi.modeValue == WIFI_OFF);
  bleCommand("hotspot off"); assert(WiFi.offAttempts == stops + 1);

  for (const bool modeFailure : {false, true}) {
    reset(); setup();
    WiFi.failApStart = !modeFailure; WiFi.failModeAp = modeFailure;
    bleCommand("hotspot on");
    assert(hotspotActive && !hotspotStarted && !wirelessReady && ArduinoOTA.begins == 0 && udpSocketCalls == 0);
    bleCommand("drivejog 50 50 0"); stopped();
    const auto starts = WiFi.apBegins;
    loop(); assert(WiFi.apBegins == starts && WiFi.begins == 0);
    WiFi.failApStart = WiFi.failModeAp = false;
    clockMs += smoke::WIFI_RETRY_INTERVAL_MS; loop();
    assert(wirelessReady && hotspotStarted && WiFi.apBegins == starts + 1 && WiFi.begins == 0);
  }
  reset(); setup(); bleCommand("servojog 50 0");
  failDetach = true;
  bleCommand("hotspot on");
  assert(hotspotRequested && !hotspotActive && WiFi.apBegins == 0);
  failDetach = false; loop(); assert(hotspotActive && wirelessReady);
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
// The jog duty may lag the exact estimate by less than SERVO_JOG_MIN_STEP_COUNTS while moving.
bool dutyNear(int pin, long mdeg) {
  const int diff = static_cast<int>(pinDuty[pin]) - dutyFor(mdeg);
  return (diff < 0 ? -diff : diff) < smoke::SERVO_JOG_MIN_STEP_COUNTS;
}
// Distance (milli-degrees) lost to the acceleration limit when a rate (milli-deg/s) is reached.
long rampMdeg(long rateMdps) { return rateMdps * rateMdps / (2L * smoke::SERVO_JOG_ACCEL_DPS2 * 1000L); }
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
  // Rate integration: the rate eases to 100% = 60 deg/s with 240 deg/s^2 (0.25 s), so a
  // jog of T ms covers rate*T minus rate^2/(2*accel) (7.5 deg at 60 deg/s) from the 90 deg start.
  static_assert(smoke::SERVO_JOG_MAX_DPS == 60 && smoke::SERVO_JOG_ACCEL_DPS2 == 240, "expected values assume 60 deg/s, 240 deg/s^2");
  reset(); command("servojog 100 0");
  assert(bucketServo.isJogging() && !forkServo.isActive() && !pinAttached[kForkPin]);
  assert(pinDuty[kBucketPin] == dutyFor(90000) && attachCalls == 1); // First engagement writes the start directly.
  jogFor("servojog 100 0", 1000);
  assert(estimateMdeg("bucket") == 90000 + 60000 - 7500 && rampMdeg(60000) == 7500);
  assert(dutyNear(kBucketPin, 142500) && pinDuty[kBucketPin] != 0);
  reset(); jogFor("servojog 10 0", 1000); assert(estimateMdeg("bucket") == 96000 - 75);
  reset(); jogFor("servojog 1 0", 1000); assert(estimateMdeg("bucket") == 90600 - 1); // Sub-step remainders accumulate (-0.75).
  reset(); jogFor("servojog -1 0", 1000); assert(estimateMdeg("bucket") == 89400 + 1);
  reset(); jogFor("servojog -100 0", 500); assert(estimateMdeg("bucket") == 60000 + 7500);
  reset(); jogFor("servojog +100 -0", 500); assert(estimateMdeg("bucket") == 120000 - 7500);
  reset(); jogFor("servojog 60 0", 1001, 100, 7); // Coarse loop steps integrate the same way.
  assert(estimateMdeg("bucket") == 90000 + 36036 - 2700);
  reset(); jogFor("servojog 0 100", 500); assert(estimateMdeg("fork") == 45000 + 30000 - 7500 && !bucketServo.isActive());
  reset(); jogFor("servojog 100 -50", 1000); // Both axes at once, each with its own rate.
  assert(estimateMdeg("bucket") == 150000 - 7500 && estimateMdeg("fork") == 45000 - 30000 + 1875);

  // Nothing is printed on engage-refresh or per-step updates; only one engage line.
  reset(); jogFor("servojog 20 0", 450);
  assert(drainJog() == "JOG bucket engaged\n");

  // Calibration limits: bucket 0..180, fork 0..90; a pushed stick just stays at the limit.
  reset(); jogFor("servojog -100 0", 3000);
  assert(estimateMdeg("bucket") == 0 && pinDuty[kBucketPin] == 819 && bucketServo.isJogging());
  reset(); jogFor("servojog 100 0", 3000);
  assert(estimateMdeg("bucket") == 180000 && pinDuty[kBucketPin] == 1638 && bucketServo.isJogging());
  reset(); jogFor("servojog 0 100", 1000);
  assert(estimateMdeg("fork") == 90000 && pinDuty[kForkPin] == 1229 && forkServo.isJogging());
  jogFor("servojog 0 100", 1000); assert(estimateMdeg("fork") == 90000);
  // Pushed into the stop the rate stays 0, so the reversal eases away from it from rest:
  // 0.5 * 240 deg/s^2 * (0.1 s)^2 = 1.2 deg.
  jogFor("servojog 0 -100", 100); assert(estimateMdeg("fork") == 90000 - 1200);
  reset(); jogFor("servojog 0 -100", 1000);
  assert(estimateMdeg("fork") == 0 && pinDuty[kForkPin] == 819);
  reset(); command("servo fork 120"); stopped(); assert(attachCalls == 0);
  command("servo fork 91"); stopped(); assert(attachCalls == 0);
  command("servo fork 90"); assert(forkServo.isActive() && pinDuty[kForkPin] == 1229);
  command("stop all"); stopped();

  // Deadman and hold: 500 ms after the last accepted jog the target rate is 0 (eased stop), the
  // signal stays on and holds the position, and it is released at the configured idle deadline.
  static_assert(smoke::SERVO_JOG_HOLD_MS == 500, "expected value assumes the 500 ms deadman");
  reset(); command("servojog 50 0");
  clockMs = 400; command("servojog 0 0");
  clockMs = 499; serviceSafety(); assert(bucketServo.isJogging() && pinAttached[kBucketPin]);
  assert(drainJog() == "JOG bucket engaged\n" && estimateMdeg("bucket") < 102000);
  clockMs = 525; serviceSafety(); assert(estimateMdeg("bucket") == 102000 && pinDuty[kBucketPin] == dutyFor(102000));
  clockMs = 899; serviceSafety(); assert(bucketServo.isJogging() && pinAttached[kBucketPin]);
  clockMs = 400 + smoke::SERVO_JOG_IDLE_RELEASE_MS - 1; serviceSafety(); assert(bucketServo.isJogging() && pinAttached[kBucketPin] && pinDuty[kBucketPin] == dutyFor(102000));
  assert(drainJog().empty() && estimateMdeg("bucket") == 102000);
  clockMs = 400 + smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped(); assert(allOutputsReleased() && pinAttached[kBucketPin] == false);
  assert(drainJog() == "JOG bucket released at 102.0 deg\n" && estimateMdeg("bucket") == 102000);
  // A late loop integrates neither past the deadman (rate 0) nor the release.
  reset(); command("servojog 50 0"); clockMs = 400; command("servojog 0 0"); clockMs = 499; serviceSafety(); clockMs = 5000; serviceSafety(); stopped();
  assert(estimateMdeg("bucket") == 102000);
  // The held position keeps the same pulse: no drift, no peripheral writes after the stop.
  reset(); command("servojog 50 0"); clockMs = 400; command("servojog 0 0"); clockMs = 700; serviceSafety(); assert(pinDuty[kBucketPin] == dutyFor(102000));
  {
    unsigned writes = 0; const int before = pinDuty[kBucketPin];
    for (clockMs = 701; clockMs < 400 + smoke::SERVO_JOG_IDLE_RELEASE_MS; clockMs += 3) { serviceSafety(); writes += pinDuty[kBucketPin] != before; }
    assert(writes == 0 && estimateMdeg("bucket") == 102000 && bucketServo.isJogging());
  }
  // 0% stops the rate and keeps the signal on through the configured idle hold.
  reset(); command("servojog 50 0"); clockMs = 200; command("servojog 0 0");
  assert(bucketServo.isJogging() && !forkServo.isActive());
  clockMs = 375; serviceSafety(); assert(bucketServo.isJogging() && estimateMdeg("bucket") == 96000);
  assert(pinDuty[kBucketPin] == dutyFor(96000));
  clockMs = 200 + smoke::SERVO_JOG_IDLE_RELEASE_MS - 1; serviceSafety(); assert(bucketServo.isJogging() && pinDuty[kBucketPin] == dutyFor(96000));
  clockMs = 200 + smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped(); assert(estimateMdeg("bucket") == 96000);
  // Idle servos are not engaged by 0%, and status keeps its format.
  reset(); command("servojog 0 0"); stopped(); assert(attachCalls == 0);
  command("servojog 10 0"); clockMs = 500; serviceSafety(); assert(bucketServo.isJogging());
  clockMs = smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped();
  Serial.output.clear(); printStatus(); for (int i = 0; i < 120; ++i) Console.flush();
  assert(Serial.output.find("  servo bucket: signal off, last signal=93.000 deg/1516 us (not measured), GPIO1") != std::string::npos);
  assert(Serial.output.find("  servo fork: signal off, last signal=0.000 deg/0 us (position unknown), GPIO0") != std::string::npos);
  reset(); command("servojog 10 0"); Serial.output.clear(); printStatus(); for (int i = 0; i < 120; ++i) Console.flush();
  assert(Serial.output.find("  servo bucket: signal active, last signal=90.000 deg/1500 us (not measured), GPIO1") != std::string::npos);

  // A refresh moves both deadlines silently.
  reset(); command("servojog 20 0"); clockMs = 400; command("servojog 20 0");
  assert(drainJog() == "JOG bucket engaged\n");
  clockMs = 899; serviceSafety(); assert(bucketServo.isJogging() && drainJog().empty());
  clockMs = 900; serviceSafety(); assert(bucketServo.isJogging()); // Deadman only, no release.
  clockMs = 400 + smoke::SERVO_JOG_IDLE_RELEASE_MS - 1; serviceSafety(); assert(bucketServo.isJogging() && drainJog().empty());
  clockMs = 400 + smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped();
  assert(drainJog() == "JOG bucket released at 100.8 deg\n");
  // Every accepted servojog refreshes both engaged servos, including one held at 0%.
  reset(); command("servojog 20 20"); clockMs = 300; command("servojog 0 20");
  clockMs = 500; serviceSafety(); assert(bucketServo.isJogging() && forkServo.isJogging());
  assert(estimateMdeg("bucket") == 90000 + 3600 && estimateMdeg("fork") == 45000 + 5700);
  clockMs = 799; serviceSafety(); assert(bucketServo.isJogging() && forkServo.isJogging());
  // The bucket has stopped at 0% since 300 ms; the fork eases down after its 800 ms deadman.
  clockMs = 300 + smoke::SERVO_JOG_IDLE_RELEASE_MS - 1; serviceSafety(); assert(bucketServo.isJogging() && forkServo.isJogging());
  clockMs = 300 + smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped();
  assert(estimateMdeg("bucket") == 90000 + 3600 && estimateMdeg("fork") == 45000 + 9600);
  // Invalid arguments never extend or change a running jog.
  reset(); command("servojog 50 0"); clockMs = 400; command("servojog 0 0"); command("servojog 50 101");
  clockMs = 500; serviceSafety(); assert(bucketServo.isJogging());
  clockMs = 400 + smoke::SERVO_JOG_IDLE_RELEASE_MS - 1; serviceSafety(); assert(bucketServo.isJogging());
  clockMs = 400 + smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped(); assert(estimateMdeg("bucket") == 102000);
  // The deadlines also hold across millis() wrap.
  reset(); clockMs = UINT32_MAX - 200; command("servojog 50 0");
  clockMs = 100; command("servojog 0 0");
  clockMs = 600; serviceSafety(); assert(bucketServo.isJogging() && estimateMdeg("bucket") == 99030);
  clockMs = 100 + smoke::SERVO_JOG_IDLE_RELEASE_MS - 1; serviceSafety(); assert(bucketServo.isJogging());
  clockMs = 100 + smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped(); assert(estimateMdeg("bucket") == 99030);

  // Re-engage after release: same estimate, no jump, no rest.
  reset(); jogFor("servojog 100 0", 500);
  clockMs = 400 + smoke::SERVO_JOG_IDLE_RELEASE_MS - 1; serviceSafety(); assert(bucketServo.isJogging());
  clockMs = 400 + smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped();
  // The shortened idle interval releases during the eased stop; the estimate is retained.
  assert(estimateMdeg("bucket") == 139200);
  drainOutput(); attachCalls = 0; command("servojog 10 0");
  assert(bucketServo.isJogging() && attachCalls == 1 && pinDuty[kBucketPin] == dutyFor(139200));
  assert(drainJog() == "JOG bucket engaged\n" && estimateMdeg("bucket") == 139200);
  clockMs += 1; serviceSafety(); command("stop all"); stopped();
  // The plain command keeps its 1 s rest after a jog release.
  reset(); command("servojog 50 0"); clockMs = smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped();
  clockMs = smoke::SERVO_JOG_IDLE_RELEASE_MS + 999; command("servo bucket 60"); stopped();
  clockMs = smoke::SERVO_JOG_IDLE_RELEASE_MS + 1000; command("servo bucket 60"); assert(bucketServo.isActive() && !bucketServo.isJogging());
  clockMs = smoke::SERVO_JOG_IDLE_RELEASE_MS + 2000; serviceSafety(); stopped();
  // A plain command also sets the estimate that a later jog starts from.
  clockMs += 1000; command("servo bucket 30"); assert(bucketServo.isActive());
  clockMs += 600; serviceSafety(); clockMs += 400; serviceSafety(); stopped();
  command("servojog 10 0"); assert(pinDuty[kBucketPin] == dutyFor(30000)); command("stop all");
  // A plain `servo` command while a jog is held is rejected (the held jog is not interrupted).
  reset(); command("servojog 50 0"); clockMs = 400; command("servojog 0 0"); clockMs = 700; serviceSafety();
  command("servo bucket 60"); assert(bucketServo.isJogging() && pinDuty[kBucketPin] == dutyFor(102000));
  command("servo bucket off"); stopped(); // `servo off` releases a held jog at once.

  // First engagement uses the per-servo default start estimate.
  reset(); command("servojog 0 10"); assert(forkServo.isJogging() && !bucketServo.isActive());
  assert(pinDuty[kForkPin] == dutyFor(45000) && estimateMdeg("fork") == 45000);
  assert(estimateMdeg("bucket") == 0);  // Bucket stays "position unknown".
  command("stop all"); stopped();

  // Stop paths: stop all, servo off, fault, OTA and WiFi/BLE-independent state all clear the jog.
  reset(); command("servojog 50 50"); clockMs = 100; serviceSafety();
  command("stop all"); stopped(); clockMs = 200; serviceSafety(); stopped();
  assert(estimateMdeg("bucket") == 90000 + 1200 && estimateMdeg("fork") == 45000 + 1200); // 0.5*240*0.1^2 deg.
  command("servojog 0 0"); stopped(); // Rate 0 after stop all: nothing re-engages.
  reset(); command("servojog 50 50"); clockMs = 100; serviceSafety();
  command("servo bucket off"); assert(!bucketServo.isActive() && forkServo.isJogging() && !pinAttached[kBucketPin]);
  clockMs = 300; serviceSafety(); assert(!bucketServo.isActive() && estimateMdeg("bucket") == 90000 + 1200);
  command("servo fork off"); stopped();
  reset(); command("servojog 50 50"); faultPinValue = LOW; serviceSafety(); stopped();
  command("servojog 50 50"); stopped(); faultPinValue = HIGH; faultObservedThisLoop = false; serviceSafety();
  command("servojog 50 50"); assert(anyServoActive()); command("stop all");
  reset(); setup(); command("hotspot on"); serviceNetwork();
  command("servojog 50 50"); assert(anyServoActive());
  ArduinoOTA.start(); stopped(); command("servojog 50 50"); stopped(); ArduinoOTA.error(1); stopped();
  reset(); wirelessReady = true; WiFi.AP.running = true; WiFi.modeValue = WIFI_AP; command("servojog 50 0"); WiFi.AP.running = false;
  serviceSafety(); stopped();

  // BLE: a jog is a BLE motion; its rate deadman equals the BLE signal limit (500 ms), the held
  // position stays a BLE motion (link loss still stops it) until the configured idle release.
  reset(); command("servojog 50 0", ConsoleSource::Ble);
  assert(bleMotionActive && bucketServo.isJogging());
  clockMs = 499; serviceSafety(); assert(bleMotionActive);
  clockMs = 500; serviceSafety(); assert(bleMotionActive && bucketServo.isJogging());
  clockMs = smoke::SERVO_JOG_IDLE_RELEASE_MS - 1; serviceSafety(); assert(bleMotionActive && bucketServo.isJogging());
  clockMs = smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped(); assert(!bleMotionActive);
  reset(); command("servojog 0 0", ConsoleSource::Ble); assert(!bleMotionActive); // Nothing engaged.

  // DC motors and servo signals are independent; servocal still requires quiet motors.
  reset(); command("motor left forward"); command("servojog 10 10");
  assert(anyServoActive() && leftMotor.isActive());
  command("stop all"); stopped();
  reset(); command("servojog 10 0"); command("motor left forward");
  assert(leftMotor.isActive() && bucketServo.isActive() && pinAttached[kBucketPin]);
  command("stop all"); stopped();
  reset(); command("servo bucket 90"); command("motor left forward");
  assert(leftMotor.isActive() && bucketServo.isActive() && !bucketServo.isJogging());
  command("level arm up"); assert(leftMotor.isActive());
  command("stop all"); stopped();
  reset(); command("servojog 10 0");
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
  reset(); command("servojog 20 0"); clockMs = 400; command("servojog 0 0"); command("servojog 20 200"); command("servojog x");
  assert(bucketServo.isJogging() && !forkServo.isActive()); // Rejected lines leave the running jog alone.
  clockMs = 600; serviceSafety(); assert(bucketServo.isJogging() && estimateMdeg("bucket") == 94800);
  clockMs = 400 + smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped(); assert(estimateMdeg("bucket") == 94800);
  reset(); command("servojog 10 200"); assert(drainOutput().find("Command rejected") != std::string::npos);

  // LEDC failures latch and stop jogging; the pulse is only written when the duty changes.
  reset(); failAttach = true; command("servojog 10 0"); assert(ledcFailureLatched); stopped();
  reset(); failWrite = true; command("servojog 10 0"); assert(ledcFailureLatched); stopped();
  reset(); command("servojog 1 0"); failWrite = true;
  for (int i = 0; i < 60; ++i) { ++clockMs; serviceSafety(); }  // 1% moves <0.1 deg: same duty, no write.
  assert(!ledcFailureLatched && bucketServo.isJogging());
  command("servojog 100 0");
  for (int i = 0; i < 400; ++i) { ++clockMs; serviceSafety(); }  // 100% eases up and crosses the step threshold: write fails.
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

// ---- servojog easing, deadband-friendly pulse updates, deadman and hold ----

std::string cal(const char* text);

void servoJogEasingTests() {
  static_assert(smoke::SERVO_JOG_MAX_DPS == 60 && smoke::SERVO_JOG_ACCEL_DPS2 == 240 &&
                smoke::SERVO_JOG_MIN_STEP_COUNTS == 2 && smoke::SERVO_JOG_HOLD_MS == 500 &&
                smoke::SERVO_JOG_IDLE_RELEASE_MS >= 1000U * smoke::SERVO_JOG_MAX_DPS / smoke::SERVO_JOG_ACCEL_DPS2 + 300U,
                "idle release must allow easing and a hold");
  auto est = [] { return static_cast<long>(bucketServo.estimateMdeg()); };
  auto pwmWrites = [] { unsigned n = 0; for (const auto& event : electricalEvents) n += event == "pwm"; return n; };
  std::vector<long> e;  // e[t]: bucket estimate after t ms of the current scenario
  std::vector<int> d;   // d[t]: bucket duty after t ms
  // Steps the loop 1 ms at a time for `ms`; `text` is sent at the start and every `refresh` ms (nullptr: never).
  auto run = [&](const char* text, uint32_t ms, uint32_t refresh = 100) {
    uint32_t next = clockMs;
    for (uint32_t i = 0; i < ms; ++i) {
      if (text != nullptr && clockMs >= next) { command(text); next += refresh; }
      ++clockMs; serviceSafety();
      e.push_back(est()); d.push_back(pinDuty[kBucketPin]);
    }
  };
  auto begin = [&](const char* first) {
    reset(); command(first); drainOutput(); electricalEvents.clear();
    e.assign(1, est()); d.assign(1, pinDuty[kBucketPin]);
  };
  auto velocity = [&](size_t t) { return e[t] - e[t - 1]; };  // mdeg per ms == deg/s

  // 0 -> 100%: eases up with 240 deg/s^2 (0.12 mdeg/ms^2): e = 0.12 t^2 for 250 ms, then 60 mdeg/ms.
  begin("servojog 100 0");
  run("servojog 100 0", 600);
  for (size_t t = 1; t <= 600; ++t) {
    assert(velocity(t) >= 0 && velocity(t) <= 60);                       // Never above the cap.
    if (t >= 2) assert(std::labs(velocity(t) - velocity(t - 1)) <= 2);   // No step larger than accel*dt (0.24 + integer rounding).
    if (t <= 250) assert(std::labs((e[t] - 90000) * 25 - 3 * static_cast<long>(t * t)) <= 25);
    else assert(std::labs(e[t] - (90000 + 7500 + 60 * static_cast<long>(t - 250))) <= 1);
    if (t > 50 && t <= 250) { const long gain = velocity(t) - velocity(t - 50); assert(gain >= 10 && gain <= 14); }
  }
  assert(velocity(100) >= 23 && velocity(100) <= 25 && velocity(124) >= 29 && velocity(125) <= 31);
  assert(velocity(249) >= 59 && velocity(251) == 60);
  // Slow targets are reached sooner, never faster: 10% (6 deg/s) takes 25 ms.
  begin("servojog 10 0"); run("servojog 10 0", 100);
  assert(velocity(24) <= 6 && velocity(26) == 6 && velocity(100) == 6);

  // 100% -> 0%: eases down in 250 ms and stops exactly; the pulse is then written exactly and held.
  begin("servojog 100 0"); run("servojog 100 0", 600);
  const long steady = e[600];
  run("servojog 0 0", 500);
  for (size_t t = 601; t <= 1100; ++t) {
    assert(velocity(t) >= 0 && std::labs(velocity(t) - velocity(t - 1)) <= 2);
    if (t > 650 && t <= 850) { const long gain = velocity(t) - velocity(t - 50); assert(gain >= -14 && gain <= -10); }
  }
  assert(velocity(600) == 60 && velocity(851) == 0 && e[850] == steady + 7500 && e[1100] == e[850]);
  assert(pinDuty[kBucketPin] == dutyFor(e[1100]) && bucketServo.isJogging());
  {
    unsigned afterStop = 0;
    for (size_t t = 851; t <= 1100; ++t) afterStop += d[t] != d[850];
    assert(afterStop == 0);
  }

  // Reversal passes through zero with the same acceleration: +60 -> -60 deg/s takes 500 ms.
  begin("servojog 100 0"); run("servojog 100 0", 600);
  run("servojog -100 0", 700);
  long peak = 0;
  for (size_t t = 601; t <= 1300; ++t) {
    if (e[t] > peak) peak = e[t];
    assert(velocity(t) - velocity(t - 1) <= 2 && velocity(t - 1) - velocity(t) <= 2);
    assert(velocity(t) <= 60 && velocity(t) >= -60);
  }
  assert(velocity(600) == 60 && velocity(849) >= 0 && velocity(851) <= 0 && velocity(1100) == -60 && velocity(1300) == -60);
  assert(std::labs(peak - (e[600] + 7500)) <= 1);  // Overshoots by the 250 ms stopping distance.

  // A new command while moving only changes the target: the estimate carries on, no rewrite jump.
  begin("servojog 100 0"); run("servojog 100 0", 400);
  { const long before = e[400]; command("servojog 50 0"); assert(est() == before); }
  run("servojog 50 0", 400);
  assert(velocity(401) >= 59 && velocity(401) <= 60 && velocity(800) == 30);
  for (size_t t = 402; t <= 800; ++t) assert(velocity(t - 1) - velocity(t) <= 2 && velocity(t) >= 30);

  // Deadband-friendly duty: a move below the 2-count threshold is not written while moving.
  begin("servojog 1 0"); run("servojog 1 0", 480);  // 0.6 deg/s: ~0.29 deg = 1.3 counts in 480 ms.
  assert(pwmWrites() == 0 && pinDuty[kBucketPin] == dutyFor(90000));
  run("servojog 0 0", 1);  // Explicit zero target eases to a stop before the idle release.
  run(nullptr, smoke::SERVO_JOG_IDLE_RELEASE_MS - 2);
  assert(pinDuty[kBucketPin] == dutyFor(est()) && est() > 90000 && pwmWrites() == 1);
  assert(bucketServo.isJogging());
  // Faster: every rewrite moves the pulse by at least the configured 2 counts; the pulse never lags 3 counts or more.
  begin("servojog 5 0"); run("servojog 5 0", 2000);
  {
    unsigned writes = 0;
    for (size_t t = 1; t < d.size(); ++t) {
      if (d[t] != d[t - 1]) { ++writes; assert(std::abs(d[t] - d[t - 1]) >= static_cast<int>(smoke::SERVO_JOG_MIN_STEP_COUNTS)); }
      assert(std::abs(d[t] - dutyFor(e[t])) < static_cast<int>(smoke::SERVO_JOG_MIN_STEP_COUNTS) + 1);
    }
    assert(pwmWrites() == writes && writes >= 12 && writes <= 14);  // About 27 counts over 2 s, in 2-count steps.
  }
  run("servojog 0 0", 1);  // Explicit zero target eases to a stop before idle release.
  run(nullptr, smoke::SERVO_JOG_IDLE_RELEASE_MS - 2);
  assert(pinDuty[kBucketPin] == dutyFor(est()));

  // The held position at 0% target does not drift and does not touch the peripheral.
  begin("servojog 50 0"); run("servojog 50 0", 300);
  run("servojog 0 0", 400, 200);
  assert(velocity(699) == 0);
  electricalEvents.clear();
  run("servojog 0 0", 1500, 200);
  assert(pwmWrites() == 0 && e.back() == e[700] && pinDuty[kBucketPin] == dutyFor(e[700]) && bucketServo.isJogging());
  assert(bucketServo.isJogging() && pinAttached[kBucketPin]);

  // With no refresh, the target rate drops after 500 ms; the signal remains attached until idle release.
  begin("servojog 100 0"); run(nullptr, smoke::SERVO_JOG_IDLE_RELEASE_MS - 1);
  assert(velocity(499) == 60 && velocity(500) == 60 && velocity(520) <= 56 && velocity(520) >= 54);
  assert(velocity(549) >= 47 && velocity(549) <= 49);
  assert(bucketServo.isJogging() && pinAttached[kBucketPin]);
  run(nullptr, 1); stopped(); assert(!pinAttached[kBucketPin]);
  // Refreshing within the 500 ms keeps the rate; the idle hold restarts from the last refresh.
  begin("servojog 100 0"); run("servojog 100 0", 450, 450); run("servojog 100 0", 450, 450);
  assert(velocity(900) == 60);
  run(nullptr, smoke::SERVO_JOG_IDLE_RELEASE_MS - 450 - 1); assert(bucketServo.isJogging());
  run(nullptr, 1); stopped();

  // Engaging again within the hold does not jump: no rewrite, and it moves on from the same pulse.
  begin("servojog 100 0"); run("servojog 100 0", 400); run("servojog 0 0", 400);
  const int heldDuty = pinDuty[kBucketPin]; const long heldEstimate = est();
  electricalEvents.clear(); attachCalls = 0;
  command("servojog -100 0");
  assert(pwmWrites() == 0 && attachCalls == 0 && est() == heldEstimate && pinDuty[kBucketPin] == heldDuty);
  d.assign(1, heldDuty); e.assign(1, heldEstimate);
  run("servojog -100 0", 300);
  for (size_t t = 1; t < d.size(); ++t) assert(std::abs(d[t] - d[t - 1]) <= static_cast<int>(smoke::SERVO_JOG_MIN_STEP_COUNTS) + 1); // Steps no larger than the threshold.
  assert(e.back() == heldEstimate - 10500);  // From rest: 7.5 deg while easing up (250 ms) + 3 deg at 60 deg/s.
  assert(bucketServo.isJogging() && attachCalls == 0);

  // Limits clamp while easing: the estimate never passes the stop, ends exact, then holds.
  reset(); assert(bucketServo.setLimits(0, 92)); command("servojog 100 0"); drainOutput();
  electricalEvents.clear(); e.assign(1, est()); d.assign(1, pinDuty[kBucketPin]);
  run("servojog 100 0", 400);
  {
    size_t hit = 0; long highest = 0;
    for (size_t t = 0; t < e.size(); ++t) { if (e[t] > highest) highest = e[t]; if (hit == 0 && e[t] == 92000) hit = t; }
    assert(highest == 92000 && hit > 100 && hit < 250);  // Clamped while still easing up (~129 ms).
    assert(e.back() == 92000 && pinDuty[kBucketPin] == dutyFor(92000) && velocity(400) == 0);
    unsigned writesAfter = 0;
    for (size_t t = hit; t < d.size(); ++t) writesAfter += d[t] != d[hit];
    assert(writesAfter == 0);
  }
  run("servojog -100 0", 100);  // Leaves the stop from rest: 0.5 * 240 * 0.1^2 = 1.2 deg.
  assert(e.back() == 92000 - 1200);
  // Easing down into a limit stops there too (no overshoot from the remaining rate).
  reset(); assert(bucketServo.setLimits(0, 95)); command("servojog 100 0"); drainOutput();
  e.assign(1, est()); d.assign(1, pinDuty[kBucketPin]);
  run("servojog 100 0", 200);  // 94.8 deg, still easing up at 200 ms (48 deg/s), 0.2 deg from the stop.
  run("servojog 0 0", 400);
  { long highest = 0; for (long v : e) if (v > highest) highest = v; assert(highest == 95000 && e.back() == 95000); }
  assert(pinDuty[kBucketPin] == dutyFor(95000));

  // Calibration while easing uses the current estimate (rounded), and after the eased stop too.
  begin("servojog 100 0"); run("servojog 100 0", 100);  // 91.2 deg, rate 24 deg/s.
  assert(est() == 91200 && cal("servocal bucket min") == "CAL bucket min=93\n");
  assert(bucketServo.isJogging() && est() == 93000 && pinDuty[kBucketPin] == dutyFor(93000));
  begin("servojog 100 0"); run("servojog 100 0", 300); run("servojog 0 0", 300);  // 90 + 18 - 7.5 + 7.5
  assert(est() == 90000 + 18000 && cal("servocal bucket max") == "CAL bucket max=106\n");
  assert(bucketServo.maxAngle() == 106 && est() == 106000 && pinDuty[kBucketPin] == dutyFor(106000));

  // Immediate releases while the position is merely held (rate 0, before the idle deadline).
  auto held = [&](const char* text) {
    reset(); command(text); clockMs = 400; command("servojog 0 0"); clockMs = 700; serviceSafety();
    assert(bucketServo.isJogging() && forkServo.isJogging() && pinAttached[kBucketPin] && pinAttached[kForkPin]);
    assert(estimateMdeg("bucket") == 102000 && estimateMdeg("fork") == 57000);
  };
  held("servojog 50 50"); command("stop all"); stopped(); assert(estimateMdeg("bucket") == 102000);
  held("servojog 50 50"); command("servo bucket off");
  assert(!bucketServo.isActive() && forkServo.isJogging() && !pinAttached[kBucketPin]); command("servo fork off"); stopped();
  held("servojog 50 50"); faultPinValue = LOW; serviceSafety(); stopped();
  held("servojog 50 50"); command("motor left forward"); assert(leftMotor.isActive() && anyServoActive());
  command("stop all"); stopped();
  held("servojog 50 50");
  command("servo bucket 60"); assert(bucketServo.isJogging());  // Plain servo command rejected, jog kept.
  command("stop all"); stopped();
  reset(); setup(); command("hotspot on"); serviceNetwork();
  command("servojog 50 50"); clockMs = 500; serviceSafety(); assert(anyServoActive());
  ArduinoOTA.start(); stopped();
  reset(); wirelessReady = true; WiFi.AP.running = true; WiFi.modeValue = WIFI_AP; command("servojog 50 0"); clockMs = 500; serviceSafety();
  assert(bucketServo.isJogging()); WiFi.AP.running = false; serviceSafety(); stopped();
  // An LEDC failure on the exact hold write latches and releases.
  reset(); command("servojog 50 0"); clockMs = 300; command("servojog 0 0"); failWrite = true;
  clockMs = 700; serviceSafety(); assert(ledcFailureLatched); stopped();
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
  assert(estimateMdeg("bucket") == 102000 && !pinAttached[kBucketPin]); stopped();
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
  assert(estimateMdeg("bucket") == 102000 && pinDuty[kBucketPin] == dutyFor(102000));
  jogFor("servojog 100 0", 100); assert(estimateMdeg("bucket") == 102000 + 1200); // Eases away from the stop.
  reset(); moveTo("fork", 90); command("servocal fork max"); // 0..88
  jogFor("servojog 0 100", 1000); assert(estimateMdeg("fork") == 88000 && pinDuty[kForkPin] == dutyFor(88000));
  // First jog engagement clamps the default start estimates into the active limits.
  reset(); assert(bucketServo.setLimits(100, 170) && forkServo.setLimits(10, 30));
  command("servojog 10 10");
  assert(estimateMdeg("bucket") == 100000 && estimateMdeg("fork") == 30000);
  assert(pinDuty[kBucketPin] == dutyFor(100000) && pinDuty[kForkPin] == dutyFor(30000)); command("stop all");
  reset(); assert(bucketServo.setLimits(0, 80)); command("servojog 10 0");
  assert(estimateMdeg("bucket") == 80000);

  // Allowed while the servo is jog-engaged: the estimate is clamped and rewritten at once.
  reset(); command("servojog 10 0"); // Engaged, estimate 90 (start).
  out = cal("servocal bucket min");
  assert(out == "CAL bucket min=92\n" && bucketServo.isJogging() && pinDuty[kBucketPin] == dutyFor(92000));
  assert(estimateMdeg("bucket") == 92000);
  reset(); command("servojog 10 0");
  out = cal("servocal bucket max");
  assert(out == "CAL bucket max=88\n" && bucketServo.isJogging() && pinDuty[kBucketPin] == dutyFor(88000));
  out = cal("servocal bucket reset");
  assert(out == "CAL bucket reset\n" && bucketServo.isJogging() && !bucketServo.isCalibrated());
  command("stop all");
  // The jog deadlines keep running: calibrating does not extend them.
  reset(); command("servojog 10 0"); clockMs = 300; command("servocal bucket min");
  clockMs = smoke::SERVO_JOG_IDLE_RELEASE_MS - 1; serviceSafety(); assert(bucketServo.isJogging());
  clockMs = smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped();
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

// ---- Event log: the RAM ring, the `log` readout and the quiet-time flash copy.
std::vector<LogEvent> logEvents() {
  std::vector<LogEvent> events;
  for (uint32_t seq = eventLog.total - eventLog.count(); seq != eventLog.total; ++seq) events.push_back(eventLog.at(seq));
  return events;
}
std::vector<LogEvent> logOf(uint8_t code) {
  std::vector<LogEvent> found;
  for (const auto& event : logEvents()) if (event.code == code) found.push_back(event);
  return found;
}
// Cause (evlog::Cause) of the last RELEASE of the servo, or -1.
int releaseCause(uint8_t servoId) {
  int cause = -1;
  for (const auto& event : logOf(evlog::Release)) if ((event.tag & 1) == servoId) cause = event.tag >> 1;
  return cause;
}
// Runs a `log...` command to the end like loop() does: one paced pass every 10 ms with a flush between.
std::string logDump(const char* text, ConsoleSource source = ConsoleSource::Usb) {
  drainOutput();
  command(text, source);
  for (int pass = 0; pass < 4000 && (eventLog.dumping || !Console.idle()); ++pass) {
    clockMs += 10;
    serviceLogDump(clockMs);
    Console.flush();
  }
  assert(!eventLog.dumping);
  return drainOutput();
}
std::vector<std::string> outputLines(const std::string& text) {
  std::vector<std::string> lines;
  for (size_t at = 0; at < text.size();) {
    const auto end = text.find('\n', at);
    lines.push_back(text.substr(at, end == std::string::npos ? std::string::npos : end - at));
    if (end == std::string::npos) break;
    at = end + 1;
  }
  return lines;
}
// Power cycle: RAM state is lost, the flash blob stays; BOOT is logged and the previous blob is loaded.
void rebootLog() {
  rebootServos();
  eventLog = EventLog();
  stopCause = evlog::Other; guardReason = evlog::Fault;
  eventLog.begin();
}
LogHeader blobHeader(const std::vector<uint8_t>& blob) {
  LogHeader header{};
  std::memcpy(&header, blob.data(), sizeof(header));
  return header;
}
LogEvent blobEvent(const std::vector<uint8_t>& blob, size_t index) {
  LogEvent event{};
  std::memcpy(&event, blob.data() + sizeof(LogHeader) + index * sizeof(LogEvent), sizeof(event));
  return event;
}

void eventLogRingTests() {
  static_assert(EventLog::Ring >= 200 && EventLog::Persist == 192 && sizeof(LogEvent) == 10 && sizeof(LogHeader) == 16, "log sizing");
  // The ring wraps and keeps the newest events in order.
  reset();
  const int ring = EventLog::Ring, extra = 50;
  for (int i = 0; i < ring + extra; ++i) { clockMs = static_cast<uint32_t>(i); logEvent(evlog::LoopGap, 0, static_cast<int16_t>(i)); }
  assert(eventLog.total == static_cast<uint32_t>(ring + extra) && eventLog.count() == EventLog::Ring && eventLog.lost() == static_cast<uint32_t>(extra));
  auto events = logEvents();
  assert(static_cast<int>(events.size()) == ring && events.front().a == extra && events.back().a == ring + extra - 1);
  for (size_t i = 1; i < events.size(); ++i) assert(events[i].a == events[i - 1].a + 1 && events[i].ms == events[i - 1].ms + 1);
  std::string out = logDump("log");
  assert(has(out, ("LOG header ring=" + std::to_string(ring) + " events=" + std::to_string(ring + extra) + " lost=50 boot=0 saves=0 fails=0\n").c_str()));
  assert(occurrences(out, "LOOPGAP ") == static_cast<unsigned>(ring));
  assert(has(out, "LOG     50 ms  LOOPGAP 50 ms\n") && !has(out, "LOOPGAP 49 ms") && has(out, "LOOPGAP 305 ms\n"));
  assert(!has(out, "truncated") && out.size() > 6 && out.compare(out.size() - 8, 8, "LOG end\n") == 0);
  const auto lines = outputLines(out);
  assert(static_cast<int>(lines.size()) == ring + 3 && has(out, "LOG resets total=0 newest first:\n"));
  for (const auto& line : lines) assert(line.compare(0, 4, "LOG ") == 0 && line.size() < 80);
  // Chunking: a slow USB writer (16 bytes per flush) still gets the identical complete dump, nothing truncated.
  serialSpace = 16;
  const std::string slow = logDump("log");
  serialSpace = 128;
  assert(slow == out);

  // Pacing: no line while the console still holds unsent text or before the line interval has passed.
  reset(); logEvent(evlog::LoopGap, 0, 7); logEvent(evlog::LoopGap, 0, 8);
  drainOutput(); command("log"); drainOutput();  // Header only.
  Console.printf("pending\n");
  serviceLogDump(500); Console.flush();
  assert(Serial.output == "pending\n"); Serial.output.clear();
  serviceLogDump(500); Console.flush();
  assert(has(Serial.output, "LOOPGAP 7 ms\n") && !has(Serial.output, "LOOPGAP 8 ms")); Serial.output.clear();
  serviceLogDump(502); Console.flush(); assert(Serial.output.empty());
  serviceLogDump(503); Console.flush(); assert(has(Serial.output, "LOOPGAP 8 ms\n")); Serial.output.clear();
  serviceLogDump(506); Console.flush(); assert(Serial.output == "LOG end\n");
  serviceLogDump(600); Console.flush(); assert(Serial.output == "LOG end\n" && !eventLog.dumping);  // Finished: nothing more.
  reset(); logEvent(evlog::LoopGap, 0, 1);
  drainOutput(); command("log", ConsoleSource::Ble); drainOutput();  // BLE notify drains slowly: 8 ms between lines.
  serviceLogDump(7); Console.flush(); assert(Serial.output.empty());
  serviceLogDump(8); Console.flush(); assert(has(Serial.output, "LOOPGAP 1 ms\n"));

  // Every event code has a readable line; the wire format of the spec example and corrupt fields.
  reset(); clockMs = 12345;
  logEvent(evlog::Jog, evlog::NotBle, 40 * 256, 103);
  logEvent(evlog::JogRej, evlog::Value, 0, 0);
  logEvent(evlog::Boot, 1, 2, 6);
  logEvent(evlog::Engage, 1, 455);
  logEvent(evlog::Release, 0 | (evlog::Idle << 1), 900);
  logEvent(evlog::Release, 1 | (evlog::Stop << 1), 450);
  logEvent(evlog::Release, 0 | (15 << 1), 900);  // Corrupt cause.
  logEvent(evlog::Summary, 1, 12, 34);
  logEvent(evlog::Deadman, 0, 50, 500);
  logEvent(evlog::Limit, 1 | 2, 1800);
  logEvent(evlog::Limit, 0, 0);
  logEvent(evlog::Rate0, 0, 905, 900);
  logEvent(evlog::Link, 3, 24, 600);
  logEvent(evlog::LinkDown, 0, 19);
  logEvent(evlog::StopAll, 2, 3);
  logEvent(evlog::LoopGap, 0, 42);
  logEvent(evlog::BleDrop, 3, 1, 2);
  logEvent(evlog::CmdDrop, 1);
  logEvent(200, 0, 0, 0);  // Unknown code.
  logEvent(evlog::Jog, 7, -30 * 256 + 251, -1);  // -30 / -5, 65535 ms.
  out = logDump("log");
  for (const char* expected : {
           "LOG  12345 ms  JOGCMD b=40 f=0 gap=103 ms q=255\n", "JOGREJ why=2 b=0 f=0\n", "BOOT boot=2 prev=6\n",
           "ENGAGE fork est=45.5\n", "RELEASE bucket idle est=90.0\n", "RELEASE fork stopall est=45.0\n", "RELEASE bucket ? est=90.0\n",
           "DUTY fork writes=12 maxstep=34\n", "DEADMAN bucket held=50% since=500 ms\n", "LIMIT fork max est=180.0\n",
           "LIMIT bucket min est=0.0\n", "RATE0 bucket est=90.5 since=900 ms\n", "LINK auth=1 itvl=30000 us sup=6000 ms\n",
           "LINK down reason=19\n", "STOPALL ble active=3\n", "LOOPGAP 42 ms\n", "BLEDROP in=3 refused=1 late=2\n", "CMDDROP\n",
           "ms  ?\n", "JOGCMD b=-30 f=-5 gap=65535 ms q=7\n"})
    assert(has(out, expected));
  // `status` and `help`.
  command("status"); out = drainOutput(); assert(!has(out, "LOG "));
  command("help"); out = drainOutput(); assert(has(out, "  log | log prev | log clear | log save  (event log)\n"));
  command("log foo"); assert(has(drainOutput(), "Command rejected: use: log [prev|clear|save]"));
  command("log prev extra"); assert(has(drainOutput(), "Command rejected"));
}

void eventLogJogTests() {
  // JOGCMD carries both percents and the gap since the previous processed servojog; wrap-safe, saturating.
  reset(); clockMs = UINT32_MAX - 50; command("servojog 40 0");
  clockMs = 49; command("servojog -30 -5");
  clockMs = 49 + 70; command("servojog 0 100");
  auto jogs = logOf(evlog::Jog);
  assert(jogs.size() == 3);
  assert(jogs[0].tag == evlog::NotBle && jogs[0].a == 40 * 256 && static_cast<uint16_t>(jogs[0].b) == 65535);  // First: unknown gap.
  assert(jogs[1].a == -30 * 256 + 251 && jogs[1].b == 100 && jogs[1].tag == evlog::NotBle);
  assert((jogs[1].a >> 8) == -30 && static_cast<int8_t>(jogs[1].a & 0xff) == -5);
  assert(jogs[2].a == 100 && jogs[2].b == 70);
  clockMs = 49 + 70 + smoke::SERVO_JOG_IDLE_RELEASE_MS; serviceSafety(); stopped();
  clockMs += 70000; command("servojog 10 0");
  jogs = logOf(evlog::Jog);
  assert(jogs.size() == 4 && static_cast<uint16_t>(jogs[3].b) == 65535);  // 73070 ms saturates.
  clockMs += 20000; command("servojog 10 0");
  jogs = logOf(evlog::Jog);
  assert(jogs.size() == 5 && jogs[4].b == 20000);
  clockMs += 100; command("servojog 10 0");
  assert(logOf(evlog::Jog).size() == 5);  // Unchanged percents at a normal gap are not logged (summary only).

  // Rejected servojog commands carry the reason and the parsed percents; nothing is engaged.
  reset(); command("servojog 1"); command("servojog x 0"); command("servojog 101 0"); command("servojog 5 -101");
  auto rejects = logOf(evlog::JogRej);
  assert(rejects.size() == 4 && logOf(evlog::Jog).empty() && !anyServoActive());
  assert(rejects[0].tag == evlog::Argc && rejects[1].tag == evlog::Value && rejects[2].tag == evlog::Value && rejects[3].tag == evlog::Value);
  reset(); faultPinValue = LOW; command("servojog 20 -30");
  rejects = logOf(evlog::JogRej);
  assert(rejects.size() == 1 && rejects[0].tag == evlog::Fault && rejects[0].a == 20 && rejects[0].b == -30 && logOf(evlog::Jog).empty());
  reset(); otaInProgress = true; command("servojog 20 30");
  assert(logOf(evlog::JogRej).size() == 1 && logOf(evlog::JogRej)[0].tag == evlog::Ota);
  reset(); ledcFailureLatched = true; command("servojog 20 30");
  assert(logOf(evlog::JogRej).size() == 1 && logOf(evlog::JogRej)[0].tag == evlog::Ledc);
  reset(); wirelessReady = true; WiFi.AP.running = false; command("servojog 20 30");
  assert(logOf(evlog::JogRej).size() == 1 && logOf(evlog::JogRej)[0].tag == evlog::WiFiLost);
  reset(); command("motor left forward"); command("servojog 5 6");
  assert(leftMotor.isActive() && bucketServo.isActive() && logOf(evlog::JogRej).empty());
  reset(); command("servo bucket 90"); command("servojog 5 6");
  assert(logOf(evlog::JogRej).size() == 1 && logOf(evlog::JogRej)[0].tag == evlog::Busy && logOf(evlog::Jog).empty());
  reset(); failAttach = true; command("servojog 10 0");
  rejects = logOf(evlog::JogRej);
  assert(rejects.size() == 1 && rejects[0].tag == evlog::Fail && rejects[0].a == 10 && logOf(evlog::Jog).size() == 1);

  // Engage, deadman, eased stop to rate 0 and the idle release with its duty summary, in order.
  reset(); command("servojog 1 0");
  for (clockMs = 1; clockMs <= 4000; ++clockMs) serviceSafety();
  stopped();
  auto engage = logOf(evlog::Engage), deadman = logOf(evlog::Deadman), rate0 = logOf(evlog::Rate0);
  auto release = logOf(evlog::Release), summary = logOf(evlog::Summary);
  assert(engage.size() == 1 && engage[0].tag == 0 && engage[0].a == 900 && engage[0].ms == 0);
  assert(deadman.size() == 1 && deadman[0].tag == 0 && deadman[0].a == 1 && deadman[0].b == 500 && deadman[0].ms == 500);
  assert(rate0.size() == 1 && rate0[0].tag == 0 && rate0[0].b > 500 && rate0[0].ms > deadman[0].ms && rate0[0].ms < smoke::SERVO_JOG_IDLE_RELEASE_MS);
  assert(release.size() == 1 && release[0].tag == (0 | (evlog::Idle << 1)) && release[0].ms == smoke::SERVO_JOG_IDLE_RELEASE_MS && release[0].a == rate0[0].a);
  assert(summary.size() == 1 && summary[0].tag == 0 && summary[0].a > 0 && summary[0].b > 0 && summary[0].ms == smoke::SERVO_JOG_IDLE_RELEASE_MS);
  assert(logOf(evlog::Limit).empty() && logOf(evlog::JogRej).empty());
  // The same servo jogged again within the engagement does not repeat the deadman or the release.
  reset(); command("servojog 50 0"); clockMs = 400; serviceSafety(); clockMs = 500; serviceSafety();
  assert(logOf(evlog::Deadman).size() == 1 && logOf(evlog::Release).empty());

  // Limit: logged once when the end stop is reached, not on every tick while pushing against it.
  reset(); jogFor("servojog 100 0", 2500);
  auto limits = logOf(evlog::Limit);
  assert(limits.size() == 1 && limits[0].tag == (0 | 2) && limits[0].a == 1800);
  reset(); jogFor("servojog 0 -100", 2000);
  limits = logOf(evlog::Limit);
  assert(limits.size() == 1 && limits[0].tag == 1 && limits[0].a == 0);

  // Release reasons.
  reset(); command("servojog 50 0"); command("stop all");
  assert(releaseCause(0) == evlog::Stop && logOf(evlog::Release).size() == 1 && logOf(evlog::Summary).size() == 1);
  auto stops = logOf(evlog::StopAll);
  assert(stops.size() == 1 && stops[0].tag == 0 && stops[0].a == 1);
  command("stop all"); assert(logOf(evlog::Release).size() == 1 && logOf(evlog::StopAll).size() == 2 && logOf(evlog::StopAll)[1].a == 0);
  reset(); command("servojog 50 50"); command("stop all", ConsoleSource::Tcp);
  assert(releaseCause(0) == evlog::Stop && releaseCause(1) == evlog::Stop && logOf(evlog::StopAll)[0].tag == 1);
  reset(); command("servojog 50 0"); command("stop all", ConsoleSource::Ble); assert(logOf(evlog::StopAll)[0].tag == 2);
  reset(); command("servojog 50 0"); command("servo bucket off");
  assert(releaseCause(0) == evlog::Off && logOf(evlog::Release).size() == 1);
  reset(); command("servojog 50 0"); command("motor left forward");
  assert(bucketServo.isJogging() && leftMotor.isActive() && logOf(evlog::Release).empty());
  command("stop all"); assert(releaseCause(0) == evlog::Stop && logOf(evlog::Release).size() == 1);
  reset(); command("servojog 50 50"); faultPinValue = LOW; serviceSafety();
  assert(releaseCause(0) == evlog::FaultStop && releaseCause(1) == evlog::FaultStop);
  reset(); wirelessReady = true; WiFi.AP.running = true; WiFi.modeValue = WIFI_AP; command("servojog 50 0"); WiFi.AP.running = false; serviceSafety();
  assert(releaseCause(0) == evlog::Other);
  reset(); command("motor left forward"); command("stop all");  // No servo: no RELEASE, flags say motor.
  assert(logOf(evlog::Release).empty() && logOf(evlog::StopAll).size() == 1 && logOf(evlog::StopAll)[0].a == 2);
  reset(); command("stop all"); assert(logOf(evlog::StopAll)[0].a == 0 && logOf(evlog::Release).empty());
  reset(); command("servo fork 45"); command("stop all");  // A plain servo command is not a jog release.
  assert(logOf(evlog::Release).empty());

  // Loop stalls are logged only while an output is engaged, wrap-safe, and never from idle gaps.
  reset(); setup(); loop();
  command("servojog 50 0"); clockMs = 10; loop(); clockMs = 50; loop();
  auto gaps = logOf(evlog::LoopGap);
  assert(gaps.size() == 1 && gaps[0].a == 40);
  command("stop all"); loop(); clockMs += 5000; loop();
  assert(logOf(evlog::LoopGap).size() == 1);
  reset(); setup(); clockMs = UINT32_MAX - 10; loop(); loop();  // The first pass may save the log, which restarts the gap clock.
  command("servojog 50 0"); clockMs = 29;
  const uint32_t expectedGap = clockMs - eventLog.lastLoopMs;  // Across the 32-bit wrap: about 40 ms, never ~4 billion.
  assert(expectedGap > 25 && expectedGap < 100); loop();
  assert(logOf(evlog::LoopGap).size() == 1 && static_cast<uint32_t>(logOf(evlog::LoopGap)[0].a) == expectedGap);
  // BOOT: reset reason, boot counter and records loaded from the previous boot.
  reset(); fakeResetReason = ESP_RST_PANIC; setup(); fakeResetReason = ESP_RST_POWERON;
  auto boot = logOf(evlog::Boot);
  assert(boot.size() == 1 && boot[0].tag == ESP_RST_PANIC && boot[0].a == 1 && boot[0].b == 0 && eventLog.boot == 1);
  // The log is silent: servojog/servocal/status output carries no LOG lines and autosave prints nothing.
  reset(); setup(); loop(); drainOutput();
  jogFor("servojog 100 0", 700); command("servojog 0 0");
  for (clockMs += 1; clockMs < 9000; clockMs += 20) loop();
  assert(Preferences::blobPuts == 1);
  assert(!has(drainOutput(), "LOG "));
}

void eventLogPersistTests() {
  // The flash copy waits for a quiet system and 2000 ms without events, paces itself, and is not rewritten when unchanged.
  reset(); clockMs = 0; logEvent(evlog::LoopGap, 0, 1);
  eventLog.service(1999, true); assert(Preferences::blobPuts == 0);
  eventLog.service(2000, false); assert(Preferences::blobPuts == 0);
  eventLog.service(2000, true); assert(Preferences::blobPuts == 1 && !eventLog.dirty && eventLog.saves == 1);
  eventLog.service(9000, true); assert(Preferences::blobPuts == 1);  // Clean: nothing to write.
  clockMs = 5000; logEvent(evlog::LoopGap, 0, 2);
  eventLog.service(7000, true); eventLog.service(11999, true); assert(Preferences::blobPuts == 1);  // 10 s between saves.
  eventLog.service(12000, true); assert(Preferences::blobPuts == 2);
  const auto& blob = Preferences::blobs["log"];
  const LogHeader header = blobHeader(blob);
  assert(blob.size() == sizeof(LogHeader) + 2 * sizeof(LogEvent) && header.magic == evlog::Magic && header.count == 2 && header.total == 2);
  assert(blobEvent(blob, 0).a == 1 && blobEvent(blob, 1).a == 2 && blobEvent(blob, 1).ms == 5000);
  assert(Preferences::blobRemoves == 0 && Preferences::store.empty());  // The servocal namespace is untouched.

  // Only the newest 128 records are stored, in order, also when the ring has wrapped.
  reset();
  for (int i = 0; i < 300; ++i) { clockMs = static_cast<uint32_t>(i); logEvent(evlog::LoopGap, 0, static_cast<int16_t>(i)); }
  assert(eventLog.save(1000));
  const auto& big = Preferences::blobs["log"];
  assert(big.size() == sizeof(LogHeader) + 192 * sizeof(LogEvent) && blobHeader(big).count == 192 && blobHeader(big).total == 300);
  for (size_t i = 0; i < 192; ++i) assert(blobEvent(big, i).a == 108 + static_cast<int>(i));
  reset(); for (int i = 0; i < 192; ++i) logEvent(evlog::LoopGap, 0, static_cast<int16_t>(i));  // Exactly the persist size.
  assert(eventLog.save(1000) && blobHeader(Preferences::blobs["log"]).count == 192 && blobEvent(Preferences::blobs["log"], 0).a == 0);

  // Never while an output is engaged, even when the last event is older than 2 s; saves right after the release settles.
  reset(); setup(); loop();
  command("motor arm up 100 3000");
  for (clockMs = 20; clockMs < 3000; clockMs += 20) { loop(); assert(anyMotorActive() && Preferences::blobPuts == 0); }
  assert(clockMs - eventLog.lastEventMs > smoke::SERVO_LOG_SAVE_QUIET_MS && logOf(evlog::LoopGap).empty());
  for (; clockMs < 3040 && anyMotorActive(); clockMs += 20) loop();
  loop(); assert(!anyMotorActive() && Preferences::blobPuts == 1);
  reset(); setup(); loop();
  command("servojog 50 0");
  for (clockMs = 20; clockMs <= 2980; clockMs += 20) {
    if (clockMs % 400 == 0) command("servojog 50 0");
    loop();
    assert(bucketServo.isActive() && Preferences::blobPuts == 0);
  }
  assert(clockMs - eventLog.lastEventMs <= smoke::SERVO_LOG_SAVE_QUIET_MS);  // Jog keepalives keep both deadlines fresh.
  clockMs = 400 * 7 + smoke::SERVO_JOG_IDLE_RELEASE_MS - 1; loop(); assert(anyServoActive());
  clockMs = 400 * 7 + smoke::SERVO_JOG_IDLE_RELEASE_MS; loop(); assert(!anyServoActive() && Preferences::blobPuts == 0);  // Release is a fresh event.
  clockMs = eventLog.lastEventMs + smoke::SERVO_LOG_SAVE_QUIET_MS - 1; loop(); assert(Preferences::blobPuts == 0);
  ++clockMs; loop(); assert(Preferences::blobPuts == 1 && !eventLog.dirty);
  clockMs = 60000; loop(); assert(Preferences::blobPuts == 1);  // Unchanged: not rewritten.
  reset(); setup(); loop(); wirelessReady = true; WiFi.AP.running = true; WiFi.modeValue = WIFI_AP; otaInProgress = true;
  clockMs = 6000; loop(); assert(Preferences::blobPuts == 0);  // OTA counts as busy.
  otaInProgress = false; clockMs = 6100; loop(); assert(Preferences::blobPuts == 1 && logOf(evlog::LoopGap).empty());

  // `log save`: writes when dirty, reports unchanged, refuses while an output is active.
  reset(); logEvent(evlog::LoopGap, 0, 3);
  command("log save"); assert(has(drainOutput(), "LOG save: ok\n") && Preferences::blobPuts == 1);
  command("log save"); assert(has(drainOutput(), "LOG save: unchanged\n") && Preferences::blobPuts == 1);
  logEvent(evlog::LoopGap, 0, 4);
  command("log save"); assert(has(drainOutput(), "LOG save: ok\n") && Preferences::blobPuts == 2 && blobHeader(Preferences::blobs["log"]).count == 2);
  command("servojog 10 0");  // Logs events; the servo is engaged now.
  command("log save"); assert(has(drainOutput(), "LOG save: refused (output active)\n") && Preferences::blobPuts == 2);
  command("log clear"); assert(has(drainOutput(), "LOG clear: refused (output active)\n") && Preferences::blobRemoves == 0 && (Preferences::blobs.count("log") != 0));
  command("stop all"); drainOutput();
  Preferences::failBlobPut = true;
  command("log save"); assert(has(drainOutput(), "LOG save: FAILED\n") && eventLog.dirty && eventLog.saveFails == 1);
  eventLog.service(clockMs + 5000, true); assert(eventLog.saveFails == 1);  // A failed save is retried only after the pause...
  eventLog.service(clockMs + 20000, true); assert(eventLog.saveFails == 2);
  Preferences::failBlobPut = false;
  Preferences::failBegin = true; command("log save"); assert(has(drainOutput(), "LOG save: FAILED\n")); Preferences::failBegin = false;
  command("log save"); assert(has(drainOutput(), "LOG save: ok\n"));

  // `log prev` after a simulated reboot; the boot counter and the previous-boot copy survive further saves.
  reset(); eventLog.begin();
  for (int i = 0; i < 5; ++i) { clockMs = 100 + i * 7; logEvent(evlog::LoopGap, 0, static_cast<int16_t>(100 + i)); }
  command("log save"); drainOutput();
  assert(eventLog.boot == 1 && blobHeader(Preferences::blobs["log"]).boot == 1);
  rebootLog();
  assert(eventLog.boot == 2 && eventLog.prevCount == 7 && eventLog.prevBoot == 1 && eventLog.count() == 2);  // PWR + BOOT.
  auto boot = logOf(evlog::Boot);
  assert(boot.size() == 1 && boot[0].a == 2 && boot[0].b == 7);
  std::string prev = logDump("log prev");
  assert(has(prev, "LOG prev ring=192 events=7 lost=0 boot=1 saves=0 fails=0\n") && has(prev, "BOOT boot=1 prev=0\n") && has(prev, "PWR poweron\n"));
  for (int i = 0; i < 5; ++i) assert(has(prev, ("LOG " + std::string(i == 0 ? "   100" : (i == 1 ? "   107" : (i == 2 ? "   114" : (i == 3 ? "   121" : "   128")))) + " ms  LOOPGAP " + std::to_string(100 + i) + " ms\n").c_str()));
  assert(prev.compare(prev.size() - 8, 8, "LOG end\n") == 0 && outputLines(prev).size() == 10);
  std::string now = logDump("log");
  assert(has(now, "BOOT boot=2 prev=7\n") && !has(now, "LOOPGAP") && has(now, "events=2 "));
  assert(eventLog.save(clockMs));  // The new boot's blob replaces the stored one ...
  assert(blobHeader(Preferences::blobs["log"]).boot == 2 && blobHeader(Preferences::blobs["log"]).count == 2);
  const std::string again = logDump("log prev");  // ... but the previous boot stays readable until the next reboot.
  assert(again.substr(again.find('\n')) == prev.substr(prev.find('\n')) && has(again, "boot=1 saves=1 fails=0\n"));  // saves: this boot's.
  rebootLog(); assert(eventLog.boot == 3 && eventLog.prevCount == 2 && eventLog.prevBoot == 2);

  // `log clear` empties the ring, the previous copy and the stored blob.
  command("log clear"); assert(has(drainOutput(), "LOG clear: ok\n"));
  assert(eventLog.total == 0 && eventLog.prevCount == 0 && (Preferences::blobs.count("log") == 0) && Preferences::blobRemoves == 1 && !eventLog.dirty);
  std::string empty = logDump("log prev");
  assert(has(empty, "events=0 ") && occurrences(empty, "LOG ") == 3 && has(empty, "LOG end\n"));
  empty = logDump("log"); assert(has(empty, "events=0 ") && occurrences(empty, "LOG ") == 3);
  eventLog.service(clockMs + 60000, true); assert(Preferences::blobPuts == 0 || (Preferences::blobs.count("log") == 0));  // Clean after clear: no write.
  command("log clear"); assert(has(drainOutput(), "LOG clear: ok\n") && (Preferences::blobs.count("log") == 0));  // Nothing stored: still ok.
  rebootLog(); assert(eventLog.prevCount == 0 && eventLog.boot == 1);
  // Reset history: every boot is recorded at once, even without a saved session, newest reason first.
  reset(); Preferences::resetPuts = 0;
  rebootLog(); rebootLog(); rebootLog();
  assert(Preferences::resetPuts == 3 && eventLog.resets.count == 3 && Preferences::blobPuts == 0);
  assert(eventLog.resets.reason[0] == static_cast<uint8_t>(esp_reset_reason()) && eventLog.resets.reason[3] == 0);
  assert(has(logDump("log"), "LOG resets total=3 newest first: "));
  logEvent(evlog::LoopGap, 0, 9); eventLog.service(clockMs + 100000, true); assert((Preferences::blobs.count("log") != 0));

  // A corrupt blob is ignored (no crash, no previous events, boot counter restarts) while a valid one is accepted.
  reset(); eventLog.begin(); logEvent(evlog::LoopGap, 0, 1); logEvent(evlog::LoopGap, 0, 2);
  assert(eventLog.save(1));
  const std::vector<uint8_t> good = Preferences::blobs["log"];
  assert(good.size() == sizeof(LogHeader) + 4 * sizeof(LogEvent));
  auto sealed = [](std::vector<uint8_t> copy) {  // Recomputes the checksum so only the intended field is wrong.
    const uint32_t check = logChecksum(copy.data(), copy.size());
    std::memcpy(copy.data() + 12, &check, sizeof(check));
    return copy;
  };
  assert(sealed(good) == good);
  std::vector<std::vector<uint8_t>> bad;
  bad.push_back({});
  bad.push_back(std::vector<uint8_t>(good.begin(), good.end() - 1));
  { auto copy = good; copy.push_back(0); bad.push_back(sealed(copy)); }
  { auto copy = good; copy[0] ^= 0xff; bad.push_back(sealed(copy)); }  // Magic.
  { auto copy = good; copy[2] = 9; bad.push_back(sealed(copy)); }       // Version.
  { auto copy = good; copy[3] = 2; bad.push_back(sealed(copy)); }       // Count/length mismatch.
  { auto copy = good; copy[3] = 200; copy.resize(sizeof(LogHeader) + 200 * sizeof(LogEvent)); bad.push_back(sealed(copy)); }
  { auto copy = good; copy[sizeof(LogHeader) + 3] ^= 0x01; bad.push_back(copy); }  // One flipped bit in a record: checksum.
  { auto copy = good; copy[12] ^= 0x01; bad.push_back(copy); }                       // Wrong checksum.
  { auto copy = good; copy[4] ^= 0x01; bad.push_back(copy); }                        // Header field changed, checksum stale.
  { std::vector<uint8_t> noise; for (unsigned i = 0; i < 40; ++i) noise.push_back(static_cast<uint8_t>(i * 37 + 11)); bad.push_back(noise); }
  { std::vector<uint8_t> big2(4000, 0xA5); bad.push_back(big2); }
  { std::vector<uint8_t> v1 = {0x53, 0x4c, 1, 3, 1, 0, 0, 0, 3, 0, 0, 0}; v1.resize(12 + 30); bad.push_back(v1); }  // Old 12-byte layout.
  for (const auto& blobBytes : bad) {
    Preferences::blobs["log"] = blobBytes;
    rebootLog();
    assert(eventLog.prevCount == 0 && eventLog.boot == 1 && logOf(evlog::Boot).size() == 1 && logOf(evlog::Boot)[0].b == 0);
    assert(!eventLog.protectPrev && has(logDump("log prev"), "events=0 "));
  }
  Preferences::blobs["log"] = good; rebootLog();
  assert(eventLog.prevCount == 4 && eventLog.boot == 2 && logOf(evlog::Boot)[0].b == 4);
  { auto copy = good; copy[sizeof(LogHeader) + 3 * sizeof(LogEvent) + 4] = 250; Preferences::blobs["log"] = sealed(copy); rebootLog(); }  // Garbage record content is only printed.
  assert(eventLog.prevCount == 4 && has(logDump("log prev"), "ms  ?\n"));
  Preferences::blobs.clear(); Preferences::failBegin = true; rebootLog(); Preferences::failBegin = false;  // Flash unavailable.
  assert(eventLog.prevCount == 0 && eventLog.boot == 1 && logOf(evlog::Boot).size() == 1);
  // A wrong-type value under the key (e.g. an old 4-byte counter) is ignored too.
  Preferences::blobs["log"] = {1, 2, 3, 4}; rebootLog(); assert(eventLog.prevCount == 0);

  // A failed write leaves the previous (valid) blob untouched: one putBytes, nothing partial.
  reset(); eventLog.begin(); logEvent(evlog::LoopGap, 0, 1); assert(eventLog.save(1));
  const auto stored = Preferences::blobs["log"];
  logEvent(evlog::LoopGap, 0, 2); Preferences::failBlobPut = true; assert(!eventLog.save(2)); Preferences::failBlobPut = false;
  assert(Preferences::blobs["log"] == stored && Preferences::blobPuts == 1);
  rebootLog(); assert(eventLog.prevCount == 3);
}

void eventLogSessionTests() {
  // Panel/battery session: thinned JOGCMD, one-second summaries, quiet save, power loss, then USB `log prev`.
  reset(); fakeResetReason = ESP_RST_BROWNOUT; setup(); fakeResetReason = ESP_RST_POWERON; loop();
  auto pwr = logOf(evlog::Pwr);
  assert(pwr.size() == 1 && pwr[0].tag == ESP_RST_BROWNOUT && pwr[0].a == ESP_RST_BROWNOUT && logOf(evlog::Boot).size() == 1);
  assert(has(logDump("log"), "PWR BROWNOUT\n"));
  for (auto reason : {ESP_RST_POWERON, ESP_RST_USB, ESP_RST_SW}) {
    reset(); fakeResetReason = reason; eventLog.begin(); fakeResetReason = ESP_RST_POWERON;
    assert(logOf(evlog::Pwr).size() == 1 && logOf(evlog::Pwr)[0].tag == reason);
  }
  reset(); logEvent(evlog::Pwr, 200, 200); assert(has(logDump("log"), "PWR ?\n"));  // Unknown reason code.

  // A 10 Hz stream at constant percents logs only the first command, then summaries once per second.
  reset(); setup(); loop();
  const uint32_t start = clockMs;
  jogFor("servojog 40 0", 3500, 100, 5);
  auto jogs = logOf(evlog::Jog);
  assert(jogs.size() == 1 && jogs[0].a == 40 * 256);
  auto sums = logOf(evlog::JogSum);
  assert(sums.size() == 3);  // Windows of about 1 s each (10 commands).
  for (const auto& sum : sums) assert(sum.a == 10 && sum.tag == 100 && sum.b == 100);
  // The in-progress window is flushed when the servo is released, before RELEASE; summaries print readably.
  command("stop all");
  sums = logOf(evlog::JogSum);
  assert(sums.size() == 4 && sums[3].a == 5 && logOf(evlog::Release).size() == 1);
  assert(logOf(evlog::JogSum).back().ms == logOf(evlog::Release)[0].ms);
  const std::string out = logDump("log");
  assert(has(out, "JOGSUM 10 cmds gap min=100 max=100 ms\n"));
  assert(clockMs >= start + 3500);

  // Percent changes of >= 5 points on either axis, gaps over 150 ms, the first all-zero command and sign flips are logged.
  reset(); clockMs = 1000;
  command("servojog 20 0");                          // first: logged
  clockMs += 100; command("servojog 22 0");          // +2: summary only
  clockMs += 100; command("servojog 24 3");          // +4 / +3 vs last logged (20 / 0): summary only
  assert(logOf(evlog::Jog).size() == 1);
  clockMs += 100; command("servojog 25 0");          // +5 vs 20: logged
  assert(logOf(evlog::Jog).size() == 2 && logOf(evlog::Jog)[1].a == 25 * 256);
  clockMs += 100; command("servojog 25 -5");         // fork 0 -> -5: logged
  assert(logOf(evlog::Jog).size() == 3);
  clockMs += 100; command("servojog 25 -3");         // within 5 of -5: not logged
  assert(logOf(evlog::Jog).size() == 3);
  clockMs += 151; command("servojog 25 -3");         // gap 151 > 150: logged
  assert(logOf(evlog::Jog).size() == 4 && logOf(evlog::Jog)[3].b == 151);
  clockMs += 150; command("servojog 25 -3");         // gap exactly 150: not logged
  assert(logOf(evlog::Jog).size() == 4);
  clockMs += 100; command("servojog 0 0");           // first all-zero: logged
  assert(logOf(evlog::Jog).size() == 5 && logOf(evlog::Jog)[4].a == 0);
  clockMs += 100; command("servojog 0 0");           // zero keepalives are not
  clockMs += 100; command("servojog 0 0");
  assert(logOf(evlog::Jog).size() == 5);
  clockMs += 100; command("servojog 4 0");           // small step away from zero: summary only
  assert(logOf(evlog::Jog).size() == 5);
  clockMs += 100; command("servojog 0 0"); assert(logOf(evlog::Jog).size() == 6);  // back to zero: logged
  clockMs += 100; command("servojog -3 0"); clockMs += 100; command("servojog 3 0");  // +-3: the jitter of a stick is not
  assert(logOf(evlog::Jog).size() == 6);
  clockMs += 100; command("servojog -30 0"); assert(logOf(evlog::Jog).size() == 7);
  assert(logOf(evlog::JogRej).empty());
  // Summaries never decide the persistence: they are ordinary events (2 s quiet rule applies).

  // The whole session survives power loss right after the quiet save, and shows up as `log prev` after a cold boot.
  reset(); setup(); loop();
  jogFor("servojog 30 0", 1500, 100, 20);
  command("servojog 0 0");
  const uint32_t releaseAt = clockMs + smoke::SERVO_JOG_IDLE_RELEASE_MS;
  for (clockMs += 20; clockMs < releaseAt; clockMs += 20) loop();
  assert(anyServoActive());
  for (; clockMs < 7000; clockMs += 20) loop();  // Idle release is followed by the quiet save.
  assert(!anyServoActive());
  assert(Preferences::blobPuts == 1);
  assert(!eventLog.dirty);
  const uint32_t savedTotal = eventLog.total;
  const std::vector<uint8_t> flash = Preferences::blobs["log"];  // Power is cut here: only this survives.
  rebootLog();
  assert(Preferences::blobs["log"] == flash && eventLog.prevCount == savedTotal && eventLog.boot == 2 && eventLog.protectPrev);
  std::string prevDump = logDump("log prev");
  assert(has(prevDump, "PWR poweron\n") && has(prevDump, "JOGCMD b=30 f=0") && has(prevDump, "JOGSUM ") && has(prevDump, "RELEASE bucket idle"));
  assert(occurrences(prevDump, "LOG ") == savedTotal + 3);
  // The booted-up session must not overwrite the stored one before it did real work (USB reconnect, serial-monitor resets).
  for (clockMs = 100000; clockMs < 130000; clockMs += 1000) loop();
  assert(Preferences::blobs["log"] == flash && Preferences::blobPuts == 1);
  rebootLog(); assert(eventLog.prevCount == savedTotal && eventLog.boot == 2);  // Still the first session; counter advances only when saved.
  assert(logDump("log prev") .find("JOGCMD b=30 f=0") != std::string::npos);
  // Once the new session did something (a jog) it saves normally and replaces the old one.
  command("servojog 10 0"); assert(!eventLog.protectPrev);
  command("stop all");
  for (clockMs += 20; clockMs < 140000; clockMs += 20) loop();
  assert(Preferences::blobPuts == 2 && Preferences::blobs["log"] != flash && blobHeader(Preferences::blobs["log"]).boot == 2);
  // Explicit `log clear` lifts the protection.
  Preferences::blobs["log"] = flash; rebootLog(); assert(eventLog.protectPrev);
  command("log clear"); assert(!eventLog.protectPrev && (Preferences::blobs.count("log") == 0));
}

void eventLogTests() {
  eventLogRingTests();
  eventLogJogTests();
  eventLogPersistTests();
  eventLogSessionTests();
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
  bleCommand("hotspot on"); assert(hotspotRequested && hotspotActive && !anyServoActive()); stopped();

  // While the jog holds a settled position inside the idle interval, link loss, a stop request
  // and a monitor transition still release at once.
  reset(); setup(); loop();
  bleCommand("servojog 50 50"); clockMs = 400; bleCommand("servojog 0 0"); clockMs = 700; loop();
  assert(bucketServo.isJogging() && forkServo.isJogging() && bleMotionActive && pinAttached[kBucketPin]);
  ble_console::testInbox.endSession(); ble_console::testInbox.beginSession();
  loop(); stopped(); assert(!bleMotionActive);
  bleCommand("servojog 50 0"); clockMs = 1100; bleCommand("servojog 0 0"); clockMs = 1400; loop(); assert(bucketServo.isJogging());
  ble_console::testInbox.requestStop(); loop(); stopped();
  reset(); setup(); loop();
  bleCommand("servojog 50 0"); clockMs = 400; bleCommand("servojog 0 0"); clockMs = 700; loop(); assert(bucketServo.isJogging() && bleMotionActive);
  bleCommand("hotspot on"); assert(hotspotRequested && hotspotActive && !anyServoActive()); stopped();
  // A BLE jog's 200 ms `servojog 0 0` keepalive extends the configured idle deadline.
  reset(); setup(); loop();
  bleCommand("servojog 50 0");
  for (clockMs = 200; clockMs <= 6000; clockMs += 200) { bleCommand("servojog 0 0"); loop(); assert(bucketServo.isJogging() && bleMotionActive); }
  clockMs = 6000 + smoke::SERVO_JOG_IDLE_RELEASE_MS - 1; loop(); assert(bucketServo.isJogging());
  clockMs = 6000 + smoke::SERVO_JOG_IDLE_RELEASE_MS; loop(); stopped(); assert(!bleMotionActive);
}

void eventLogBleTests() {
  // Link transitions: connect/auth, parameter changes (interval 1.25 ms, supervision 10 ms units) and disconnects.
  reset(); setup(); loop();
  auto links = logOf(evlog::Link);
  assert(links.size() == 1 && links[0].tag == 3 && links[0].a == 24 && links[0].b == 600);
  loop(); assert(logOf(evlog::Link).size() == 1);  // Unchanged: nothing logged.
  ble_console::testAuthenticated = false; clockMs += 10; loop();
  links = logOf(evlog::Link); assert(links.size() == 2 && links[1].tag == 1);
  ble_console::testAuthenticated = true; ble_console::testInterval = 12; ble_console::testSupervision = 400; clockMs += 10; loop();
  links = logOf(evlog::Link); assert(links.size() == 3 && links[2].tag == 3 && links[2].a == 12 && links[2].b == 400);
  ble_console::testEnabled = false; ble_console::testDisconnectReason = 19; clockMs += 10; loop();
  assert(logOf(evlog::LinkDown).size() == 1 && logOf(evlog::LinkDown)[0].a == 19 && logOf(evlog::LinkDown)[0].tag == 0);
  const std::string out = logDump("log");
  assert(has(out, "LINK auth=1 itvl=30000 us sup=6000 ms\n") && has(out, "LINK auth=0 itvl=30000 us sup=6000 ms\n"));
  assert(has(out, "LINK auth=1 itvl=15000 us sup=4000 ms\n") && has(out, "LINK down reason=19\n"));

  // JOGCMD carries the time the command waited in the inbox; stale and refused commands show up as BLEDROP.
  ble_console::Command queued{};
  std::snprintf(queued.text, sizeof(queued.text), "servojog 40 0");
  reset(); setup(); loop();
  assert(ble_console::testInbox.enqueue(queued, 0)); clockMs = 120; loop();
  auto jogs = logOf(evlog::Jog);
  assert(jogs.size() == 1 && jogs[0].tag == 120 && jogs[0].a == 40 * 256 && logOf(evlog::BleDrop).empty());
  reset(); setup(); loop();
  assert(ble_console::testInbox.enqueue(queued, 0)); clockMs = 250; loop();  // Older than MaxAgeMs: dropped silently.
  assert(logOf(evlog::Jog).empty() && ble_console::inboxCounters().stale == 1 && !anyServoActive());
  bleCommand("servojog 40 0");
  auto drops = logOf(evlog::BleDrop);
  assert(drops.size() == 1 && drops[0].tag == 2 && drops[0].a == 0 && drops[0].b == 1);
  assert(logOf(evlog::Jog).size() == 1 && logOf(evlog::Jog)[0].tag == 0);
  bleCommand("servojog 40 0"); assert(logOf(evlog::BleDrop).size() == 1);  // Nothing new lost.
  reset(); setup(); loop();
  assert(ble_console::testInbox.enqueue(queued, 0) && !ble_console::testInbox.enqueue(queued, 0));  // One-slot inbox: second refused.
  loop();
  drops = logOf(evlog::BleDrop);
  assert(drops.size() == 1 && drops[0].tag == 1 && drops[0].a == 1 && drops[0].b == 0 && logOf(evlog::Jog).size() == 1);
  // A non-BLE command does not consume or report the inbox counters.
  reset(); setup(); loop(); command("servojog 10 0");
  assert(logOf(evlog::Jog)[0].tag == evlog::NotBle && logOf(evlog::BleDrop).empty());

  // Release reasons that only exist over BLE, and the stop source.
  reset(); setup(); loop();
  bleCommand("servojog 50 50"); bleCommand("stop all");
  assert(releaseCause(0) == evlog::Stop && releaseCause(1) == evlog::Stop);
  assert(logOf(evlog::StopAll).size() == 1 && logOf(evlog::StopAll)[0].tag == 2 && logOf(evlog::StopAll)[0].a == 1);
  reset(); setup(); loop();
  bleCommand("servojog 50 50");
  ble_console::testInbox.endSession(); ble_console::testInbox.beginSession(); loop();
  assert(releaseCause(0) == evlog::LinkLost && releaseCause(1) == evlog::LinkLost);
  reset(); setup(); loop();
  bleCommand("servojog 50 0"); ble_console::testInbox.requestStop(); loop();
  assert(releaseCause(0) == evlog::Stop && logOf(evlog::StopAll).size() == 1 && logOf(evlog::StopAll)[0].tag == 2);
  reset(); setup(); loop();
  bleCommand("servojog 50 0"); bleCommand("hotspot on");
  assert(releaseCause(0) == evlog::MonitorMode && logOf(evlog::Release).size() == 1);
  reset(); setup(); loop();
  WiFi.failApStart = true;
  bleCommand("hotspot on");  // A failed AP startup keeps motion blocked until ready/off.
  bleCommand("servojog 10 0");
  assert(logOf(evlog::JogRej).size() == 1 && logOf(evlog::JogRej)[0].tag == evlog::Monitor && logOf(evlog::JogRej)[0].a == 10);

  // `log` over BLE: paced at 8 ms per line by loop(), complete, and idle-time autosave still works afterwards.
  reset(); setup(); loop();
  for (int i = 0; i < 40; ++i) logEvent(evlog::LoopGap, 0, static_cast<int16_t>(i));
  drainOutput(); bleCommand("log");
  for (int pass = 0; pass < 400 && eventLog.dumping; ++pass) { clockMs += 8; loop(); }
  assert(!eventLog.dumping);
  const std::string dump = drainOutput();
  assert(occurrences(dump, "LOOPGAP ") == 40 && has(dump, "LOG end\n") && !has(dump, "truncated"));
  clockMs += 20000; loop(); loop(); assert(Preferences::blobPuts == 1);
}
#endif

int main() {
#ifdef MINI_SKIDI_BLE_CONSOLE
  hotspotTests();
  std::cout << "PASS: BLE service hotspot, WiFi/UDP/TCP lifecycle, radio-off retry and OTA interlock\n";
  bleJogTests();
  eventLogTests();
  eventLogBleTests();
  std::cout << "PASS: BLE servojog link-loss, stop and monitor-transition release, event log\n";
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
  assert(clockMs == 0 && WiFi.apBegins == 0 && !wirelessReady);
  command("hotspot on"); serviceNetwork();
  assert(wirelessReady && WiFi.powerSets == 1 && WiFi.txPower == 34 && WiFi.begins == 0);
  input("motor left forward\r"); assert(leftMotor.isActive());
  const auto otaWhilePowered = ArduinoOTA.handles;
  clockMs = 50; loop(); assert(ArduinoOTA.handles == otaWhilePowered);
  clockMs = 500; loop(); stopped(); assert(ArduinoOTA.handles > otaWhilePowered);
  ArduinoOTA.start(); assert(otaInProgress); command("motor right forward"); stopped();
  ArduinoOTA.error(1); assert(!otaInProgress); stopped();
  telnetConnected = telnetClient.online = true;
  command("motor right forward");
  telnetInput.length = 5;
  Serial.feed("motor arm up\n");
  const auto startsBeforeLoss = attachCalls;
  WiFi.AP.running = false;
  loop(); assert(!wirelessReady && !telnetConnected && !telnetClient.online);
  stopped(); assert(attachCalls == startsBeforeLoss && telnetInput.length == 0);
  assert(telnetServer.ends == 1 && ArduinoOTA.ends == 1);
  const auto disconnectedAt = wifiStartedAtMs;
  clockMs = disconnectedAt + smoke::WIFI_RETRY_INTERVAL_MS - 1;
  loop(); assert(WiFi.apBegins == 1);
  clockMs = disconnectedAt + smoke::WIFI_RETRY_INTERVAL_MS;
  loop(); assert(WiFi.apBegins == 2 && WiFi.begins == 0);
  assert(wirelessReady && telnetServer.begins == 2 && ArduinoOTA.begins == 2); stopped();
  for (int i = 0; i < 40; ++i) Console.flush();
  assert(Serial.output.find(smoke::SERVICE_AP_PASSWORD) == std::string::npos);

  reset(); WiFi.AP.running = true; WiFi.modeValue = WIFI_AP; wirelessReady = true; telnetConnected = true; telnetClient.online = true;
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
  assert(bucketServo.isActive() && pinDuty[kBucketPin] == 1229 && !allOutputsReleased());
  assert(pinFrequency[kBucketPin] == 50 && pinResolution[kBucketPin] == 14);
  command("motor left forward"); command("servo fork 90"); command("servo bucket 120");
  assert(attachCalls == 2 && leftMotor.isActive() && !forkServo.isActive());
  clockMs = 999; serviceSafety(); assert(bucketServo.isActive());
  clockMs = 1000; serviceSafety(); stopped(); assert(allOutputsReleased());
  clockMs = 1999; command("servo bucket 120"); stopped();
  clockMs = 2000; command("servo bucket 120"); assert(pinDuty[kBucketPin] == 1229);
  clockMs = 2250; serviceSafety(); assert(pinDuty[kBucketPin] == 1297); // 105deg / 1583us.
  clockMs = 2500; serviceSafety(); assert(pinDuty[kBucketPin] == 1365); // 120deg / 1666us.
  command("stop all"); stopped();
  command("servo fork 60"); assert(pinDuty[kForkPin] == 1092); // First target directly:1333us.
  otaInProgress = true; command("servo fork off"); stopped(); // Release is always available.
  command("servo bucket 90"); stopped(); otaInProgress = false;
  reset(); command("motor left forward"); assert(leftMotor.isActive());
  assert(pinFrequency[5] == 20000 && pinResolution[5] == 8);
  const auto beforeServoStart = attachCalls; command("servo fork 90");
  assert(attachCalls == beforeServoStart + 1 && leftMotor.isActive() && forkServo.isActive());
  command("stop all"); stopped();

  reset(); clockMs = UINT32_MAX - 499; command("servo fork 90");
  clockMs = 0; serviceSafety(); assert(forkServo.isActive());
  clockMs = 500; serviceSafety(); stopped();
  reset(); command("servo bucket 90"); faultPinValue = LOW;
  input("servo fork 90\n"); stopped(); assert(attachCalls == 1);
  reset(); setup(); command("hotspot on"); serviceNetwork();
  command("servo bucket 90"); ArduinoOTA.start(); stopped();
  command("servo fork 90"); stopped(); ArduinoOTA.error(1); stopped();
  reset(); WiFi.AP.running = true; WiFi.modeValue = WIFI_AP; wirelessReady = telnetConnected = telnetClient.online = true;
  telnetClient.feed("servo fork 90\r"); serviceTelnet(); assert(forkServo.isActive());
  telnetClient.online = false; serviceTelnet(); stopped();
  reset(); WiFi.AP.running = true; WiFi.modeValue = WIFI_AP; wirelessReady = true;
  command("servo bucket 90"); WiFi.AP.running = false;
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
  command("servo fork off"); assert(pinDuty[kForkPin] == 1229 && !allOutputsReleased());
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
    setup(); command("hotspot on"); serviceNetwork();
    for (int i = 0; i < 40; ++i) Console.flush();
    assert(Serial.output.find("ERROR WiFi TX power") != std::string::npos);
    assert(Serial.output.find("actual=78 quarter-dBm") != std::string::npos);
    stopped();
  }
  // BLE shares the parser but keeps powered pulses independent of the link timeout.
  for (const char* frame : {"motor left forward 20 501", "motor arm up 20 1000", "level right forward 500"}) {
    reset(); command(frame, ConsoleSource::Ble); stopped(); assert(attachCalls == 0);
  }
  for (const char* frame : {"motor left forward 20 500", "motor arm up", "servo bucket 90"}) {  // servojog hold timing is covered in servoJogTests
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
  driveJogTests();
  servoJogEasingTests();
  servoCalTests();
  eventLogTests();
  std::cout << "PASS: real firmware parser, ramp/deadlines, drivejog mapping/deadman/reversal/stops, servojog easing/deadman/hold/limits, servocal calibration and persistence, event log, cooldown, fault/LEDC failures, WiFi/OTA/TCP, BLE inbox/pulse limits and unauthenticated-link watchdog\n";
#endif
}
