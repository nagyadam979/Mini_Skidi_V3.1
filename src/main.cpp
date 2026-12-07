#include <Arduino.h>
#include <ArduinoOTA.h>
#include <NetworkClient.h>
#include <WiFi.h>
#if __has_include(<Preferences.h>)  // The host tests supply a stub through platform_stubs.hpp.
#include <Preferences.h>
#endif
#include <driver/gpio.h>
#include <esp_arduino_version.h>
#include <lwip/sockets.h>

#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ble_console.hpp"
#include "smoke_config.hpp"
#include "diagnostics.hpp"

static_assert(smoke::SERVO_JOG_HOLD_MS <= ble_console::MotionLimitMs,
              "a BLE servo jog rate must expire within the BLE motion limit (the held position may stay longer)");

namespace {

diagnostic::Log Diagnostics;

NetworkServer telnetServer(smoke::TELNET_PORT);
NetworkClient telnetClient;

// Bounded diagnostic queue. Flush only short nonblocking transport writes;
// a stalled reader may lose logs, but cannot hold up the motor deadlines.
class MirroredConsole {
 public:
  bool idle() const { return length_ == 0; }  // Everything accepted so far has reached the sinks.
  void println() { append("\n"); }
  void println(const char* text) { Diagnostics.console(text); append(text); append("\n"); }
  void printf(const char* format, ...) {
    char buffer[256];
    va_list arguments;
    va_start(arguments, format);
    const int written = std::vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    if (written >= 0) {
      Diagnostics.console(buffer);
      if (static_cast<size_t>(written) >= sizeof(buffer)) Diagnostics.consoleDrop(static_cast<size_t>(written) - sizeof(buffer) + 1);
      append(buffer);
    }
  }
  void flush() {
    if (length_ == 0) return;
    const int available = Serial.availableForWrite();
    const size_t serialFree = available > 0 ? static_cast<size_t>(available) : 0;
    const size_t serialPending = length_ - serialOffset_;
    size_t count = serialPending < serialFree ? serialPending : serialFree;
    if (count > 128) count = 128;
    if (count > 0) {
      const size_t written = Serial.write(reinterpret_cast<const uint8_t*>(buffer_ + serialOffset_), count);
      if (written == 0) Diagnostics.consoleTransportDrop(false, serialPending);
      serialOffset_ = written > 0 ? serialOffset_ + written : length_;
    } else if (serialPending > 0) {
      Diagnostics.consoleTransportDrop(false, serialPending);
      serialOffset_ = length_;  // Drop diagnostics for a stalled/absent USB reader.
    }
    if (telnetClient && telnetClient.connected()) {
      const size_t pending = length_ - tcpOffset_;
      count = pending > 128 ? 128 : pending;
      if (count > 0) {
        const int written = ::send(telnetClient.fd(), buffer_ + tcpOffset_, count, MSG_DONTWAIT);
        if (written <= 0) Diagnostics.consoleTransportDrop(true, pending);
        tcpOffset_ = written > 0 ? tcpOffset_ + static_cast<size_t>(written) : length_;
        // Drop backpressured TCP diagnostics; this sink must not stall USB logs.
      }
    } else {
      tcpOffset_ = length_;
    }
    if (serialOffset_ == length_ && tcpOffset_ == length_) {
      length_ = serialOffset_ = tcpOffset_ = 0;
      if (dropped_) {
        dropped_ = false;
        append("LOG: output truncated\n");
      }
    }
  }

 private:
  void append(const char* text) {
    const size_t incoming = std::strlen(text);
#ifdef MINI_SKIDI_BLE_CONSOLE
    ble_console::append(text, incoming);
#endif
    const size_t free = sizeof(buffer_) - 1 - length_;
    const size_t count = incoming < free ? incoming : free;
    std::memcpy(buffer_ + length_, text, count);
    length_ += count;
    dropped_ |= count != incoming;
    if (count != incoming) Diagnostics.consoleDrop(incoming - count);
  }
  char buffer_[4096] = {};
  size_t length_ = 0;
  size_t serialOffset_ = 0;
  size_t tcpOffset_ = 0;
  bool dropped_ = false;
};

MirroredConsole Console;

// ---- Event log: 10-byte records in a RAM ring, newest copied to flash only while everything is idle.
// logEvent() allocates and prints nothing, so it is safe in the servo hot paths. Readout: `log`.
namespace evlog {
enum Code : uint8_t { Boot = 1, Jog, JogRej, Engage, Release, Summary, Deadman, Limit, Rate0, Link, LinkDown,
                      StopAll, LoopGap, BleDrop, CmdDrop, JogSum, Pwr, CodeCount };
enum Reject : uint8_t { Argc = 1, Value, Monitor, WiFiLost, Ledc, Ota, Fault, Motor, Busy, Fail };
enum Cause : uint8_t { Idle = 1, Stop, LinkLost, Off, MonitorMode, FaultStop, MotorTake, Other };
constexpr uint8_t NotBle = 255;  // JOGCMD tag when the command did not come over BLE.
constexpr uint16_t Magic = 0x4c53, Version = 2;  // Version 2: 16-byte header with checksum.
}  // namespace evlog

struct __attribute__((packed)) LogEvent { uint32_t ms; uint8_t code, tag; int16_t a, b; };
struct __attribute__((packed)) LogHeader { uint16_t magic; uint8_t version, count; uint32_t boot, total, check; };
static_assert(sizeof(LogEvent) == 10 && sizeof(LogHeader) == 16);

// FNV-1a over the whole blob except the checksum field itself (bytes 12..15).
uint32_t logChecksum(const uint8_t* data, size_t length) {
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < length; ++i) if (i < 12 || i >= 16) hash = (hash ^ data[i]) * 16777619u;
  return hash;
}

inline int16_t sat16(uint32_t value) { return static_cast<int16_t>(value > 32767U ? 32767U : value); }
inline uint8_t sat8(uint32_t value) { return static_cast<uint8_t>(value > 255U ? 255U : value); }

struct __attribute__((packed)) ResetHistory { uint32_t count; uint8_t reason[8]; };  // reason[0] = newest.

struct EventLog {
  static constexpr uint32_t Ring = smoke::SERVO_LOG_RING_EVENTS, Persist = smoke::SERVO_LOG_PERSIST_EVENTS;
  static constexpr size_t BlobMax = sizeof(LogHeader) + Persist * sizeof(LogEvent);

  LogEvent ring[Ring] = {};
  uint8_t prev[BlobMax] = {};  // Previous boot's stored blob (header + records), valid when prevCount > 0.
  uint32_t total = 0, boot = 0, prevCount = 0, prevBoot = 0, prevTotal = 0;
  uint32_t lastEventMs = 0, lastSaveMs = 0, saves = 0, saveFails = 0;
  ResetHistory resets{};  // Boot count and last 8 reset reasons, persisted at every boot (NVS "rst").
  bool dirty = false, haveSaved = false, protectPrev = false;  // protectPrev: no autosave until this boot did real work.
  // Jog gap, loop gap, BLE link and inbox counter baselines.
  uint32_t lastJogMs = 0, lastLoopMs = 0, lastPollMs = 0, cmdDrops = 0;
  bool haveJog = false, haveLoop = false, polled = false, prevZero = true;
  // Thinned JOGCMD: the last logged percents, and the running one-second summary.
  int8_t lastBucket = 0, lastFork = 0;
  uint16_t sumCount = 0, sumMin = 65535, sumMax = 0;
  uint32_t sumStartMs = 0;
  uint8_t linkState = 0;
  uint16_t linkInterval = 0, linkSupervision = 0;
#ifdef MINI_SKIDI_BLE_CONSOLE
  ble_console::InboxCounters seen{};
#endif
  // `log` readout state machine: one line per paced loop pass.
  bool dumping = false, dumpPrev = false, dumpFromBle = false;
  uint32_t dumpSeq = 0, dumpEnd = 0, dumpMs = 0;

  uint32_t count() const { return total < Ring ? total : Ring; }
  uint32_t lost() const { return total - count(); }
  const LogEvent& at(uint32_t seq) const { return ring[seq % Ring]; }
  LogEvent prevAt(uint32_t index) const {
    LogEvent event;
    std::memcpy(&event, prev + sizeof(LogHeader) + index * sizeof(LogEvent), sizeof(event));
    return event;
  }

  void add(uint8_t code, uint8_t tag, int16_t a, int16_t b) {
    const uint32_t now = millis();
    ring[total % Ring] = LogEvent{now, code, tag, a, b};
    ++total;
    lastEventMs = now;
    dirty = true;
    if (code == evlog::Jog || code == evlog::Engage || code == evlog::JogRej) protectPrev = false;
  }

  // Loads the previous boot's blob (ignored unless magic, version and length agree) and logs BOOT.
  void begin() {
    Preferences store;
    boot = 1;
    const uint8_t reason = static_cast<uint8_t>(esp_reset_reason());
    if (store.begin("skidilog", false)) {
      // Reset history, written on every boot so reboots without a saved session stay visible.
      if (store.getBytes("rst", &resets, sizeof(resets)) != sizeof(resets)) resets = ResetHistory{};
      std::memmove(resets.reason + 1, resets.reason, sizeof(resets.reason) - 1);
      resets.reason[0] = reason;
      ++resets.count;
      store.putBytes("rst", &resets, sizeof(resets));
      const size_t length = store.getBytesLength("log");
      LogHeader header{};
      if (length >= sizeof(header) && length <= BlobMax && store.getBytes("log", prev, length) == length) {
        std::memcpy(&header, prev, sizeof(header));
        if (header.magic == evlog::Magic && header.version == evlog::Version && header.count <= Persist &&
            length == sizeof(header) + header.count * sizeof(LogEvent) && header.check == logChecksum(prev, length)) {
          prevCount = header.count; prevBoot = header.boot; prevTotal = header.total;
          boot = header.boot + 1;  // The counter survives as long as a blob exists.
          protectPrev = true;      // Keep the stored session until this boot has something new to say.
        }
      }
      store.end();
    }
    add(evlog::Pwr, reason, reason, 0);
    add(evlog::Boot, reason, sat16(boot), sat16(prevCount));
  }

  // Gap since the previous servojog was processed; the first one after boot reports 65535 (saturated).
  int16_t jogGap(uint32_t now) {
    const uint32_t gap = now - lastJogMs;
    const bool first = !haveJog;
    lastJogMs = now; haveJog = true;
    return static_cast<int16_t>(first || gap > 65535U ? 65535U : gap);
  }

  // Thinned JOGCMD policy: log the first command, a change of >= 5 points on either axis, a gap over 150 ms or the
  // first all-zero command; everything else only feeds the one-second summary (count, min/max gap).
  bool jogWorthLogging(int bucket, int fork, int16_t gap) {
    const uint16_t g = static_cast<uint16_t>(gap);
    const bool first = g == 65535 || !haveJog, zero = bucket == 0 && fork == 0;
    const bool log = first || g > 150 || std::abs(bucket - lastBucket) >= 5 || std::abs(fork - lastFork) >= 5 || (zero && !prevZero);
    prevZero = zero;
    if (log) { lastBucket = static_cast<int8_t>(bucket); lastFork = static_cast<int8_t>(fork); }
    return log;
  }
  void flushJogSum() {
    if (sumCount) add(evlog::JogSum, sat8(sumMin == 65535 ? 0 : sumMin), sat16(sumCount), sat16(sumMax));
    sumCount = sumMax = 0; sumMin = 65535;
  }
  void jogSummary(uint32_t now, uint16_t gap) {
    if (sumCount && now - sumStartMs >= 1000) flushJogSum();
    if (!sumCount) sumStartMs = now;
    ++sumCount;
    if (gap != 65535) { if (gap > sumMax) sumMax = gap; if (gap < sumMin) sumMin = gap; }
  }

  // Only while an output is engaged: an idle-time gap is not evidence and must not wake the flash writer.
  void loopEntered(uint32_t now, bool engaged) {
    if (haveLoop && engaged && now - lastLoopMs > smoke::SERVO_LOG_LOOP_GAP_MS) add(evlog::LoopGap, 0, sat16(now - lastLoopMs), 0);
    lastLoopMs = now; haveLoop = true;
  }

  // Quiet-time persistence: called only with every output released. Never writes while engaged.
  void service(uint32_t now, bool quiet) {
    if (!dirty || !quiet || protectPrev || now - lastEventMs < smoke::SERVO_LOG_SAVE_QUIET_MS) return;
    if (haveSaved && now - lastSaveMs < smoke::SERVO_LOG_SAVE_MIN_INTERVAL_MS) return;  // Also paces retries.
    save(now);
  }

  bool save(uint32_t now) {
    const uint32_t keep = count() < Persist ? count() : Persist;
    uint8_t blob[BlobMax];
    LogHeader header{evlog::Magic, static_cast<uint8_t>(evlog::Version), static_cast<uint8_t>(keep), boot, total, 0};
    std::memcpy(blob, &header, sizeof(header));
    const uint32_t first = (total - keep) % Ring, head = keep < Ring - first ? keep : Ring - first;  // Ring wraps once at most.
    std::memcpy(blob + sizeof(header), ring + first, head * sizeof(LogEvent));
    std::memcpy(blob + sizeof(header) + head * sizeof(LogEvent), ring, (keep - head) * sizeof(LogEvent));
    const size_t length = sizeof(header) + keep * sizeof(LogEvent);
    header.check = logChecksum(blob, length);
    std::memcpy(blob, &header, sizeof(header));
    Preferences store;
    bool ok = store.begin("skidilog", false);
    ok = ok && store.putBytes("log", blob, length) == length;
    store.end();
    lastSaveMs = now; haveSaved = true;
    if (ok) { dirty = false; ++saves; } else ++saveFails;
    haveLoop = false;  // The flash write itself must not show up as a loop stall.
    return ok;
  }

  // Empties the ring and the stored blob (and the previous-boot copy); the boot counter is kept.
  bool clear() {
    total = prevCount = prevTotal = 0;
    dirty = dumping = protectPrev = false;
    Preferences store;
    const bool ok = store.begin("skidilog", false) && (store.remove("log") || store.getBytesLength("log") == 0);
    store.end();
    return ok;
  }

#ifdef MINI_SKIDI_BLE_CONSOLE
  // Logs link transitions and connection parameter changes (interval in 1.25 ms, supervision in 10 ms units).
  void pollLink(uint32_t now) {
    if (polled && now - lastPollMs < 5) return;
    polled = true; lastPollMs = now;
    const auto ble = ble_console::status();
    const uint8_t state = static_cast<uint8_t>((ble.connected ? 1 : 0) | (ble.authenticated ? 2 : 0));
    const uint16_t interval = ble.connected ? ble.intervalUnits : 0, supervision = ble.connected ? ble.supervisionUnits : 0;
    if (state == linkState && interval == linkInterval && supervision == linkSupervision) return;
    linkState = state; linkInterval = interval; linkSupervision = supervision;
    if (ble.connected) add(evlog::Link, state, static_cast<int16_t>(interval), static_cast<int16_t>(supervision));
    else add(evlog::LinkDown, state, static_cast<int16_t>(ble.diagnostics.disconnectReason), 0);
  }

  // Called when a servojog from BLE is processed: logs the inbox losses since the last such command and
  // returns the command's queue wait (ms) for the JOGCMD tag.
  uint8_t noteInbox(const ble_console::InboxCounters& now) {
    // refused = busy + stopBlocked; late = stale + unauth (both ways the command never reached a handler).
    const uint32_t refused = now.busy - seen.busy + now.stopBlocked - seen.stopBlocked,
                   late = now.stale - seen.stale + now.unauth - seen.unauth;
    if (refused | late) add(evlog::BleDrop, sat8(now.enqueued - seen.enqueued), sat16(refused), sat16(late));
    seen = now;
    return static_cast<uint8_t>(now.lastAgeMs > 254 ? 254 : now.lastAgeMs);
  }
#endif
};

EventLog eventLog;
uint8_t stopCause = evlog::Other;    // Why the next InteractiveServo::stop() releases; see CauseScope.
uint8_t guardReason = evlog::Fault;  // Why actuatorStartAllowed() last refused.

inline void logEvent(uint8_t code, uint8_t tag = 0, int16_t a = 0, int16_t b = 0) { eventLog.add(code, tag, a, b); }

struct CauseScope {
  explicit CauseScope(uint8_t cause) : saved_(stopCause) { stopCause = cause; }
  ~CauseScope() { stopCause = saved_; }
  CauseScope(const CauseScope&) = delete;
  CauseScope& operator=(const CauseScope&) = delete;
 private:
  uint8_t saved_;
};

bool ledcFailureLatched = false;

// LEDC register readback proves only the peripheral's configuration. ledc_set_pin
// leaves the pad input buffer disabled, so re-enable it and read GPIO.in to learn
// what the pin actually carries. gpio_input_enable touches only the IO_MUX input
// bit; the LEDC output routing and output enable stay untouched.
void enablePadReadback(const uint8_t pin) {
  gpio_input_enable(static_cast<gpio_num_t>(pin));
}

// Arduino pinMode(pin, OUTPUT) already maps to GPIO_MODE_INPUT_OUTPUT, so a pin
// driven by digitalWrite reads back without extra setup.
int padLevel(const uint8_t pin) {
  return gpio_get_level(static_cast<gpio_num_t>(pin)) != 0 ? 1 : 0;
}

enum class Direction : uint8_t {
  Forward,
  Reverse,
};

class InteractiveMotor {
 public:
  InteractiveMotor(const char* name, const char* forwardName, const char* reverseName,
                   const uint8_t in1, const uint8_t in2, const bool inverted,
                   const uint16_t rampMs)
      : name_(name),
        forwardName_(forwardName),
        reverseName_(reverseName),
        in1_(in1),
        in2_(in2),
        activePin_(in1),
        inactivePin_(in2),
        inverted_(inverted), rampMs_(rampMs) {}

  void beginSafe() {
    pinMode(in1_, OUTPUT);
    pinMode(in2_, OUTPUT);
    digitalWrite(in1_, LOW);
    digitalWrite(in2_, LOW);
  }

  // staticLevel drives the active input with plain digitalWrite instead of LEDC:
  // a meter-readable DC level that also rules out the LEDC channel/timer/routing.
  bool start(const Direction requestedDirection, const uint8_t targetDuty,
             const uint32_t durationMs, const uint32_t nowMs,
             const bool staticLevel = false, const bool joystick = false) {
    if (ledcFailureLatched || active_ ||
        (!joystick && hasStopped_ && static_cast<uint32_t>(nowMs - stoppedAtMs_) <
                            smoke::MOTOR_REST_MS)) {
      Console.printf("Command rejected: %s busy, cooling down, or LEDC fault latched\n", name_);
      return false;
    }
    if (!stop()) {
      Console.printf("ERROR %s: previous PWM could not be detached; command refused\n",
                     name_);
      return false;
    }

    const Direction electricalDirection =
        inverted_ ? opposite(requestedDirection) : requestedDirection;
    const uint8_t activePin =
        electricalDirection == Direction::Forward ? in1_ : in2_;
    const uint8_t inactivePin = activePin == in1_ ? in2_ : in1_;
    activePin_ = activePin;
    inactivePin_ = inactivePin;
    staticLevel_ = staticLevel;

    digitalWrite(in1_, LOW);
    digitalWrite(in2_, LOW);
    delayMicroseconds(smoke::DIRECTION_DEADTIME_US);
    digitalWrite(inactivePin, LOW);

    if (staticLevel) {
      digitalWrite(activePin, HIGH);
    } else {
      if (!ledcAttach(activePin, smoke::PWM_FREQUENCY_HZ,
                      smoke::PWM_RESOLUTION_BITS)) {
        forcePinsLow();
        ledcFailureLatched = true;
        Console.printf("ERROR %s: ledcAttach(GPIO%u) failed; reset required\n", name_, activePin);
        return false;
      }

      pwmAttached_ = true;
      enablePadReadback(activePin);
      if (!ledcWrite(activePin_, 0)) {
        ledcFailureLatched = true;
        stop();
        Console.printf("ERROR %s: initial ledcWrite(GPIO%u, 0) failed; reset required\n", name_,
                       activePin_);
        return false;
      }
    }

    active_ = true;
    requestedDirection_ = requestedDirection;
    targetDuty_ = staticLevel ? smoke::PWM_MAX_DUTY : targetDuty;
    currentDuty_ = staticLevel ? smoke::PWM_MAX_DUTY : 0;
    rampStartDuty_ = currentDuty_;
    rampStartedAtMs_ = nowMs;
    startedAtMs_ = nowMs;
    durationMs_ = durationMs;
    lastTargetDuty_ = targetDuty_;
    targetSampled_ = staticLevel;
    targetSamplePending_ = false;
    sampleRegisters("start");

    Console.printf("MOTOR %s %s: mode=%s target=%u/255, timeout=%lu ms%s\n", name_,
                   directionName(requestedDirection), staticLevel ? "level" : "pwm",
                   targetDuty_, static_cast<unsigned long>(durationMs),
                   inverted_ ? ", direction inverted" : "");
    return true;
  }

  bool update(const uint32_t nowMs) {
    if (!active_) {
      return true;
    }

    const uint32_t elapsed = static_cast<uint32_t>(nowMs - startedAtMs_);
    if (elapsed >= durationMs_) {
      const bool ok = stop();
      Console.printf("STOP %s: timeout%s\n", name_, ok ? "" : " FAILED; reset required");
      return ok;
    }
    if (staticLevel_) return true;  // Nothing to ramp; the pad is held by digitalWrite.
    // LEDC duty becomes visible on a later PWM cycle; never wait in the safety loop.
    if (targetSamplePending_ && static_cast<uint32_t>(nowMs - targetWrittenAtMs_) >= 1) {
      targetSamplePending_ = false;
      targetSampled_ = true;
      sampleRegisters("target");
    }
    const uint32_t rampElapsed = static_cast<uint32_t>(nowMs - rampStartedAtMs_);
    const uint8_t nextDuty = rampElapsed >= rampMs_ ? targetDuty_ :
        static_cast<uint8_t>(rampStartDuty_ +
            (static_cast<int32_t>(targetDuty_) - rampStartDuty_) * static_cast<int32_t>(rampElapsed) / rampMs_);
    if (nextDuty != currentDuty_) {
      if (!ledcWrite(activePin_, nextDuty)) {
        ledcFailureLatched = true;
        stop();
        Console.printf("ERROR %s: PWM update failed; reset required\n", name_);
        return false;
      }
      currentDuty_ = nextDuty;
      if (currentDuty_ == targetDuty_ && !targetSampled_) {
        targetSamplePending_ = true;
        targetWrittenAtMs_ = nowMs;
      }
    }
    return true;
  }

  bool stop() {
    const bool wasActive = active_;
    bool ok = true;
    if (pwmAttached_) {
      const bool zeroed = ledcWrite(activePin_, 0);
      const bool detached = ledcDetach(activePin_);
      // Preserve ownership on failed detach, so later stop attempts can retry.
      pwmAttached_ = !detached;
      ok = zeroed && detached;
      lastZeroOk_ = zeroed;
      lastDetachOk_ = detached;
    }
    if (active_) {
      hasStopped_ = true;
      stoppedAtMs_ = millis();
      lastElapsedMs_ = stoppedAtMs_ - startedAtMs_;
      lastStopDuty_ = currentDuty_;
    }
    active_ = false;
    currentDuty_ = 0;
    targetDuty_ = 0;
    staticLevel_ = false;
    forcePinsLow();
    if (!ok) {
      ledcFailureLatched = true;
      Console.printf("ERROR %s: PWM release failed; reset required\n", name_);
    }
    if (wasActive) printLastPulse("stop");  // Zero/detach completed before diagnostic formatting.
    return ok;
  }

  bool joystick(int percent, const uint32_t nowMs) {
    if (percent == 0) return stop();
    const Direction direction = percent > 0 ? Direction::Forward : Direction::Reverse;
    const uint8_t duty = static_cast<uint8_t>((static_cast<uint32_t>(std::abs(percent)) * smoke::PWM_MAX_DUTY) / 100U);
    if (active_ && requestedDirection_ == direction) {
      startedAtMs_ = nowMs;
      durationMs_ = ble_console::MotionLimitMs;
      if (targetDuty_ != duty) {
        rampStartDuty_ = currentDuty_;
        rampStartedAtMs_ = nowMs;
        targetDuty_ = duty;
      }
      return true;
    }
    if (active_ && !stop()) return false;
    return start(direction, duty, ble_console::MotionLimitMs, nowMs, false, true);
  }

  bool isActive() const { return active_; }
  bool isReleased() const { return !pwmAttached_; }

  void printState(const uint32_t nowMs) const {
    const uint32_t elapsed = static_cast<uint32_t>(nowMs - startedAtMs_);
    const uint32_t remaining =
        active_ && durationMs_ != 0 && elapsed < durationMs_
            ? durationMs_ - elapsed
            : 0;
    Console.printf(
        "  %s: %s, duty=%u/255, remaining=%lu ms, GPIO%u/GPIO%u\n", name_,
        active_ ? directionName(requestedDirection_) :
          (pwmAttached_ ? "OUTPUT UNVERIFIED" : "stopped"), currentDuty_,
        static_cast<unsigned long>(remaining), in1_, in2_);
    if (active_) {
      Console.printf("MOTOR_DIAG %s stage=status mode=%s pin=%u cmd=%u reg=%lu freq=%lu pad=%d idle_pad=%d sample_ms=%lu register_and_pad\n",
                     name_, staticLevel_ ? "level" : "pwm", activePin_, currentDuty_,
                     static_cast<unsigned long>(staticLevel_ ? 0 : ledcRead(activePin_)),
                     static_cast<unsigned long>(staticLevel_ ? 0 : ledcReadFreq(activePin_)),
                     padLevel(activePin_), padLevel(inactivePin_), static_cast<unsigned long>(nowMs));
    } else if (hasStopped_) printLastPulse("last_pulse");
  }

 private:
  void sampleRegisters(const char* stage) {
    lastSampleStage_ = stage;
    lastSampleAtMs_ = millis();
    lastRegisterDuty_ = staticLevel_ ? 0 : ledcRead(activePin_);
    lastRegisterFrequency_ = staticLevel_ ? 0 : ledcReadFreq(activePin_);
    samplePads();
    const uint32_t expected = currentDuty_ == smoke::PWM_MAX_DUTY ? (1U << smoke::PWM_RESOLUTION_BITS) : currentDuty_;
    Console.printf("MOTOR_DIAG %s stage=%s mode=%s pin=%u cmd=%u reg=%lu expected=%lu freq=%lu expected_freq=%lu pad=%d idle_pad=%d sample_ms=%lu register_and_pad\n",
                   name_, stage, staticLevel_ ? "level" : "pwm", activePin_, currentDuty_,
                   static_cast<unsigned long>(staticLevel_ ? 0 : lastRegisterDuty_),
                   static_cast<unsigned long>(staticLevel_ ? 0 : expected),
                   static_cast<unsigned long>(lastRegisterFrequency_),
                   static_cast<unsigned long>(staticLevel_ || !currentDuty_ ? 0 : smoke::PWM_FREQUENCY_HZ),
                   lastPadActive_, lastPadIdle_, static_cast<unsigned long>(lastSampleAtMs_));
  }

  // GPIO.in reflects the pad itself. At 100% duty the LEDC output is FULL ON, so
  // the active pad must read 1 for the whole pulse; below 100% this is one
  // instantaneous sample of a switching waveform and either level is legitimate.
  void samplePads() {
    lastPadActive_ = padLevel(activePin_);
    lastPadIdle_ = padLevel(inactivePin_);
  }
  void printLastPulse(const char* stage) const {
    Console.printf("MOTOR_DIAG %s stage=%s dir=%s elapsed_ms=%lu cmd=%u target=%u target_sampled=%u sample=%s reg=%lu freq=%lu pad=%d idle_pad=%d sample_ms=%lu zero=%u detach=%u register_and_pad\n",
                   name_, stage, directionName(requestedDirection_), static_cast<unsigned long>(lastElapsedMs_),
                   lastStopDuty_, lastTargetDuty_, targetSampled_, lastSampleStage_, static_cast<unsigned long>(lastRegisterDuty_),
                   static_cast<unsigned long>(lastRegisterFrequency_), lastPadActive_, lastPadIdle_,
                   static_cast<unsigned long>(lastSampleAtMs_), lastZeroOk_, lastDetachOk_);
  }

  static Direction opposite(const Direction direction) {
    return direction == Direction::Forward ? Direction::Reverse
                                           : Direction::Forward;
  }

  const char* directionName(const Direction direction) const {
    return direction == Direction::Forward ? forwardName_ : reverseName_;
  }

  void forcePinsLow() const {
    pinMode(in1_, OUTPUT);
    pinMode(in2_, OUTPUT);
    digitalWrite(in1_, LOW);
    digitalWrite(in2_, LOW);
  }

  const char* name_;
  const char* forwardName_;
  const char* reverseName_;
  uint8_t in1_;
  uint8_t in2_;
  uint8_t activePin_;
  uint8_t inactivePin_;
  bool inverted_;
  bool pwmAttached_ = false;
  bool active_ = false;
  bool staticLevel_ = false;
  int lastPadActive_ = -1, lastPadIdle_ = -1;
  uint8_t currentDuty_ = 0;
  uint8_t rampStartDuty_ = 0;
  uint8_t targetDuty_ = 0;
  uint32_t durationMs_ = 0;
  uint32_t startedAtMs_ = 0;
  uint32_t rampStartedAtMs_ = 0;
  uint16_t rampMs_;
  bool hasStopped_ = false;
  uint32_t stoppedAtMs_ = 0;
  uint32_t lastRegisterDuty_ = 0, lastRegisterFrequency_ = 0, lastElapsedMs_ = 0;
  uint32_t lastSampleAtMs_ = 0, targetWrittenAtMs_ = 0;
  bool targetSamplePending_ = false;
  uint8_t lastTargetDuty_ = 0, lastStopDuty_ = 0;
  bool targetSampled_ = false, lastZeroOk_ = true, lastDetachOk_ = true;
  const char* lastSampleStage_ = "none";
  Direction requestedDirection_ = Direction::Forward;
};

class InteractiveServo {
 public:
  // `minAngle`/`maxAngle` are the absolute ceilings and the defaults of the active limits.
  InteractiveServo(const char* name, uint8_t pin, uint8_t minAngle, uint8_t maxAngle,
                   uint16_t minPulseUs, uint16_t maxPulseUs, uint8_t jogStartAngle)
      : name_(name), pin_(pin), absMin_(minAngle), absMax_(maxAngle), minAngle_(minAngle),
        maxAngle_(maxAngle), minPulseUs_(minPulseUs), maxPulseUs_(maxPulseUs),
        jogStartAngle_(jogStartAngle) {}

  void beginSafe() { pinMode(pin_, OUTPUT); digitalWrite(pin_, LOW); }
  const char* name() const { return name_; }
  uint8_t pin() const { return pin_; }
  uint32_t pulseUs() const { return pulseWidthUs(); }
  uint8_t minAngle() const { return minAngle_; }  // Active (possibly calibrated) limits.
  uint8_t maxAngle() const { return maxAngle_; }
  bool isCalibrated() const { return minAngle_ != absMin_ || maxAngle_ != absMax_; }
  bool hasPosition() const { return hasPosition_; }
  int32_t estimateMdeg() const { return currentAngle_; }
  void resetLimits() { minAngle_ = absMin_; maxAngle_ = absMax_; }
  // Applies new limits only inside the absolute range and with the minimum span. The estimate
  // is clamped into them; an engaged signal is rewritten (failure latches ledcFailureLatched).
  bool setLimits(int32_t lo, int32_t hi) {
    if (lo < absMin_ || hi > absMax_ || hi - lo < smoke::SERVO_CAL_MIN_SPAN_DEG) return false;
    minAngle_ = static_cast<uint8_t>(lo);
    maxAngle_ = static_cast<uint8_t>(hi);
    if (hasPosition_) {
      const int32_t before = currentAngle_;
      currentAngle_ = clampMdeg(currentAngle_);
      remainder_ = 0;
      if (currentAngle_ != before && pwmAttached_) writePosition();
    }
    return true;
  }
  bool isActive() const { return active_; }
  bool isJogging() const { return active_ && jogMode_; }
  bool isReleased() const { return !pwmAttached_; }
  uint8_t id() const { return pin_ == smoke::PIN_FORK_SERVO ? 1 : 0; }  // Event log servo tag.

  bool start(uint8_t angle, uint32_t nowMs, uint32_t signalDurationMs) {
    if (ledcFailureLatched || active_ || angle < minAngle_ || angle > maxAngle_ ||
        (hasStopped_ && static_cast<uint32_t>(nowMs - stoppedAtMs_) < smoke::SERVO_REST_MS)) {
      Console.printf("Command rejected: servo %s busy, cooling down, or outside limits\n", name_);
      return false;
    }
    if (!attachPwm()) return false;
    pwmAttached_ = active_ = true;
    jogMode_ = false;
    startedAtMs_ = nowMs;
    signalDurationMs_ = signalDurationMs;
    targetAngle_ = static_cast<int32_t>(angle) * 1000;
    // There is no position feedback. The first command directly sets its requested pulse.
    startAngle_ = hasPosition_ ? currentAngle_ : targetAngle_;
    currentAngle_ = startAngle_;
    if (!writePosition()) return false;
    hasPosition_ = true;
    Console.printf("SERVO %s: target=%u deg, signal=%lu ms\n", name_, angle,
                   static_cast<unsigned long>(signalDurationMs_));
    return true;
  }

  // Joystick-like control: `percent` (-100..100) of SERVO_JOG_MAX_DPS sets the TARGET rate of
  // the estimated angle; the real rate follows it with a SERVO_JOG_ACCEL_DPS2 limit. No call
  // for SERVO_JOG_HOLD_MS drops the target to 0 (eased stop); the pulse then keeps holding the
  // position until SERVO_JOG_IDLE_RELEASE_MS after the last call. The caller has already
  // applied the actuator guards and rejected a busy plain `servo` command.
  // There is no position feedback. With no estimate yet, the first engagement writes the
  // default start angle directly, so after power-up the physical servo may swing once to
  // that angle at its own speed. An existing estimate is re-written without a jump, and
  // SERVO_REST_MS is not applied on this path. A call while engaged only changes the target.
  bool jog(int percent, uint32_t nowMs) {
    if (percent > 100) percent = 100;
    if (percent < -100) percent = -100;
    if (ledcFailureLatched || (active_ && !jogMode_)) return false;
    if (active_ && !updateJog(nowMs)) return false;  // Advance the old motion to now (or release it).
    if (!active_) {
      if (!attachPwm()) return false;
      pwmAttached_ = active_ = jogMode_ = true;
      if (!hasPosition_) currentAngle_ = clampMdeg(static_cast<int32_t>(jogStartAngle_) * 1000);
      remainder_ = 0;
      rateMdps_ = 0;
      lastUpdateMs_ = nowMs;
      dutyWrites_ = maxStep_ = 0;
      atLimit_ = false;
      if (!writePosition()) return false;
      hasPosition_ = true;
      logEvent(evlog::Engage, id(), est10());
      Console.printf("JOG %s engaged\n", name_);
    }
    targetRateMdps_ = static_cast<int32_t>(percent) * smoke::SERVO_JOG_MAX_DPS * 10;
    jogRefreshedAtMs_ = nowMs;
    return true;
  }

  bool update(uint32_t nowMs) {
    if (!active_) return true;
    if (jogMode_) return updateJog(nowMs);
    const uint32_t elapsed = static_cast<uint32_t>(nowMs - startedAtMs_);
    if (elapsed >= signalDurationMs_) {
      const bool ok = stop();
      Console.printf("SERVO %s: signal timeout%s\n", name_, ok ? "" : " FAILED; reset required");
      return ok;
    }
    const int32_t nextAngle = elapsed >= smoke::SERVO_RAMP_MS ? targetAngle_ :
        startAngle_ + (targetAngle_ - startAngle_) * static_cast<int32_t>(elapsed) / smoke::SERVO_RAMP_MS;
    if (nextAngle == currentAngle_) return true;
    currentAngle_ = nextAngle;
    return writePosition();
  }

  __attribute__((noinline)) bool stop() {
    bool ok = true;
    if (pwmAttached_) {
      const bool zeroed = ledcWrite(pin_, 0);
      const bool detached = ledcDetach(pin_);
      pwmAttached_ = !detached;
      ok = zeroed && detached;
    }
    if (active_) { hasStopped_ = true; stoppedAtMs_ = millis(); }
    if (active_ && jogMode_) logRelease();  // Only a real release: stopAll() also calls stop() on idle servos.
    active_ = jogMode_ = false;
    rateMdps_ = targetRateMdps_ = remainder_ = 0;
    lastDuty_ = kNoDuty;
    beginSafe();
    if (!ok) {
      ledcFailureLatched = true;
      Console.printf("ERROR servo %s: PWM release failed; reset required\n", name_);
    }
    return ok;
  }

  void printState() const {
    Console.printf("  servo %s: %s, last signal=%ld.%03ld deg/%lu us (%s), GPIO%u\n", name_,
                   active_ ? "signal active" : (pwmAttached_ ? "OUTPUT UNVERIFIED" : "signal off"),
                   static_cast<long>(currentAngle_ / 1000), static_cast<long>(currentAngle_ % 1000),
                   static_cast<unsigned long>(hasPosition_ ? pulseWidthUs() : 0),
                   hasPosition_ ? "not measured" : "position unknown", pin_);
  }

 private:
  __attribute__((noinline)) void logRelease() const {
    eventLog.flushJogSum();
    logEvent(evlog::Release, static_cast<uint8_t>(id() | (stopCause << 1)), est10());
    logEvent(evlog::Summary, id(), sat16(dutyWrites_), sat16(maxStep_));
  }
  int16_t est10() const { return static_cast<int16_t>(currentAngle_ / 100); }  // Degrees x 10.
  int32_t clampMdeg(int32_t mdeg) const {
    const int32_t low = static_cast<int32_t>(minAngle_) * 1000, high = static_cast<int32_t>(maxAngle_) * 1000;
    return mdeg < low ? low : (mdeg > high ? high : mdeg);
  }
  uint32_t pulseWidthUs() const {
    return minPulseUs_ + static_cast<uint32_t>(currentAngle_) * (maxPulseUs_ - minPulseUs_) / 180000U;
  }
  bool attachPwm() {
    // Core 3.3.8 allocates timers by frequency/resolution; 50 Hz is separate from DC PWM.
    if (ledcAttach(pin_, smoke::SERVO_FREQUENCY_HZ, smoke::SERVO_RESOLUTION_BITS)) return true;
    ledcFailureLatched = true;
    beginSafe();
    Console.printf("ERROR servo %s: PWM attach failed; reset required\n", name_);
    return false;
  }
  // Moves the eased rate toward `targetMdps` for `dtMs` (at most SERVO_JOG_ACCEL_DPS2, i.e.
  // that many milli-deg/s per ms) and integrates the exact area under the rate (trapezoid,
  // closed form) into the estimate, in 1/2000 milli-degree units carried in remainder_.
  // Returns true if a limit stopped the motion.
  bool advanceJog(uint32_t dtMs, int32_t targetMdps) {
    if (dtMs == 0) return false;
    const int32_t low = static_cast<int32_t>(minAngle_) * 1000, high = static_cast<int32_t>(maxAngle_) * 1000;
    if ((currentAngle_ <= low && targetMdps < 0) || (currentAngle_ >= high && targetMdps > 0)) {
      rateMdps_ = remainder_ = 0;  // Pushing into an end stop: no motion, and leaving it must not lag.
      return true;
    }
    constexpr int32_t accel = smoke::SERVO_JOG_ACCEL_DPS2;  // mdeg/s per ms
    const int32_t r0 = rateMdps_, diff = targetMdps - r0;
    const int32_t absDiff = diff < 0 ? -diff : diff;
    const int64_t maxChange = static_cast<int64_t>(accel) * dtMs;
    int64_t area2;  // 2 * integral of the rate, in mdps*ms
    if (absDiff <= maxChange) {  // The target is reached inside this interval.
      area2 = 2 * static_cast<int64_t>(targetMdps) * dtMs -
              static_cast<int64_t>(diff) * absDiff / accel;
      rateMdps_ = targetMdps;
    } else {
      const int32_t r1 = r0 + (diff < 0 ? -1 : 1) * static_cast<int32_t>(maxChange);
      area2 = static_cast<int64_t>(r0 + r1) * dtMs;
      rateMdps_ = r1;
    }
    const int64_t total = remainder_ + area2;
    const int32_t step = static_cast<int32_t>(total / 2000);  // area2 is mdeg * 2000
    remainder_ = static_cast<int32_t>(total - static_cast<int64_t>(step) * 2000);
    int32_t next = currentAngle_ + step;
    if (next < low || next > high) {
      next = next < low ? low : high;
      rateMdps_ = remainder_ = 0;  // Reached an end stop.
      currentAngle_ = next;
      return true;
    }
    currentAngle_ = next;
    return false;
  }
  // Advances the jog to `nowMs` (wrap-safe, never past a deadline). Two deadlines run from
  // the last accepted jog: after SERVO_JOG_HOLD_MS the target rate is 0 (the rate then eases
  // to a stop and the pulse holds the position), after SERVO_JOG_IDLE_RELEASE_MS the signal
  // is released. The pulse is rewritten only when it moved SERVO_JOG_MIN_STEP_COUNTS from the
  // last written duty, and exactly when the rate is 0 or a limit was hit.
  bool updateJog(uint32_t nowMs) {
    const uint32_t from = static_cast<uint32_t>(lastUpdateMs_ - jogRefreshedAtMs_);
    const uint32_t sinceCmd = static_cast<uint32_t>(nowMs - jogRefreshedAtMs_);
    const bool release = sinceCmd >= smoke::SERVO_JOG_IDLE_RELEASE_MS;
    const uint32_t to = release ? smoke::SERVO_JOG_IDLE_RELEASE_MS : sinceCmd;
    lastUpdateMs_ = nowMs;
    bool clamped = false;
    const int32_t rateBefore = rateMdps_;
    if (to > from) {
      if (from < smoke::SERVO_JOG_HOLD_MS) {
        const uint32_t live = (to < smoke::SERVO_JOG_HOLD_MS ? to : smoke::SERVO_JOG_HOLD_MS) - from;
        clamped = advanceJog(live, targetRateMdps_);
      }
      if (to >= smoke::SERVO_JOG_HOLD_MS) {  // Deadman: no refresh, so ease to a stop.
        if (targetRateMdps_ != 0) {  // Logged once: the target is zero from here on.
          logEvent(evlog::Deadman, id(), static_cast<int16_t>(targetRateMdps_ / (smoke::SERVO_JOG_MAX_DPS * 10)), sat16(sinceCmd));
        }
        targetRateMdps_ = 0;
        const uint32_t idle = to - (from > smoke::SERVO_JOG_HOLD_MS ? from : smoke::SERVO_JOG_HOLD_MS);
        clamped = advanceJog(idle, 0) || clamped;
      }
    }
    if (rateBefore != 0 && rateMdps_ == 0 && !clamped) logEvent(evlog::Rate0, id(), est10(), sat16(sinceCmd));
    if (clamped && !atLimit_) {  // Rising edge only; advanceJog() reports the limit on every tick while pushing.
      atLimit_ = true;
      logEvent(evlog::Limit, static_cast<uint8_t>(id() | (currentAngle_ >= static_cast<int32_t>(maxAngle_) * 1000 ? 2 : 0)), est10());
    } else if (currentAngle_ > static_cast<int32_t>(minAngle_) * 1000 && currentAngle_ < static_cast<int32_t>(maxAngle_) * 1000) {
      atLimit_ = false;
    }
    if (!release) return writeJogPosition(rateMdps_ == 0 || clamped);
    CauseScope cause(evlog::Idle);
    const bool ok = stop();
    Console.printf("JOG %s released at %ld.%ld deg\n", name_, static_cast<long>(currentAngle_ / 1000),
                   static_cast<long>(currentAngle_ % 1000 / 100));
    return ok;
  }
  uint32_t dutyNow() const {
    constexpr uint32_t periodUs = 1000000U / smoke::SERVO_FREQUENCY_HZ;
    return (pulseWidthUs() * (1U << smoke::SERVO_RESOLUTION_BITS) + periodUs / 2U) / periodUs;
  }
  // Jog pulse update that stays below the servo's deadband while moving slowly.
  bool writeJogPosition(bool exact) {
    const uint32_t duty = dutyNow();
    if (!exact && lastDuty_ != kNoDuty) {
      const int32_t moved = static_cast<int32_t>(duty) - static_cast<int32_t>(lastDuty_);
      if ((moved < 0 ? -moved : moved) < static_cast<int32_t>(smoke::SERVO_JOG_MIN_STEP_COUNTS)) return true;
    }
    return writeDuty(duty);
  }
  bool writePosition() { return writeDuty(dutyNow()); }
  bool writeDuty(uint32_t duty) {
    if (duty == lastDuty_) return true;  // Touch the peripheral only when the pulse changes.
    if (ledcWrite(pin_, duty)) {
      if (lastDuty_ != kNoDuty) {
        const uint32_t step = duty > lastDuty_ ? duty - lastDuty_ : lastDuty_ - duty;
        if (step > maxStep_) maxStep_ = step;
      }
      ++dutyWrites_;
      lastDuty_ = duty;
      return true;
    }
    ledcFailureLatched = true;
    CauseScope cause(evlog::FaultStop);
    stop();
    Console.printf("ERROR servo %s: PWM write failed; reset required\n", name_);
    return false;
  }

  const char* name_;
  uint8_t pin_, absMin_, absMax_, minAngle_, maxAngle_;
  uint16_t minPulseUs_, maxPulseUs_;
  uint8_t jogStartAngle_;
  static constexpr uint32_t kNoDuty = UINT32_MAX;
  bool pwmAttached_ = false, active_ = false, hasPosition_ = false, hasStopped_ = false;
  bool jogMode_ = false;
  uint32_t startedAtMs_ = 0, stoppedAtMs_ = 0, signalDurationMs_ = 0;
  uint32_t lastUpdateMs_ = 0, jogRefreshedAtMs_ = 0, lastDuty_ = kNoDuty;
  int32_t startAngle_ = 0, currentAngle_ = 0, targetAngle_ = 0;
  // Jog: eased rate and commanded target (milli-degrees/s), sub-step carry (1/2000 mdeg).
  int32_t rateMdps_ = 0, targetRateMdps_ = 0, remainder_ = 0;
  // Event log summary since the jog engaged: LEDC duty writes and the largest single step (counts).
  uint32_t dutyWrites_ = 0, maxStep_ = 0;
  bool atLimit_ = false;
};

InteractiveServo bucketServo("bucket", smoke::PIN_BUCKET_SERVO, smoke::BUCKET_MIN_ANGLE,
                              smoke::BUCKET_MAX_ANGLE, smoke::BUCKET_MIN_PULSE_US, smoke::BUCKET_MAX_PULSE_US,
                              smoke::BUCKET_JOG_START_ANGLE);
InteractiveServo forkServo("fork", smoke::PIN_FORK_SERVO, smoke::FORK_MIN_ANGLE,
                            smoke::FORK_MAX_ANGLE, smoke::FORK_MIN_PULSE_US, smoke::FORK_MAX_PULSE_US,
                            smoke::FORK_JOG_START_ANGLE);

// Calibrated servo limits survive reboots: uint8_t keys <servo>Min/<servo>Max in NVS namespace
// "skidical". Written only by a successful `servocal` min/max/reset.
Preferences calPrefs;

// Stores (or, with `erase`, removes) the servo's two keys. False if the flash store failed.
bool persistServoLimits(const InteractiveServo& servo, const bool erase) {
  char keyMin[16], keyMax[16];
  std::snprintf(keyMin, sizeof(keyMin), "%sMin", servo.name());
  std::snprintf(keyMax, sizeof(keyMax), "%sMax", servo.name());
  if (!calPrefs.begin("skidical", false)) return false;
  bool ok = true;
  if (erase) {
    calPrefs.remove(keyMin);
    calPrefs.remove(keyMax);
  } else {
    ok = calPrefs.putUChar(keyMin, servo.minAngle()) == 1 && calPrefs.putUChar(keyMax, servo.maxAngle()) == 1;
  }
  calPrefs.end();
  return ok;
}

// Boot-time load. setLimits() validates (absolute range, span); anything else keeps the defaults.
// 255 is the "key missing" sentinel and is never a valid angle.
void loadServoLimits() {
  if (!calPrefs.begin("skidical", false)) return;
  for (InteractiveServo* servo : {&bucketServo, &forkServo}) {
    char keyMin[16], keyMax[16];
    std::snprintf(keyMin, sizeof(keyMin), "%sMin", servo->name());
    std::snprintf(keyMax, sizeof(keyMax), "%sMax", servo->name());
    const uint8_t lo = calPrefs.getUChar(keyMin, 255), hi = calPrefs.getUChar(keyMax, 255);
    if (lo != 255 && hi != 255) servo->setLimits(lo, hi);
  }
  calPrefs.end();
}

InteractiveMotor leftMotor("left", "forward", "reverse", smoke::PIN_LEFT_IN1,
                           smoke::PIN_LEFT_IN2,
                           smoke::LEFT_DIRECTION_INVERTED, smoke::LEFT_RAMP_MS);
InteractiveMotor rightMotor("right", "forward", "reverse",
                            smoke::PIN_RIGHT_IN1, smoke::PIN_RIGHT_IN2,
                            smoke::RIGHT_DIRECTION_INVERTED, smoke::RIGHT_RAMP_MS);
InteractiveMotor armMotor("arm", "up", "down", smoke::PIN_ARM_IN1,
                          smoke::PIN_ARM_IN2, smoke::ARM_DIRECTION_INVERTED, smoke::ARM_RAMP_MS);

portMUX_TYPE faultMux = portMUX_INITIALIZER_UNLOCKED;
volatile bool faultInterruptSeen = false;
bool faultObservedThisLoop = false;
bool faultLevelKnown = false, lastFaultLow = false;
uint32_t observedFaultEvents = 0, lastFaultEventAtMs = 0;
bool otaInProgress = false;
bool wirelessReady = false;
bool telnetConnected = false;
uint32_t lastOtaProgressAtMs = 0;
volatile uint8_t lastWifiDisconnectReason = 0;
volatile bool wifiDisconnectSeen = false;
bool wifiEventsRegistered = false;
#ifdef MINI_SKIDI_BLE_CONSOLE
bool monitorRequested = false;
bool monitorActive = false;
constexpr uint32_t MonitorStopRetryMs = 1000;
uint32_t monitorStopAttemptedAtMs = 0;
#endif

constexpr size_t SERIAL_LINE_CAPACITY = 96;
struct LineInput {
  char line[SERIAL_LINE_CAPACITY] = {};
  size_t length = 0;
  bool invalid = false;
  bool previousCR = false;
};

LineInput serialInput;
LineInput telnetInput;

enum class ConsoleSource { Usb, Tcp, Ble };
bool bleMotionActive = false;
bool driveJogActive = false;
uint32_t driveJogLastMs = 0;

void IRAM_ATTR onFaultFalling() {
  portENTER_CRITICAL_ISR(&faultMux);
  faultInterruptSeen = true;
  portEXIT_CRITICAL_ISR(&faultMux);
}

bool faultPending(bool consume = false) {
  portENTER_CRITICAL(&faultMux);
  const bool pending = faultInterruptSeen;
  if (consume) faultInterruptSeen = false;
  portEXIT_CRITICAL(&faultMux);
  return pending;
}

bool anyMotorActive() {
  return leftMotor.isActive() || rightMotor.isActive() || armMotor.isActive();
}

bool anyServoActive() { return bucketServo.isActive() || forkServo.isActive(); }

// Nothing is energized (a static-level motor is active without a PWM attachment, so check both).
bool systemQuiet() { return !anyMotorActive() && !anyServoActive() && !otaInProgress; }

// A DC motor command takes over from servos that are only jog-held (joystick control), so the
// tracks never wait for the servo hold to expire. A plain `servo <angle>` command is not taken over.
bool releaseJoggingServosForMotor() {
  CauseScope cause(evlog::MotorTake);
  for (InteractiveServo* servo : {&bucketServo, &forkServo}) {
    if (servo->isJogging()) servo->stop();
  }
  return !ledcFailureLatched && !anyServoActive();
}

bool allOutputsReleased() {
  return leftMotor.isReleased() && rightMotor.isReleased() && armMotor.isReleased() &&
         bucketServo.isReleased() && forkServo.isReleased();
}

bool stopAll(const char* reason, const uint8_t cause = evlog::Other) {
  CauseScope scope(cause);
  const bool wasActive = anyMotorActive() || anyServoActive();
  const bool leftOk = leftMotor.stop();
  const bool rightOk = rightMotor.stop();
  const bool armOk = armMotor.stop();
  const bool bucketOk = bucketServo.stop();
  const bool forkOk = forkServo.stop();
  driveJogActive = false;
  if (reason != nullptr && wasActive) {
    Console.printf("STOP all: %s%s\n", reason,
                   leftOk && rightOk && armOk && bucketOk && forkOk ? "" : " FAILED; reset required");
  }
  return leftOk && rightOk && armOk && bucketOk && forkOk && !ledcFailureLatched;
}

void printPinMap() {
  Console.println("Interactive motor GPIO map:");
  Console.printf("  left TB6612: GPIO%u / GPIO%u\n", smoke::PIN_LEFT_IN1,
                 smoke::PIN_LEFT_IN2);
  Console.printf("  right TB6612: GPIO%u / GPIO%u\n", smoke::PIN_RIGHT_IN1,
                 smoke::PIN_RIGHT_IN2);
  Console.printf("  arm DRV8833: GPIO%u / GPIO%u; fault GPIO%u active LOW\n",
                 smoke::PIN_ARM_IN1, smoke::PIN_ARM_IN2,
                 smoke::PIN_ARM_FAULT);
  Console.printf("  bucket servo: GPIO%u; fork servo: GPIO%u (signal off at boot)\n",
                 smoke::PIN_BUCKET_SERVO, smoke::PIN_FORK_SERVO);
  Console.println("  LED is not initialized");
}

void printHelp() {
  Console.println("Commands (newline terminated, case-insensitive):");
  Console.println("  motor left  forward|reverse [duty_percent] [duration_ms]");
  Console.println("  motor right forward|reverse [duty_percent] [duration_ms]");
  Console.println("  motor arm   up|down         [duty_percent duration_ms]");
  Console.println("  drivejog <left> <right> <arm> (-100..100), refresh every 100 ms; 300 ms deadman");
  Console.println("  servo bucket|fork <angle>|off; stop all also releases servo signals");
  Console.printf("  Servo limits (default): bucket %u..%u deg, fork %u..%u deg; 1000 ms signal then 1000 ms rest\n",
                 smoke::BUCKET_MIN_ANGLE, smoke::BUCKET_MAX_ANGLE, smoke::FORK_MIN_ANGLE, smoke::FORK_MAX_ANGLE);
  Console.printf("  servojog <bucket> <fork>  -100..100 %% of %u deg/s, eased; holds, off after %u ms idle\n",
                 smoke::SERVO_JOG_MAX_DPS, smoke::SERVO_JOG_IDLE_RELEASE_MS);
  Console.println("  servocal bucket|fork min|max|reset  set end stop from the estimate (-2 deg margin); no args: show");
  Console.println("  One servo at a time; DC motors and servo signals are mutually exclusive");
  Console.printf("  level <left|right|arm> <direction> [duration_ms]  (static level probe, max %u ms)\n",
                 smoke::LEVEL_MAX_DURATION_MS);
  Console.println("  stop left | stop right | stop arm | stop all");
  Console.println("  log | log prev | log clear | log save  (event log)");
#ifdef MINI_SKIDI_BLE_CONSOLE
  Console.println("  monitor on | monitor off (BLE or USB)");
  Console.println("  BLE pulses max 500 ms; level via USB or TCP");
  Console.println("  status | help | diag (UDP diagnostics when monitoring)");
#else
  Console.println("  status | help | diag (UDP diagnostics on port 3233)");
#endif
  Console.println("  Active motor commands refused; wait 1000 ms after stop before restarting");
  Console.printf("  Drive default: %u%%/%u ms; max: %u%%/%u ms\n",
                 smoke::DRIVE_DEFAULT_DUTY_PERCENT, smoke::DRIVE_DEFAULT_DURATION_MS,
                 smoke::DRIVE_MAX_DUTY_PERCENT,
                 smoke::DRIVE_MAX_DURATION_MS);
  Console.printf("  Arm defaults/max: %u%%/%u ms, %u%%/%u ms\n",
                 smoke::ARM_DEFAULT_DUTY_PERCENT,
                 smoke::ARM_DEFAULT_DURATION_MS,
                 smoke::ARM_MAX_DUTY_PERCENT, smoke::ARM_MAX_DURATION_MS);
}

void printServoLimits() {
  Console.printf("  servo limits: bucket %u..%u (%s), fork %u..%u (%s)\n", bucketServo.minAngle(),
                 bucketServo.maxAngle(), bucketServo.isCalibrated() ? "calibrated" : "default",
                 forkServo.minAngle(), forkServo.maxAngle(), forkServo.isCalibrated() ? "calibrated" : "default");
}

void printStatus() {
  const uint32_t nowMs = millis();
#ifdef MINI_SKIDI_BLE_CONSOLE
  const auto ble = ble_console::status();
  Console.printf("STATUS fault=%s, BLE=%s, interval_us=%lu, supervision_ms=%u\n",
                 digitalRead(smoke::PIN_ARM_FAULT) == LOW ? "ACTIVE" : "clear",
                 ble.authenticated ? "authenticated" : (ble.connected ? "pairing" : (ble.enabled ? "idle" : "unavailable")),
                 static_cast<unsigned long>(ble.intervalUnits) * 1250,
                 static_cast<unsigned>(ble.supervisionUnits) * 10);
  Console.printf("  BLEDIAG sec_rc=%d enc=%d flags=%u pk=%d repeat=%u disc=%d\n", ble.diagnostics.securityInitiate,
                 ble.diagnostics.encStatus, ble.diagnostics.encFlags, ble.diagnostics.passkeyAction,
                 ble.diagnostics.repeatPairing, ble.diagnostics.disconnectReason);
  if (!monitorRequested && !monitorActive) {
    Console.println("  monitor=off, WiFi=off, OTA=offline");
  } else
#endif
  {
    const String networkName = WiFi.SSID();
    const String networkIp = WiFi.localIP().toString();
    Console.printf(
        "STATUS fault=%s, WiFi_mode=%u, wireless=%s, SSID=%s, IP=%s, link=%s, OTA=%s\n",
        digitalRead(smoke::PIN_ARM_FAULT) == LOW ? "ACTIVE" : "clear",
        static_cast<unsigned int>(WiFi.getMode()),
        wirelessReady ? "ready" : "pending/unavailable", networkName.c_str(),
        networkIp.c_str(),
        WiFi.status() == WL_CONNECTED ? "connected" : "disconnected",
        otaInProgress ? "active" : (wirelessReady ? "ready" : "offline"));
#ifdef MINI_SKIDI_BLE_CONSOLE
    Console.printf("  monitor=%s\n", monitorRequested ? (wirelessReady ? "ready" : "connecting") : "stopping");
#endif
  }
  Console.printf("  DRV8833 GPIO%u level=%s observed_faults=%lu last_fault_ms=%lu irq_pending=%u; connection unverified, HIGH may be pull-up\n",
                 smoke::PIN_ARM_FAULT, digitalRead(smoke::PIN_ARM_FAULT) == LOW ? "LOW" : "HIGH",
                 static_cast<unsigned long>(observedFaultEvents), static_cast<unsigned long>(lastFaultEventAtMs), faultPending());
  Console.println("  LEDC register readback is not motor voltage/current/rotation; TB6612 supply/enable/sense are not measured");
  Console.printf("  LEDC failure latched=%s (reset required if yes)\n",
                 ledcFailureLatched ? "yes" : "no");
  leftMotor.printState(nowMs);
  rightMotor.printState(nowMs);
  armMotor.printState(nowMs);
  bucketServo.printState();
  forkServo.printState();
  printServoLimits();
  char diagnostics[384]; Diagnostics.summary(diagnostics, sizeof(diagnostics));
  Console.println(diagnostics);
}

bool parseUnsignedInRange(const char* token, const uint32_t minimum,
                          const uint32_t maximum, uint32_t& value) {
  if (token == nullptr || token[0] == '\0' || token[0] == '-') {
    return false;
  }
  errno = 0;
  char* end = nullptr;
  const unsigned long parsed = std::strtoul(token, &end, 10);
  if (errno != 0 || end == token || *end != '\0' || parsed < minimum ||
      parsed > maximum) {
    return false;
  }
  value = static_cast<uint32_t>(parsed);
  return true;
}

void normalizeLowercase(char* text) {
  for (; *text != '\0'; ++text) {
    if (*text >= 'A' && *text <= 'Z') {
      *text = static_cast<char>(*text - 'A' + 'a');
    }
  }
}

void rejectCommand(const char* reason) {
  Console.printf("Command rejected: %s. Type 'help'.\n", reason);
}

// ---- `log` readout. One paced line per loop pass, only when the console buffer is empty, so the
// transports (USB TX ring, slow BLE notify drain) are never outrun and no byte is dropped.
const char* const kResetNames[] = {"unknown", "poweron", "ext", "sw", "panic", "int_wdt", "task_wdt", "wdt", "deepsleep", "BROWNOUT", "sdio", "usb", "jtag", "efuse", "pwr_glitch", "cpu_lockup"};
const char* const kCauseNames[] = {"?", "idle", "stopall", "link", "servooff", "monitor", "fault", "motor", "other"};
// One format per event code; every format consumes (str, p, q, r, t) in order, %.0s skips an unused string.
const char* const kLogFormats[] = {
    "%.0s?", "%.0sBOOT boot=%d prev=%d", "%.0sJOGCMD b=%d f=%d gap=%d ms q=%d", "%.0sJOGREJ why=%d b=%d f=%d",
    "ENGAGE %s est=%d.%d", "RELEASE %s est=%d.%d", "DUTY %s writes=%d maxstep=%d", "DEADMAN %s held=%d%% since=%d ms",
    "LIMIT %s est=%d.%d", "RATE0 %s est=%d.%d since=%d ms", "%.0sLINK auth=%d itvl=%d us sup=%d ms", "%.0sLINK down reason=%d",
    "STOPALL %s active=%d", "%.0sLOOPGAP %d ms", "%.0sBLEDROP in=%d refused=%d late=%d", "%.0sCMDDROP",
    "%.0sJOGSUM %d cmds gap min=%d max=%d ms", "PWR %s"};

void formatLogEvent(const LogEvent& e, char* body, const size_t size) {
  char who[20] = "";
  const char* str = who;
  int p = 0, q = 0, r = 0, t = 0;
  const int est = e.a, servoId = e.tag & 1;
  const char* const servo = servoId ? "fork" : "bucket";
  switch (e.code) {
    case evlog::Boot: p = e.a; q = e.b; break;
    case evlog::JogRej: p = e.tag; q = e.a; r = e.b; break;
    case evlog::JogSum: p = e.a; q = e.tag; r = e.b; break;
    case evlog::Pwr: str = e.tag < sizeof(kResetNames) / sizeof(kResetNames[0]) ? kResetNames[e.tag] : "?"; break;
    case evlog::Jog: p = e.a >> 8; q = static_cast<int8_t>(e.a & 0xff); r = static_cast<uint16_t>(e.b); t = e.tag; break;
    case evlog::Release: std::snprintf(who, sizeof(who), "%s %s", servo, kCauseNames[(e.tag >> 1) <= evlog::Other ? e.tag >> 1 : 0]); break;
    case evlog::Limit: std::snprintf(who, sizeof(who), "%s %s", servo, e.tag & 2 ? "max" : "min"); break;
    case evlog::Summary: case evlog::Deadman: str = servo; p = e.a; q = e.b; break;
    case evlog::Link: p = (e.tag >> 1) & 1; q = e.a * 1250; r = e.b * 10; break;
    case evlog::LinkDown: case evlog::LoopGap: p = e.a; break;
    case evlog::StopAll: str = e.tag == 0 ? "usb" : (e.tag == 1 ? "tcp" : "ble"); p = e.a; break;
    case evlog::BleDrop: p = e.tag; q = e.a; r = e.b; break;
    default: str = servo; break;
  }
  if (e.code == evlog::Engage || e.code == evlog::Release || e.code == evlog::Limit || e.code == evlog::Rate0) {
    if (e.code != evlog::Release && e.code != evlog::Limit) str = servo;
    p = est / 10; q = est % 10; r = e.b;
  }
  std::snprintf(body, size, kLogFormats[e.code < evlog::CodeCount ? e.code : 0], str, p, q, r, t);
}

void startLogDump(const bool previous, const bool fromBle) {
  EventLog& log = eventLog;
  log.dumping = true; log.dumpPrev = previous; log.dumpFromBle = fromBle; log.dumpMs = millis();
  if (previous) { log.dumpSeq = 0; log.dumpEnd = log.prevCount; }
  else { log.dumpEnd = log.total; log.dumpSeq = log.total - log.count(); }
  Console.printf("LOG %s ring=%lu events=%lu lost=%lu boot=%lu saves=%lu fails=%lu\n", previous ? "prev" : "header",
                 static_cast<unsigned long>(previous ? EventLog::Persist : EventLog::Ring),
                 static_cast<unsigned long>(previous ? log.prevTotal : log.total),
                 static_cast<unsigned long>(previous ? log.prevTotal - log.prevCount : log.lost()),
                 static_cast<unsigned long>(previous ? log.prevBoot : log.boot), static_cast<unsigned long>(log.saves), static_cast<unsigned long>(log.saveFails));
  constexpr size_t names = sizeof(kResetNames) / sizeof(kResetNames[0]);
  Console.printf("LOG resets total=%lu newest first:", static_cast<unsigned long>(log.resets.count));
  for (uint32_t i = 0; i < sizeof(log.resets.reason) && i < log.resets.count; ++i) {
    const uint8_t r = log.resets.reason[i];
    Console.printf(" %s", r < names ? kResetNames[r] : "?");
  }
  Console.println();
}

void serviceLogDump(const uint32_t nowMs) {
  EventLog& log = eventLog;
  if (!log.dumping || !Console.idle() ||
      nowMs - log.dumpMs < (log.dumpFromBle ? smoke::SERVO_LOG_BLE_LINE_INTERVAL_MS : smoke::SERVO_LOG_LINE_INTERVAL_MS)) return;
  log.dumpMs = nowMs;
  if (static_cast<int32_t>(log.dumpEnd - log.dumpSeq) <= 0) {
    log.dumping = false;
    Console.println("LOG end");
    return;
  }
  const LogEvent event = log.dumpPrev ? log.prevAt(log.dumpSeq) : log.at(log.dumpSeq);
  ++log.dumpSeq;
  char body[96];
  formatLogEvent(event, body, sizeof(body));
  Console.printf("LOG %6lu ms  %s\n", static_cast<unsigned long>(event.ms), body);
}

InteractiveMotor* selectMotor(const char* name) {
  if (std::strcmp(name, "left") == 0) {
    return &leftMotor;
  }
  if (std::strcmp(name, "right") == 0) {
    return &rightMotor;
  }
  if (std::strcmp(name, "arm") == 0) {
    return &armMotor;
  }
  return nullptr;
}

// log | log prev | log clear | log save. Flash is only touched while nothing is energized.
void handleLog(char* const* tokens, const size_t tokenCount, const ConsoleSource source) {
  const char* const what = tokenCount == 2 ? tokens[1] : "";
  const bool previous = std::strcmp(what, "prev") == 0, clear = std::strcmp(what, "clear") == 0, save = std::strcmp(what, "save") == 0;
  if (tokenCount > 2 || (tokenCount == 2 && !previous && !clear && !save)) { rejectCommand("use: log [prev|clear|save]"); return; }
  if (!clear && !save) { startLogDump(previous, source == ConsoleSource::Ble); return; }
  const char* result = "refused (output active)";
  if (systemQuiet() && allOutputsReleased()) {
    if (clear) result = eventLog.clear() ? "ok" : "FAILED";
    else result = !eventLog.dirty ? "unchanged" : (eventLog.save(millis()) ? "ok" : "FAILED");
  }
  Console.printf("LOG %s: %s\n", what, result);
}

void handleStop(char* const* tokens, const size_t tokenCount) {
  if (tokenCount != 2) {
    rejectCommand("use: stop left|right|arm|all");
    return;
  }
  if (std::strcmp(tokens[1], "all") == 0) {
    if (stopAll("command", evlog::Stop)) Console.println("STOP all acknowledged");
    else Console.println("STOP all FAILED; reset required");
    return;
  }
  InteractiveMotor* motor = selectMotor(tokens[1]);
  if (motor == nullptr) {
    rejectCommand("unknown motor");
    return;
  }
  if (motor->stop() && !ledcFailureLatched) Console.printf("STOP %s acknowledged\n", tokens[1]);
  else {
    stopAll("LEDC stop failure", evlog::FaultStop);
    Console.printf("STOP %s FAILED; reset required\n", tokens[1]);
  }
}

bool actuatorStartAllowed() {
#ifdef MINI_SKIDI_BLE_CONSOLE
  if (monitorRequested != monitorActive) {
    guardReason = evlog::Monitor;
    rejectCommand("monitor mode transition pending");
    return false;
  }
#endif
  if (wirelessReady && (wifiDisconnectSeen || WiFi.status() != WL_CONNECTED)) {
    stopAll("WiFi disconnected");
    guardReason = evlog::WiFiLost;
    rejectCommand("WiFi link changed; wait for console recovery");
    return false;
  }
  if (ledcFailureLatched) {
    stopAll("latched LEDC failure", evlog::FaultStop);
    guardReason = evlog::Ledc;
    rejectCommand("LEDC failure latched; reset required");
    return false;
  }
  if (otaInProgress) {
    guardReason = evlog::Ota;
    rejectCommand("actuator commands are disabled during OTA");
    return false;
  }
  if (faultObservedThisLoop || faultPending() || digitalRead(smoke::PIN_ARM_FAULT) == LOW) {
    stopAll("DRV8833 fault active", evlog::FaultStop);
    guardReason = evlog::Fault;
    rejectCommand("DRV8833 fault is active LOW");
    return false;
  }
  return true;
}

bool parseDirection(const char* token, const bool isArm, Direction& direction) {
  if ((!isArm && std::strcmp(token, "forward") == 0) ||
      (isArm && std::strcmp(token, "up") == 0)) {
    direction = Direction::Forward;
    return true;
  }
  if ((!isArm && std::strcmp(token, "reverse") == 0) ||
      (isArm && std::strcmp(token, "down") == 0)) {
    direction = Direction::Reverse;
    return true;
  }
  rejectCommand(isArm ? "arm direction must be up or down"
                      : "drive direction must be forward or reverse");
  return false;
}

void handleMotor(char* const* tokens, const size_t tokenCount, bool fromBle) {
  if (driveJogActive) { rejectCommand("stop drivejog before timed motor commands"); return; }
  if (!actuatorStartAllowed()) return;
  if (anyServoActive() && !releaseJoggingServosForMotor()) {
    if (ledcFailureLatched) stopAll("servo release failure", evlog::FaultStop);
    else rejectCommand("release servo signal before DC motor commands");
    return;
  }
  if (tokenCount < 3 || tokenCount > 5) {
    rejectCommand(
        "use: motor <left|right|arm> <direction> [duty] [duration]");
    return;
  }

  InteractiveMotor* motor = selectMotor(tokens[1]);
  if (motor == nullptr) {
    rejectCommand("unknown motor");
    return;
  }

  const bool isArm = motor == &armMotor;
  if (isArm && tokenCount == 4) {
    rejectCommand("arm commands require both duty and duration");
    return;
  }
  Direction direction;
  if (!parseDirection(tokens[2], isArm, direction)) return;

  const uint32_t maxDuty =
      isArm ? smoke::ARM_MAX_DUTY_PERCENT : smoke::DRIVE_MAX_DUTY_PERCENT;
  const uint32_t maxDuration =
      isArm ? smoke::ARM_MAX_DURATION_MS : smoke::DRIVE_MAX_DURATION_MS;
  uint32_t dutyPercent = isArm ? smoke::ARM_DEFAULT_DUTY_PERCENT
                               : smoke::DRIVE_DEFAULT_DUTY_PERCENT;
  uint32_t durationMs = isArm ? smoke::ARM_DEFAULT_DURATION_MS
                              : smoke::DRIVE_DEFAULT_DURATION_MS;
  if (fromBle && durationMs > ble_console::MotionLimitMs) durationMs = ble_console::MotionLimitMs;

  if (tokenCount >= 4 &&
      !parseUnsignedInRange(tokens[3], 1, maxDuty, dutyPercent)) {
    rejectCommand("duty outside the selected motor limit");
    return;
  }
  if (tokenCount == 5 &&
      !parseUnsignedInRange(tokens[4], 1, maxDuration, durationMs)) {
    rejectCommand("duty or duration outside the selected motor limits");
    return;
  }


  if (fromBle && durationMs > ble_console::MotionLimitMs) {
    rejectCommand("BLE motor pulses are limited to 500 ms");
    return;
  }
  const uint8_t duty = static_cast<uint8_t>(
      (dutyPercent * smoke::PWM_MAX_DUTY) / 100U);
  if (motor->start(direction, duty, durationMs, millis()) && fromBle) bleMotionActive = true;
  if (ledcFailureLatched) stopAll("LEDC start failure", evlog::FaultStop);
}

bool parseSignedPercent(const char* token, int& value);

void handleDriveJog(char* const* tokens, const size_t tokenCount, const bool fromBle) {
  if (tokenCount != 4) { rejectCommand("use: drivejog <left> <right> <arm> (-100..100)"); return; }
  int left = 0, right = 0, arm = 0;
  if (!parseSignedPercent(tokens[1], left) || !parseSignedPercent(tokens[2], right) ||
      !parseSignedPercent(tokens[3], arm)) {
    rejectCommand("drivejog values must be integers from -100 to 100");
    return;
  }
  if (left == 0 && right == 0 && arm == 0) {
    if (!driveJogActive) return;
    const bool leftOk = leftMotor.stop(), rightOk = rightMotor.stop(), armOk = armMotor.stop();
    const bool ok = leftOk && rightOk && armOk;
    driveJogActive = false;
    if (!ok || ledcFailureLatched) stopAll("drivejog stop failure", evlog::FaultStop);
    if (fromBle && allOutputsReleased()) bleMotionActive = false;
    return;
  }
  if (!actuatorStartAllowed()) return;
  if (anyServoActive()) { rejectCommand("release servo signal before drivejog"); return; }
  if (anyMotorActive() && !driveJogActive) { rejectCommand("release active DC motor before drivejog"); return; }
  const uint32_t nowMs = millis();
  if (!leftMotor.joystick(left, nowMs) || !rightMotor.joystick(right, nowMs) ||
      !armMotor.joystick(arm, nowMs) || ledcFailureLatched) {
    stopAll("drivejog start failure", evlog::FaultStop);
    return;
  }
  driveJogActive = true;
  driveJogLastMs = nowMs;
  if (fromBle) bleMotionActive = true;
}

// Hardware probe. Holds the active input at a static digital level so a hand
// multimeter can read the driver input, the driver output and the supply during
// one pulse. It bypasses LEDC entirely, so a driver that stays dead here cannot
// be blamed on the PWM peripheral. Same fault/OTA/servo guards and stop paths.
void handleLevel(char* const* tokens, const size_t tokenCount) {
  if (!actuatorStartAllowed()) return;
  if (anyServoActive() && !releaseJoggingServosForMotor()) {
    if (ledcFailureLatched) stopAll("servo release failure", evlog::FaultStop);
    else rejectCommand("release servo signal before DC motor commands");
    return;
  }
  if (tokenCount < 3 || tokenCount > 4) {
    rejectCommand("use: level <left|right|arm> <direction> [duration_ms]");
    return;
  }
  InteractiveMotor* motor = selectMotor(tokens[1]);
  if (motor == nullptr) {
    rejectCommand("unknown motor");
    return;
  }
  Direction direction;
  if (!parseDirection(tokens[2], motor == &armMotor, direction)) return;
  uint32_t durationMs = smoke::LEVEL_DEFAULT_DURATION_MS;
  if (tokenCount == 4 &&
      !parseUnsignedInRange(tokens[3], 1, smoke::LEVEL_MAX_DURATION_MS, durationMs)) {
    rejectCommand("level duration outside the probe limit");
    return;
  }
  motor->start(direction, smoke::PWM_MAX_DUTY, durationMs, millis(), true);
  if (ledcFailureLatched) stopAll("level start failure", evlog::FaultStop);
}

InteractiveServo* selectServo(const char* name) {
  return std::strcmp(name, "bucket") == 0 ? &bucketServo : (std::strcmp(name, "fork") == 0 ? &forkServo : nullptr);
}

// `servomeasure bucket|fork`: samples the servo pad for 120 ms (blocking, USB diagnostics) and
// reports what the pin really carries: pulse count, high width and period range in microseconds.
void handleServoMeasure(char* const* tokens, size_t tokenCount) {
  InteractiveServo* servo = tokenCount == 2 ? selectServo(tokens[1]) : nullptr;
  if (servo == nullptr) { rejectCommand("use: servomeasure bucket|fork"); return; }
  if (!servo->isActive()) { rejectCommand("servo signal is off; start it first (servo <name> <angle>)"); return; }
#ifdef ESP_PLATFORM
  const uint8_t pin = servo->pin();
  enablePadReadback(pin);
  uint32_t pulses = 0, wMin = UINT32_MAX, wMax = 0, wSum = 0, pMin = UINT32_MAX, pMax = 0;
  int64_t rise = -1;
  int last = padLevel(pin);
  const int64_t start = esp_timer_get_time();
  for (int64_t now = start; now - start < 120000; now = esp_timer_get_time()) {
    const int level = padLevel(pin);
    if (level == last) continue;
    last = level;
    if (level) {
      if (rise >= 0) { const uint32_t p = static_cast<uint32_t>(now - rise); pMin = std::min(pMin, p); pMax = std::max(pMax, p); }
      rise = now;
    } else if (rise >= 0) {
      const uint32_t w = static_cast<uint32_t>(now - rise);
      ++pulses; wSum += w; wMin = std::min(wMin, w); wMax = std::max(wMax, w);
    }
  }
  Console.printf("MEASURE %s GPIO%u pulses=%lu width_us min=%lu mean=%lu max=%lu period_us min=%lu max=%lu ledc_freq=%lu expected_us=%lu\n",
                 servo->name(), pin, static_cast<unsigned long>(pulses),
                 static_cast<unsigned long>(pulses ? wMin : 0), static_cast<unsigned long>(pulses ? wSum / pulses : 0),
                 static_cast<unsigned long>(wMax), static_cast<unsigned long>(pMax ? pMin : 0),
                 static_cast<unsigned long>(pMax), static_cast<unsigned long>(ledcReadFreq(pin)),
                 static_cast<unsigned long>(servo->pulseUs()));
#else
  Console.println("MEASURE unsupported on host");
#endif
}

void handleServo(char* const* tokens, size_t tokenCount, bool fromBle) {
  if (tokenCount != 3) { rejectCommand("use: servo bucket|fork <angle>|off"); return; }
  InteractiveServo* servo = selectServo(tokens[1]);
  if (servo == nullptr) { rejectCommand("unknown servo"); return; }
  if (std::strcmp(tokens[2], "off") == 0) {
    bool released;
    { CauseScope cause(evlog::Off); released = servo->stop(); }
    if (released && !ledcFailureLatched) Console.printf("SERVO %s: signal off acknowledged\n", tokens[1]);
    else { stopAll("servo release failure", evlog::FaultStop); Console.println("SERVO release FAILED; reset required"); }
    return;
  }
  if (!actuatorStartAllowed()) return;
  if (anyMotorActive() || anyServoActive()) {
    rejectCommand("release active DC motor/servo before servo commands");
    return;
  }
  uint32_t angle = 0;
  if (!parseUnsignedInRange(tokens[2], servo->minAngle(), servo->maxAngle(), angle)) {
    rejectCommand("angle outside this servo's calibrated limits");
    return;
  }
  const uint32_t signalDurationMs = fromBle ? ble_console::MotionLimitMs : smoke::SERVO_SIGNAL_DURATION_MS;
  if (servo->start(static_cast<uint8_t>(angle), millis(), signalDurationMs) && fromBle) bleMotionActive = true;
  if (ledcFailureLatched) stopAll("servo start failure", evlog::FaultStop);
}

// servocal <bucket|fork> min|max|reset: keeps the current estimated angle (pulled inward by
// SERVO_CAL_MARGIN_DEG) as the servo's end stop. Allowed while the servo is jog-engaged.
void handleServoCal(char* const* tokens, const size_t tokenCount) {
  if (tokenCount == 1) { printServoLimits(); return; }
  InteractiveServo* servo = tokenCount == 3 ? selectServo(tokens[1]) : nullptr;
  const bool isMin = servo != nullptr && std::strcmp(tokens[2], "min") == 0;
  const bool isMax = servo != nullptr && std::strcmp(tokens[2], "max") == 0;
  const bool isReset = servo != nullptr && std::strcmp(tokens[2], "reset") == 0;
  if (!isMin && !isMax && !isReset) { rejectCommand("use: servocal bucket|fork min|max|reset"); return; }
  if (!actuatorStartAllowed()) return;
  if (anyMotorActive()) { rejectCommand("release active DC motor before servocal"); return; }
  if (servo->isActive() && !servo->isJogging()) {
    rejectCommand("servo busy with a servo command; release it before servocal");
    return;
  }
  bool saved;
  if (isReset) {
    servo->resetLimits();
    saved = persistServoLimits(*servo, true);
    Console.printf("CAL %s reset%s\n", servo->name(), saved ? "" : " (not saved)");
  } else {
    if (!servo->hasPosition()) { rejectCommand("position unknown; move the servo first"); return; }
    const int32_t estimate = (servo->estimateMdeg() + 500) / 1000;
    const int32_t value = estimate + (isMin ? smoke::SERVO_CAL_MARGIN_DEG : -smoke::SERVO_CAL_MARGIN_DEG);
    if (!(isMin ? servo->setLimits(value, servo->maxAngle()) : servo->setLimits(servo->minAngle(), value))) {
      rejectCommand("limit outside the absolute range, or span under 10 deg");
      return;
    }
    saved = persistServoLimits(*servo, false);
    Console.printf("CAL %s %s=%d%s\n", servo->name(), tokens[2], static_cast<int>(value), saved ? "" : " (not saved)");
  }
  if (ledcFailureLatched) stopAll("servo calibration failure", evlog::FaultStop);
}

bool parseSignedPercent(const char* token, int& value) {
  if (token == nullptr || token[0] == '\0') return false;
  errno = 0;
  char* end = nullptr;
  const long parsed = std::strtol(token, &end, 10);
  if (errno != 0 || end == token || *end != '\0' || parsed < -100 || parsed > 100) return false;
  value = static_cast<int>(parsed);
  return true;
}

// servojog <bucket> <fork>: both servos at once, percent of the maximum jog rate.
// A 0% value holds an engaged servo; a released servo is not engaged by 0%, so jogging
// one axis never makes the other one swing to its start estimate.
void handleServoJog(char* const* tokens, const size_t tokenCount, const bool fromBle) {
  int bucketPercent = 0, forkPercent = 0;
  auto refuse = [&](const uint8_t reason) {
    logEvent(evlog::JogRej, reason, static_cast<int16_t>(bucketPercent), static_cast<int16_t>(forkPercent));
  };
  if (tokenCount != 3) { refuse(evlog::Argc); rejectCommand("use: servojog <bucket> <fork> (-100..100)"); return; }
  if (!parseSignedPercent(tokens[1], bucketPercent) || !parseSignedPercent(tokens[2], forkPercent)) {
    bucketPercent = forkPercent = 0;
    refuse(evlog::Value);
    rejectCommand("servojog values must be integers from -100 to 100");
    return;
  }
  if (!actuatorStartAllowed()) { refuse(guardReason); return; }
  if (anyMotorActive()) { refuse(evlog::Motor); rejectCommand("release active DC motor before servojog"); return; }
  if ((bucketServo.isActive() && !bucketServo.isJogging()) || (forkServo.isActive() && !forkServo.isJogging())) {
    refuse(evlog::Busy);
    rejectCommand("servo busy with a servo command; release it before servojog");
    return;
  }
  const uint32_t nowMs = millis();
  uint8_t queueWaitMs = evlog::NotBle;
#ifdef MINI_SKIDI_BLE_CONSOLE
  if (fromBle) queueWaitMs = eventLog.noteInbox(ble_console::inboxCounters());
#endif
  const int16_t gap = eventLog.jogGap(nowMs);
  if (eventLog.jogWorthLogging(bucketPercent, forkPercent, gap)) {
    logEvent(evlog::Jog, queueWaitMs, static_cast<int16_t>(bucketPercent * 256 + (forkPercent & 0xff)), gap);
  }
  eventLog.jogSummary(nowMs, static_cast<uint16_t>(gap));
  if (bucketPercent != 0 || bucketServo.isActive()) bucketServo.jog(bucketPercent, nowMs);
  if (forkPercent != 0 || forkServo.isActive()) forkServo.jog(forkPercent, nowMs);
  if (ledcFailureLatched) { refuse(evlog::Fail); stopAll("servo jog failure", evlog::FaultStop); return; }
  if (fromBle && anyServoActive()) bleMotionActive = true;
}

void handleCommand(char* line, ConsoleSource source = ConsoleSource::Usb) {
  normalizeLowercase(line);

  constexpr size_t MAX_TOKENS = 6;
  char* tokens[MAX_TOKENS] = {};
  size_t tokenCount = 0;
  char* save = nullptr;
  for (char* token = ::strtok_r(line, " \t", &save); token != nullptr;
       token = ::strtok_r(nullptr, " \t", &save)) {
    if (tokenCount == MAX_TOKENS) {
      rejectCommand("too many fields");
      return;
    }
    tokens[tokenCount++] = token;
  }

  if (tokenCount == 0) {
    return;
  }
#ifdef MINI_SKIDI_BLE_CONSOLE
  if (std::strcmp(tokens[0], "monitor") == 0) {
    if (source == ConsoleSource::Tcp) {
      rejectCommand("monitor mode requires authenticated BLE or USB");
    } else if (tokenCount != 2 || (std::strcmp(tokens[1], "on") != 0 && std::strcmp(tokens[1], "off") != 0)) {
      rejectCommand("use: monitor on|off");
    } else if (otaInProgress) {
      rejectCommand("monitor mode cannot change during OTA");
    } else {
      const bool enable = std::strcmp(tokens[1], "on") == 0;
      if (monitorRequested && !enable) monitorStopAttemptedAtMs = millis() - MonitorStopRetryMs;
      monitorRequested = enable;
      CauseScope cause(evlog::MonitorMode);
      if (driveJogActive) stopAll("monitor transition", evlog::MonitorMode);
      if (bucketServo.isJogging()) bucketServo.stop();  // A transition never waits for a jog hold.
      if (forkServo.isJogging()) forkServo.stop();
      Console.printf("Monitor requested: %s\n", monitorRequested ? "on" : "off");
    }
    return;
  }
  if (source == ConsoleSource::Usb && tokenCount == 2 &&
      std::strcmp(tokens[0], "ble") == 0 && std::strcmp(tokens[1], "passkey") == 0) {
    // Pairing information is local and never enters mirrored output or history.
    if (ble_console::status().enabled) {
      Serial.printf("BLE passkey: %06lu\n", static_cast<unsigned long>(ble_console::passkey()));
    } else {
      Serial.println("BLE unavailable");
    }
    return;
  }
#endif
  const bool fromBle = source == ConsoleSource::Ble;
  if (tokenCount == 1 && (std::strcmp(tokens[0], "status") == 0 || std::strcmp(tokens[0], "diag") == 0)) {
    printStatus();
    return;
  }
  if (tokenCount == 1 && std::strcmp(tokens[0], "help") == 0) {
    printHelp();
    return;
  }
  if (std::strcmp(tokens[0], "log") == 0) {
    handleLog(tokens, tokenCount, source);
    return;
  }
  if (std::strcmp(tokens[0], "stop") == 0) {
    if (tokenCount == 2 && std::strcmp(tokens[1], "all") == 0) {
      logEvent(evlog::StopAll, static_cast<uint8_t>(source), static_cast<int16_t>((anyServoActive() ? 1 : 0) | (anyMotorActive() ? 2 : 0)));
    }
    handleStop(tokens, tokenCount);
    return;
  }
  if (std::strcmp(tokens[0], "servomeasure") == 0) {
    handleServoMeasure(tokens, tokenCount);
    return;
  }
  if (std::strcmp(tokens[0], "servo") == 0) {
    handleServo(tokens, tokenCount, fromBle);
    return;
  }
  if (std::strcmp(tokens[0], "servocal") == 0) {
    handleServoCal(tokens, tokenCount);
    return;
  }
  if (std::strcmp(tokens[0], "servojog") == 0) {
    handleServoJog(tokens, tokenCount, fromBle);
    return;
  }
  if (std::strcmp(tokens[0], "drivejog") == 0) {
    handleDriveJog(tokens, tokenCount, fromBle);
    return;
  }
  if (std::strcmp(tokens[0], "motor") == 0) {
    handleMotor(tokens, tokenCount, fromBle);
    return;
  }
  if (std::strcmp(tokens[0], "level") == 0) {
    if (fromBle) rejectCommand("level is unavailable over BLE");
    else handleLevel(tokens, tokenCount);
    return;
  }
  rejectCommand("unknown command");
}

void serviceSafety();

void serviceInput(Stream& input, LineInput& state, ConsoleSource source) {
  // Bound each transport's work so even a flood cannot starve timeout/fault checks.
  for (size_t count = 0; count < 32 && input.available() > 0; ++count) {
    serviceSafety();
    const int value = input.read();
    if (value < 0) break;
    const char incoming = static_cast<char>(value);
    if (incoming == '\r' || incoming == '\n') {
      if (incoming == '\n' && state.previousCR) {
        state.previousCR = false;
        continue;
      }
      state.previousCR = incoming == '\r';
      if (state.invalid) {
        rejectCommand("invalid or oversized line");
      } else {
        state.line[state.length] = '\0';
        handleCommand(state.line, source);
      }
      state.length = 0;
      state.invalid = false;
      // Give motor deadlines priority between complete commands too.
      break;
    }
    state.previousCR = false;
    if (state.invalid) continue;
    if (incoming == '\b' || value == 127) {
      if (state.length > 0) --state.length;
      continue;
    }
    if ((value < 32 && incoming != '\t') || value > 126 ||
        state.length + 1 >= SERIAL_LINE_CAPACITY) {
      state.invalid = true;
      state.length = 0;
      stopAll("invalid console input");
      continue;
    }
    state.line[state.length++] = incoming;
  }
}

void serviceSerial() { serviceInput(Serial, serialInput, ConsoleSource::Usb); }

#ifdef MINI_SKIDI_BLE_CONSOLE
void serviceBle() {
  ble_console::Command command{};
  if (!ble_console::takeCommand(command)) return;
  serviceSafety();
  if (ble_console::commandAllowed(command.session)) {
    handleCommand(command.text, ConsoleSource::Ble);
  } else {
    ++eventLog.cmdDrops;
    logEvent(evlog::CmdDrop, 1);
  }
}
#endif

void serviceTelnet() {
  if (!wirelessReady) {
    return;
  }

  if (wifiDisconnectSeen || WiFi.status() != WL_CONNECTED) {
    stopAll("WiFi disconnected");
    return;  // Service teardown runs only after PWM has been released.
  }
  if (telnetConnected && (!telnetClient || !telnetClient.connected())) {
    stopAll("TCP disconnected");
    telnetClient.stop();
    telnetConnected = false;
    telnetInput = {};
    Console.println("TCP disconnected");
  }

  if (allOutputsReleased() && telnetServer.hasClient()) {
    NetworkClient incoming = telnetServer.accept();
    if (!telnetConnected) {
      telnetClient = incoming;
      telnetClient.setNoDelay(true);
      telnetConnected = true;
      Console.println("RAW TCP connected");
      Console.println("Mini Skidi remote console; type 'help' or 'status'");
      printStatus();
    } else {
      incoming.println("BUSY - another TCP client is connected");
      incoming.stop();
    }
  }

  if (telnetConnected && telnetClient.connected()) {
    serviceInput(telnetClient, telnetInput, ConsoleSource::Tcp);
  }
}

uint32_t wifiStartedAtMs = 0;
uint8_t reportedWifiReason = 0;

bool applyWifiTxPower() {
  const auto requested = static_cast<wifi_power_t>(smoke::WIFI_TX_POWER_QUARTER_DBM);
  const bool applied = WiFi.setTxPower(requested);
  const auto actual = WiFi.getTxPower();
  if (!applied || actual != requested) {
    Console.printf("ERROR WiFi TX power: set=%s, requested=%d, actual=%d quarter-dBm\n",
                   applied ? "ok" : "failed", static_cast<int>(requested), static_cast<int>(actual));
    return false;
  }
  return true;
}

void beginWireless() {
  WiFi.persistent(false);
  const bool hostnameOk = WiFi.setHostname(smoke::OTA_HOSTNAME);
  if (!wifiEventsRegistered) {
    WiFi.onEvent(
        [](WiFiEvent_t event, WiFiEventInfo_t info) {
          if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
            lastWifiDisconnectReason = info.wifi_sta_disconnected.reason;
            wifiDisconnectSeen = true;
            Diagnostics.wifiEvent(event, info.wifi_sta_disconnected.reason);
          } else if (event == ARDUINO_EVENT_WIFI_STA_START || event == ARDUINO_EVENT_WIFI_STA_CONNECTED ||
                     event == ARDUINO_EVENT_WIFI_STA_GOT_IP || event == ARDUINO_EVENT_WIFI_STA_STOP) {
            Diagnostics.wifiEvent(event, 0);
          }
        });
    wifiEventsRegistered = true;
  }
  const bool modeOk = WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);  // One paced retry path, including reason 36.
  const auto status = WiFi.begin(smoke::WIFI_STA_SSID, smoke::WIFI_STA_PASSWORD);
  const bool powerOk = applyWifiTxPower();  // Core requires the station to be started.
  wifiStartedAtMs = millis();
  Console.printf("WiFi STA: %s; begin status=%u, hostname=%s, mode=%s, TX=%s/%d quarter-dBm\n",
                 smoke::WIFI_STA_SSID, static_cast<unsigned int>(status),
                 hostnameOk ? "ok" : "failed", modeOk ? "ok" : "failed",
                 powerOk ? "ok" : "failed", static_cast<int>(WiFi.getTxPower()));
  Diagnostics.wifiSnapshot("WIFI_START");
}

void startWirelessServices() {
  Diagnostics.startTransport();
  telnetServer.begin();
  telnetServer.setNoDelay(true);

  ArduinoOTA.setHostname(smoke::OTA_HOSTNAME);
  ArduinoOTA.setPassword(smoke::OTA_PASSWORD);
  ArduinoOTA
      .onStart([]() {
        otaInProgress = true;
        const bool ok = stopAll("OTA update started");
        Console.println(ok ? "OTA START: all motors stopped" : "OTA START: PWM release FAILED");
        Diagnostics.otaStart();
      })
      .onEnd([]() { Console.println("OTA END: rebooting"); Diagnostics.otaEnd(); })
      .onProgress([](unsigned int progress, unsigned int total) {
        Diagnostics.otaProgress(progress, total);
        const uint32_t nowMs = millis();
        if (static_cast<uint32_t>(nowMs - lastOtaProgressAtMs) >= 500) {
          const unsigned int percent =
              total == 0 ? 0 : static_cast<unsigned int>((progress * 100U) / total);
          Console.printf("OTA progress: %u%%\n", percent);
          lastOtaProgressAtMs = nowMs;
        }
      })
      .onError([](ota_error_t error) {
        Console.printf("OTA ERROR: %u; motors remain stopped\n",
                       static_cast<unsigned int>(error));
        Diagnostics.otaError(static_cast<unsigned>(error));
        otaInProgress = false;
      });
  ArduinoOTA.begin();

  const String ip = WiFi.localIP().toString();
  Console.printf("WiFi connected: %s, IP=%s\n", smoke::WIFI_STA_SSID, ip.c_str());
  Console.printf("Raw TCP: %s:%u; OTA hostname: %s.local\n", ip.c_str(),
                 smoke::TELNET_PORT, smoke::OTA_HOSTNAME);
  wirelessReady = true;
  Diagnostics.wifiSnapshot("WIFI_CONNECTED");
}

void stopWirelessServices() {
  telnetClient.stop();
  telnetConnected = false;
  telnetInput = {};
  telnetServer.end();
  ArduinoOTA.end();
  Diagnostics.stopTransport();
  wirelessReady = false;
}

#ifdef MINI_SKIDI_BLE_CONSOLE
void serviceMonitorMode() {
  if (monitorRequested == monitorActive || otaInProgress || !allOutputsReleased()) return;
  if (monitorRequested) {
    wifiDisconnectSeen = false;
    lastWifiDisconnectReason = reportedWifiReason = 0;
    monitorActive = true;
    beginWireless();
    return;
  }
  const uint32_t nowMs = millis();
  if (nowMs - monitorStopAttemptedAtMs < MonitorStopRetryMs) return;
  monitorStopAttemptedAtMs = nowMs;
  if (wirelessReady) stopWirelessServices();
  if (!WiFi.mode(WIFI_OFF)) {
    Console.println("Monitor stopping: WiFi shutdown failed; retrying");
    return;
  }
  monitorActive = false;
  wifiDisconnectSeen = false;
  Console.println("Monitor off: WiFi stopped");
}
#endif

void serviceWireless() {
  if (!allOutputsReleased()) return;
  const uint8_t reason = lastWifiDisconnectReason;
  if (reason != 0 && reason != reportedWifiReason) {
    reportedWifiReason = reason;
    const char* name = WiFi.STA.disconnectReasonName(static_cast<wifi_err_reason_t>(reason));
    Console.printf("WiFi disconnected: %u (%s); STA retry remains enabled\n",
                   reason, name[0] ? name : "UNKNOWN");
  }
  const uint32_t nowMs = millis();
  if (wirelessReady && (wifiDisconnectSeen || WiFi.status() != WL_CONNECTED)) {
    stopWirelessServices();
    wifiStartedAtMs = nowMs;
  }
  wifiDisconnectSeen = false;
  if (WiFi.status() == WL_CONNECTED) {
    if (!wirelessReady) startWirelessServices();
    return;
  }
  if (static_cast<uint32_t>(nowMs - wifiStartedAtMs) >= smoke::WIFI_RETRY_INTERVAL_MS) {
    wifiStartedAtMs = nowMs;
    // No scan/AP or tight reconnect loop. Reapply only the configured station.
    const auto status = WiFi.begin(smoke::WIFI_STA_SSID, smoke::WIFI_STA_PASSWORD);
    applyWifiTxPower();
    Diagnostics.retry(static_cast<unsigned>(status));
  }
}

void serviceNetwork() {
#ifdef MINI_SKIDI_BLE_CONSOLE
  serviceMonitorMode();
  if (!monitorActive || !monitorRequested) return;
#endif
  // OTA authenticates and writes flash before onStart; never service it powered.
  serviceWireless();
  if (wirelessReady) { Diagnostics.startTransport(); ArduinoOTA.handle(); }
}

void serviceSafety() {
#ifdef MINI_SKIDI_BLE_CONSOLE
  const auto bleStop = ble_console::takeStop();
  if (bleStop == ble_console::Stop::Requested) {
    char stopCommand[] = "stop all";
    handleCommand(stopCommand, ConsoleSource::Ble);
  } else if (bleStop == ble_console::Stop::LinkLost && bleMotionActive) {
    stopAll("BLE disconnected", evlog::LinkLost);
  }
#endif
  if (wirelessReady && (wifiDisconnectSeen || WiFi.status() != WL_CONNECTED)) {
    stopAll("WiFi disconnected");
    telnetInput = {};
  }
  const bool faultIrq = faultPending(true);
  const bool faultLow = digitalRead(smoke::PIN_ARM_FAULT) == LOW;
  const bool newFault = faultIrq || (faultLow && (!faultLevelKnown || !lastFaultLow));
  bool faultStopOk = true;
  if (faultIrq || faultLow) {
    faultObservedThisLoop = true;
    faultStopOk = stopAll("DRV8833 fault observed", evlog::FaultStop);
  }
  if (newFault) { ++observedFaultEvents; lastFaultEventAtMs = millis(); }
  if (!faultLevelKnown || faultLow != lastFaultLow || faultIrq) {
    Console.printf("FAULT GPIO%u level=%s event=%s observed=%lu at_ms=%lu stop=%s (ISR edges may coalesce)\n",
                   smoke::PIN_ARM_FAULT, faultLow ? "LOW" : "HIGH",
                   faultIrq && !faultLow ? "SHORT_PULSE" : (faultLow ? "ASSERTED" : (faultLevelKnown ? "CLEARED" : "INITIAL")),
                   static_cast<unsigned long>(observedFaultEvents), static_cast<unsigned long>(lastFaultEventAtMs),
                   faultIrq || faultLow ? (faultStopOk ? "ok" : "FAILED") : "not_needed");
  }
  faultLevelKnown = true; lastFaultLow = faultLow;
  if (ledcFailureLatched) {
    stopAll("latched LEDC failure", evlog::FaultStop);
    return;
  }
  const uint32_t nowMs = millis();
  if (driveJogActive && !anyMotorActive()) driveJogActive = false;  // Motors already stopped another way.
  if (driveJogActive && static_cast<uint32_t>(nowMs - driveJogLastMs) >= 300U) {
    stopAll("drivejog deadman", evlog::Deadman);
  }
  const bool leftOk = leftMotor.update(nowMs);
  const bool rightOk = rightMotor.update(nowMs);
  const bool armOk = armMotor.update(nowMs);
  const bool bucketOk = bucketServo.update(nowMs);
  const bool forkOk = forkServo.update(nowMs);
  if (!leftOk || !rightOk || !armOk || !bucketOk || !forkOk) stopAll("runtime LEDC failure", evlog::FaultStop);
  if (allOutputsReleased()) bleMotionActive = false;
}

}  // namespace

void setup() {
  leftMotor.beginSafe();
  rightMotor.beginSafe();
  armMotor.beginSafe();
  bucketServo.beginSafe();
  forkServo.beginSafe();
  loadServoLimits();
  eventLog.begin();

  Serial.begin(smoke::SERIAL_BAUD);
  Serial.setTxTimeoutMs(1);
  Diagnostics.begin();
  Console.println();
#ifdef MINI_SKIDI_BLE_CONSOLE
  Console.println("Mini Skidi V3.1 - BLE and USB motor console");
#else
  Console.println("Mini Skidi V3.1 - OTA/raw TCP motor console");
#endif
  Console.printf("Arduino-ESP32 %s; PWM %lu Hz/%u bit\n",
                 ESP_ARDUINO_VERSION_STR,
                 static_cast<unsigned long>(smoke::PWM_FREQUENCY_HZ),
                 smoke::PWM_RESOLUTION_BITS);

  pinMode(smoke::PIN_ARM_FAULT, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(smoke::PIN_ARM_FAULT), onFaultFalling,
                  FALLING);
  serviceSafety();

#ifdef MINI_SKIDI_BLE_CONSOLE
  Console.println(ble_console::begin() ? "BLE starting; type 'ble passkey' via USB to pair"
                                      : "BLE initialization failed; USB remains available");
#endif
  printPinMap();
  printStatus();
  printHelp();
  Console.println("READY - waiting for USB commands; CR, LF and CRLF accepted");
  Console.flush();
#ifndef MINI_SKIDI_BLE_CONSOLE
  beginWireless();
#endif
}

void loop() {
  eventLog.loopEntered(millis(), !allOutputsReleased());  // OTA flash writes stall the loop legitimately.
  Diagnostics.loopEntered();
  faultObservedThisLoop = false;
  serviceSafety();
  serviceSerial();
  serviceSafety();
#ifdef MINI_SKIDI_BLE_CONSOLE
  serviceBle();
  eventLog.pollLink(millis());
#endif
  if (wirelessReady) serviceTelnet();
  serviceSafety();
  if (allOutputsReleased()) {
#ifdef MINI_SKIDI_BLE_CONSOLE
    ble_console::pump();
#endif
    serviceNetwork();
    eventLog.service(millis(), systemQuiet());
  }
  serviceLogDump(millis());
  Console.flush();
  Diagnostics.pump();
  if (allOutputsReleased()) delay(1);  // Yield between idle polls on battery.
}
