#pragma once

#include <cstddef>
#include <cstdint>

namespace ble_console {

constexpr uint16_t MotionLimitMs = 500;
constexpr size_t CommandCapacity = 96;

struct Command {
  char text[CommandCapacity];
  uint32_t session;
};

enum class Stop { None, Requested, LinkLost };

// Read-only delivery counters of the inbox (event log evidence); they never influence behaviour.
// enqueued: commands the host task stored; busy: refused because one was already pending;
// stopBlocked: refused while a stop was pending; stale: pending command older than MaxAgeMs when
// the loop took it; unauth: pending command discarded because the link was not authenticated;
// lastAgeMs: queue wait of the command the loop took last.
struct InboxCounters {
  uint32_t enqueued, busy, stopBlocked, stale, unauth, lastAgeMs;
};

// Callers serialize access to the inbox on the BLE host and firmware tasks.
class Inbox {
 public:
  static constexpr uint32_t MaxAgeMs = 200;

  uint32_t session() const { return session_; }

  void beginSession() {
    ++session_;
    queued_ = false;
  }

  void endSession() {
    beginSession();
    if (stop_ != Stop::Requested) stop_ = Stop::LinkLost;
  }

  bool enqueue(Command command, uint32_t nowMs) {
    if (queued_ || stop_ != Stop::None) {
      ++(stop_ != Stop::None ? counters_.stopBlocked : counters_.busy);
      return false;
    }
    ++counters_.enqueued;
    command.session = session_;
    pending_ = command;
    queuedAtMs_ = nowMs;
    queued_ = true;
    return true;
  }

  void requestStop() {
    beginSession();
    stop_ = Stop::Requested;
  }

  Stop takeStop() {
    const Stop result = stop_;
    stop_ = Stop::None;
    return result;
  }

  bool take(Command& command, uint32_t nowMs, bool authorized) {
    const uint32_t age = nowMs - queuedAtMs_;
    const bool ready = queued_ && authorized && stop_ == Stop::None && age <= MaxAgeMs;
    if (ready) {
      command = pending_;
      counters_.lastAgeMs = age;
    } else if (queued_ && stop_ == Stop::None) {
      ++(authorized ? counters_.stale : counters_.unauth);
    }
    queued_ = false;
    return ready;
  }

  const InboxCounters& counters() const { return counters_; }

  bool canRun(uint32_t commandSession) const {
    return commandSession == session_ && stop_ == Stop::None;
  }

 private:
  Command pending_{};
  InboxCounters counters_{};
  uint32_t session_ = 0, queuedAtMs_ = 0;
  bool queued_ = false;
  Stop stop_ = Stop::None;
};

// A connected peer that has not authenticated is cut after UnauthenticatedTimeoutMs
// so advertising resumes. The value must exceed the webapp's 30 s authenticate
// window, otherwise a first-time Android pairing could be interrupted. Callers
// serialize access. The wrap-safe signed difference also tolerates a `now`
// sampled slightly before connect() ran on another task.
class AuthWatchdog {
 public:
  static constexpr uint32_t UnauthenticatedTimeoutMs = 45000;

  void connect(uint32_t nowMs) {
    connectedAtMs_ = nowMs;
    active_ = true;
  }

  void disconnect() { active_ = false; }

  bool expired(uint32_t nowMs, bool authenticated) const {
    return active_ && !authenticated &&
           static_cast<int32_t>(nowMs - connectedAtMs_) > static_cast<int32_t>(UnauthenticatedTimeoutMs);
  }

 private:
  uint32_t connectedAtMs_ = 0;
  bool active_ = false;
};

// Plain integers recorded by the BLE host task. -1 means "not seen yet on this
// link"; repeatPairing and disconnectReason persist across links.
struct Diagnostics {
  int securityInitiate;    // ble_gap_security_initiate() return code
  int encStatus;           // last ENC_CHANGE status
  unsigned encFlags;       // sec_state at ENC_CHANGE: 1 encrypted, 2 authenticated, 4 bonded
  int passkeyAction;       // last PASSKEY_ACTION action
  unsigned repeatPairing;  // REPEAT_PAIRING events since boot
  int disconnectReason;    // last DISCONNECT reason
};

struct Status {
  bool enabled;
  bool connected;
  bool authenticated;
  uint16_t intervalUnits;  // 1.25 ms
  uint16_t supervisionUnits;  // 10 ms
  Diagnostics diagnostics;
};

bool begin();
uint32_t passkey();
Status status();
InboxCounters inboxCounters();
Stop takeStop();
bool takeCommand(Command& command);
bool commandAllowed(uint32_t session);
void append(const char* bytes, size_t count);
void pump();  // Call with all actuator outputs released.

}  // namespace ble_console
