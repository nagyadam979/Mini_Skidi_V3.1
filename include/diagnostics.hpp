#pragma once

#include <Arduino.h>
#include <ArduinoOTA.h>
#include <WiFi.h>
#include <esp_arduino_version.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <lwip/sockets.h>
#include <cstdarg>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include "smoke_config.hpp"

namespace diagnostic {

// RTC RAM is best effort across supported resets, not durable storage. Checksum is
// committed last: a reset during an update produces an invalid record, not false evidence.
struct RetainedOta {
  uint32_t magic, version, boot, stage, bytes, total, elapsed, error, checksum;
};
RTC_NOINIT_ATTR inline volatile RetainedOta retained;
inline RetainedOta readRetained() {
  return {retained.magic, retained.version, retained.boot, retained.stage, retained.bytes,
          retained.total, retained.elapsed, retained.error, retained.checksum};
}
inline uint32_t checksum(const RetainedOta& value) {
  uint32_t hash = 2166136261U;
  for (uint32_t word : {value.magic, value.version, value.boot, value.stage, value.bytes,
                        value.total, value.elapsed, value.error}) {
    for (unsigned byte = 0; byte < 4; ++byte) {
      hash = (hash ^ (word & 255U)) * 16777619U;
      word >>= 8;
    }
  }
  return hash;
}
inline portMUX_TYPE wifiQueueMux = portMUX_INITIALIZER_UNLOCKED;

class Log {
 public:
  static constexpr size_t HISTORY_SIZE = 64;
  static constexpr size_t TEXT_SIZE = 384;
  struct Record { uint32_t seq = 0, ms = 0; char text[TEXT_SIZE] = {}; };

  void begin() {
    boot_ = esp_random();
    if (boot_ == 0) boot_ = 1;
    const RetainedOta previous = readRetained();
    const bool valid = previous.magic == 0x534b4447 && previous.version == 1 &&
                       previous.checksum == checksum(previous) && previous.stage <= 4;
    event("BOOT build=%s_%s core=%s reset=%u(%s) rtc_valid=%u prev_boot=%08lx prev_ota_stage=%lu prev_bytes=%lu prev_total=%lu prev_elapsed_ms=%lu prev_error=%lu",
          __DATE__, __TIME__, ESP_ARDUINO_VERSION_STR, static_cast<unsigned>(esp_reset_reason()), resetName(esp_reset_reason()), valid,
          static_cast<unsigned long>(valid ? previous.boot : 0), static_cast<unsigned long>(valid ? previous.stage : 0),
          static_cast<unsigned long>(valid ? previous.bytes : 0), static_cast<unsigned long>(valid ? previous.total : 0),
          static_cast<unsigned long>(valid ? previous.elapsed : 0), static_cast<unsigned long>(valid ? previous.error : 0));
    bootRecord_ = history_[(nextSeq_ - 1) % HISTORY_SIZE];
    haveBoot_ = true;
    retain(0, 0);
  }

  void event(const char* format, ...) {
    va_list args; va_start(args, format); record(false, format, args); va_end(args);
  }
  void priority(const char* format, ...) {
    va_list args; va_start(args, format); record(true, format, args); va_end(args);
  }
  void console(const char* text) { if (text[0]) event("LOG %s", text); }
  void consoleDrop(size_t bytes) { consoleDrops_ += static_cast<uint32_t>(bytes); }
  void consoleTransportDrop(bool tcp, size_t bytes) {
    if (tcp) tcpDrops_ += static_cast<uint32_t>(bytes); else serialDrops_ += static_cast<uint32_t>(bytes);
  }

  // Called only from the WiFi event task: no formatting, sockets, allocation or log recursion.
  void wifiEvent(uint32_t eventId, uint8_t reason) {
    portENTER_CRITICAL(&wifiQueueMux);
    if (wifiCount_ == 8) ++wifiQueueDrops_;
    else {
      wifiQueue_[(wifiHead_ + wifiCount_) % 8] = {eventId, millis(), reason};
      ++wifiCount_;
    }
    portEXIT_CRITICAL(&wifiQueueMux);
  }

  void loopEntered() {
    const uint32_t now = millis();
    if (haveLoop_ && now - lastLoop_ > maxLoopGap_) maxLoopGap_ = now - lastLoop_;
    lastLoop_ = now; haveLoop_ = true;
  }

  void wifiSnapshot(const char* label) {
    uint8_t bssid[6] = {};
    if (WiFi.status() == WL_CONNECTED) WiFi.BSSID(bssid);
    event("%s status=%u rssi=%d channel=%ld bssid=%02x:%02x:%02x:%02x:%02x:%02x ip=%s tx_qdbm=%d sleep=%u disconnects=%lu retries=%lu",
          label, static_cast<unsigned>(WiFi.status()), WiFi.RSSI(), static_cast<long>(WiFi.channel()),
          bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5], (WiFi.getMode() == WIFI_AP ? WiFi.softAPIP() : WiFi.localIP()).toString().c_str(),
          static_cast<int>(WiFi.getTxPower()), static_cast<unsigned>(WiFi.getSleep()),
          static_cast<unsigned long>(wifiDisconnects_), static_cast<unsigned long>(retries_));
  }
  void retry(unsigned status) { ++retries_; event("WIFI_RETRY count=%lu begin_status=%u", static_cast<unsigned long>(retries_), status); }

  // Open/bind only from the idle network-service path. Pump never reconfigures WiFi.
  void startTransport() {
    if (socket_ >= 0) return;
    if (openAttempted_ && millis() - lastOpenAttempt_ < 1000) return;
    openAttempted_ = true; lastOpenAttempt_ = millis();
    socket_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket_ < 0) { ++socketErrors_; event("DIAG socket_failed errno=%d", errno); return; }
    sockaddr_in address = {};
    address.sin_family = AF_INET; address.sin_port = htons(smoke::DIAGNOSTIC_PORT);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(socket_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) {
      ++socketErrors_; event("DIAG bind_failed errno=%d", errno);
      ::lwip_close(socket_); socket_ = -1;
    }
  }
  void stopTransport() {
    if (socket_ >= 0) ::lwip_close(socket_);
    socket_ = -1; watching_ = false; urgentPending_ = false; openAttempted_ = false; sendBackoff_ = false;
  }

  // Fixed work per invocation: at most 4 callback events, 2 received packets,
  // and 4 sent packets. Every network operation uses MSG_DONTWAIT.
  void pump() {
    drainWifi();
    const uint32_t now = millis();
    if (watching_ && now - renewedAt_ >= smoke::DIAGNOSTIC_LEASE_MS) {
      watching_ = false; urgentPending_ = false; event("DIAG lease_expired");
    }
    if (socket_ < 0) return;
    for (unsigned work = 0; work < 2; ++work) {
      char input[32]; sockaddr_in source = {}; socklen_t sourceLength = sizeof(source);
      const int received = ::recvfrom(socket_, input, sizeof(input), MSG_DONTWAIT,
                                      reinterpret_cast<sockaddr*>(&source), &sourceLength);
      if (received < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK) ++receiveErrors_;
        break;
      }
      const bool same = watching_ && source.sin_addr.s_addr == peer_.sin_addr.s_addr && source.sin_port == peer_.sin_port;
      if (matches(input, received, "SKIDI_DIAG WATCH\n")) {
        if (!same) {
          peer_ = source; watching_ = true; bootPending_ = haveBoot_; sendBackoff_ = false;
          event("DIAG subscribed history=%u overwritten=%lu send_drops=%lu", static_cast<unsigned>(count_),
                static_cast<unsigned long>(overwritten_), static_cast<unsigned long>(sendDrops_));
          cursor_ = nextSeq_ - static_cast<uint32_t>(count_);
        }
        renewedAt_ = now;
      } else if (same && matches(input, received, "SKIDI_DIAG KEEP\n")) renewedAt_ = now;
      else if (same && matches(input, received, "SKIDI_DIAG STOP\n")) { watching_ = false; urgentPending_ = false; }
      else ++rejectedPackets_;
    }
    if (!watching_) return;
    if (now - lastHeartbeat_ >= 1000) { lastHeartbeat_ = now; heartbeat(); }
    if (sendBackoff_ && now - lastSendFailureAt_ < 10) return;
    sendBackoff_ = false;
    unsigned sent = 0;
    if (urgentPending_) {
      if (!sendRecord(urgent_)) return;
      urgentPending_ = false; ++sent;
    }
    if (bootPending_ && sent < 4) {
      if (!sendRecord(bootRecord_)) return;
      bootPending_ = false; ++sent;
    }
    uint32_t pending = nextSeq_ - cursor_;
    if (pending > count_) {
      replayLost_ += pending - static_cast<uint32_t>(count_);
      cursor_ = nextSeq_ - static_cast<uint32_t>(count_);
    }
    for (; sent < 4 && cursor_ != nextSeq_; ++sent, ++cursor_) {
      const Record& entry = history_[cursor_ % HISTORY_SIZE];
      if (!sendRecord(entry)) return; // Keep this original seq for the next attempt.
      // Priority copies may repeat in history; receiver deduplicates seq.
    }
  }

  void otaStart() {
    drainWifi();
    otaActive_ = true;
    ++otaStarts_; otaAt_ = lastProgressAt_ = lastChangedAt_ = millis();
    otaBytes_ = otaTotal_ = maxProgressGap_ = 0; otaStage_ = 1;
    retain(1, 0);
    priority("OTA_START count=%lu core_timeout_ms=1000 heap=%u min_heap=%u rssi=%d wifi_reason=%u",
             static_cast<unsigned long>(otaStarts_), esp_get_free_heap_size(), esp_get_minimum_free_heap_size(), WiFi.RSSI(), lastReason_);
    pump();
  }
  void otaProgress(uint32_t bytes, uint32_t total) {
    const uint32_t now = millis();
    const uint32_t gap = now - lastCallbackAt_;
    if (otaStage_ == 2 && gap > maxProgressGap_) maxProgressGap_ = gap;
    lastCallbackAt_ = now;
    if (bytes != otaBytes_) lastChangedAt_ = now;
    otaBytes_ = bytes; otaTotal_ = total; otaStage_ = 2; retain(2, 0);
    if (now - lastProgressAt_ >= 250 || bytes == total) {
      lastProgressAt_ = now;
      event("OTA_PROGRESS bytes=%lu total=%lu elapsed_ms=%lu rate_Bps=%lu stall_ms=%lu callback_gap_max_ms=%lu heap=%u",
            static_cast<unsigned long>(bytes), static_cast<unsigned long>(total), static_cast<unsigned long>(now - otaAt_),
            static_cast<unsigned long>(rate(now)), static_cast<unsigned long>(now - lastChangedAt_), static_cast<unsigned long>(maxProgressGap_), esp_get_free_heap_size());
    }
    pump();
  }
  void otaEnd() { otaStage_ = 3; retain(3, 0); otaResult("OTA_END", 0, false); otaActive_ = false; pump(); }
  void otaError(unsigned error) {
    // CONNECT/RECEIVE may be followed by a secondary END error for the same transfer.
    const bool prestart = error == OTA_AUTH_ERROR || error == OTA_BEGIN_ERROR;
    if (prestart) {
      otaAt_ = lastChangedAt_ = millis();
      otaBytes_ = otaTotal_ = maxProgressGap_ = 0;
    }
    ++otaErrors_; otaStage_ = 4; retain(4, error);
    otaResult("OTA_ERROR", error, prestart); otaActive_ = false; pump();
  }

  void summary(char* output, size_t capacity) const {
    std::snprintf(output, capacity, "DIAG boot=%08lx events=%lu overwritten=%lu send_drops=%lu last_send_errno=%d rejected=%lu replay_lost=%lu console_drop_bytes=%lu serial_drop_bytes=%lu tcp_drop_bytes=%lu socket_errors=%lu rx_errors=%lu loop_gap_max_ms=%lu watcher=%u",
                  static_cast<unsigned long>(boot_), static_cast<unsigned long>(nextSeq_ - 1), static_cast<unsigned long>(overwritten_),
                  static_cast<unsigned long>(sendDrops_), lastSendErrno_, static_cast<unsigned long>(rejectedPackets_), static_cast<unsigned long>(replayLost_),
                  static_cast<unsigned long>(consoleDrops_), static_cast<unsigned long>(serialDrops_), static_cast<unsigned long>(tcpDrops_), static_cast<unsigned long>(socketErrors_), static_cast<unsigned long>(receiveErrors_), static_cast<unsigned long>(maxLoopGap_), watching_);
  }

 private:
  struct WifiEvent { uint32_t id, at; uint8_t reason; };
  static bool matches(const char* bytes, int length, const char* command) {
    return length == static_cast<int>(std::strlen(command)) && std::memcmp(bytes, command, static_cast<size_t>(length)) == 0;
  }
  static const char* resetName(esp_reset_reason_t reason) {
    switch (reason) {
      case ESP_RST_POWERON: return "POWERON";
      case ESP_RST_EXT: return "EXTERNAL";
      case ESP_RST_SW: return "SOFTWARE";
      case ESP_RST_PANIC: return "PANIC";
      case ESP_RST_INT_WDT: return "INT_WDT";
      case ESP_RST_TASK_WDT: return "TASK_WDT";
      case ESP_RST_WDT: return "WDT";
      case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
      case ESP_RST_BROWNOUT: return "BROWNOUT";
      case ESP_RST_SDIO: return "SDIO";
      case ESP_RST_USB: return "USB";
      case ESP_RST_JTAG: return "JTAG";
      case ESP_RST_EFUSE: return "EFUSE";
      case ESP_RST_PWR_GLITCH: return "PWR_GLITCH";
      case ESP_RST_CPU_LOCKUP: return "CPU_LOCKUP";
      default: return "UNKNOWN";
    }
  }
  static const char* otaErrorName(unsigned error) {
    switch (error) {
      case OTA_AUTH_ERROR: return "AUTH";
      case OTA_BEGIN_ERROR: return "BEGIN";
      case OTA_CONNECT_ERROR: return "CONNECT";
      case OTA_RECEIVE_ERROR: return "RECEIVE";
      case OTA_END_ERROR: return "END";
      default: return "UNKNOWN";
    }
  }
  void record(bool urgent, const char* format, va_list args) {
    Record& entry = history_[nextSeq_ % HISTORY_SIZE];
    entry.seq = nextSeq_++; entry.ms = millis();
    const int length = std::vsnprintf(entry.text, sizeof(entry.text), format, args);
    if (length < 0) entry.text[0] = '\0';
    else if (static_cast<size_t>(length) >= sizeof(entry.text)) ++textTruncations_;
    // One event per datagram; embedded CR/LF cannot forge a second header.
    for (char* c = entry.text; *c; ++c) if (*c == '\r' || *c == '\n') *c = ' ';
    size_t end = std::strlen(entry.text);
    while (end && entry.text[end - 1] == ' ') entry.text[--end] = '\0';
    if (count_ < HISTORY_SIZE) ++count_; else ++overwritten_;
    if (urgent) { urgent_ = entry; urgentPending_ = true; sendBackoff_ = false; }
  }
  void drainWifi() {
    for (unsigned work = 0; work < 4; ++work) {
      WifiEvent next = {}; bool found = false;
      portENTER_CRITICAL(&wifiQueueMux);
      if (wifiCount_) { next = wifiQueue_[wifiHead_]; wifiHead_ = (wifiHead_ + 1) % 8; --wifiCount_; found = true; }
      portEXIT_CRITICAL(&wifiQueueMux);
      if (!found) break;
      if (next.id == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) { ++wifiDisconnects_; lastReason_ = next.reason; }
      const char* name = next.reason ? WiFi.STA.disconnectReasonName(static_cast<wifi_err_reason_t>(next.reason)) : "NONE";
      event("WIFI_EVENT id=%lu event_ms=%lu reason=%u(%s) disconnects=%lu status=%u rssi=%d",
            static_cast<unsigned long>(next.id), static_cast<unsigned long>(next.at), next.reason, name[0] ? name : "UNKNOWN", static_cast<unsigned long>(wifiDisconnects_),
            static_cast<unsigned>(WiFi.status()), WiFi.RSSI());
    }
  }
  bool sendRecord(const Record& entry) {
    char packet[512];
    const int length = std::snprintf(packet, sizeof(packet), "SKIDI_DIAG boot=%08lx seq=%lu ms=%lu %s\n",
                                     static_cast<unsigned long>(boot_), static_cast<unsigned long>(entry.seq),
                                     static_cast<unsigned long>(entry.ms), entry.text);
    if (length < 0 || static_cast<size_t>(length) >= sizeof(packet)) lastSendErrno_ = EMSGSIZE;
    else {
      const int sent = ::sendto(socket_, packet, static_cast<size_t>(length), MSG_DONTWAIT,
                                reinterpret_cast<const sockaddr*>(&peer_), sizeof(peer_));
      if (sent == length) return true;
      lastSendErrno_ = sent < 0 ? errno : EIO;
    }
    ++sendDrops_;  // Failed attempts, not discarded history records.
    sendBackoff_ = true; lastSendFailureAt_ = millis();
    return false;
  }

  uint32_t rate(uint32_t now) const {
    const uint32_t elapsed = now - otaAt_;
    return elapsed ? static_cast<uint32_t>(static_cast<uint64_t>(otaBytes_) * 1000 / elapsed) : 0;
  }
  void heartbeat() {
    uint32_t wifiDrops;
    portENTER_CRITICAL(&wifiQueueMux); wifiDrops = wifiQueueDrops_; portEXIT_CRITICAL(&wifiQueueMux);
    const uint32_t gap = haveLoop_ ? millis() - lastLoop_ : 0;
    if (gap > maxLoopGap_) maxLoopGap_ = gap;
    event("HEARTBEAT heap=%u min_heap=%u largest=%u rssi=%d wifi=%u reason=%u loop_gap_ms=%lu loop_gap_max_ms=%lu ota_stage=%u ota_bytes=%lu ota_stall_ms=%lu",
          esp_get_free_heap_size(), esp_get_minimum_free_heap_size(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), WiFi.RSSI(), static_cast<unsigned>(WiFi.status()), lastReason_,
          static_cast<unsigned long>(gap), static_cast<unsigned long>(maxLoopGap_), otaStage_, static_cast<unsigned long>(otaBytes_),
          static_cast<unsigned long>((otaStage_ == 1 || otaStage_ == 2) ? millis() - lastChangedAt_ : 0));
    event("COUNTERS overwrite=%lu send_drops=%lu last_send_errno=%d wifi_queue_drops=%lu console_drop_bytes=%lu serial_drop_bytes=%lu tcp_drop_bytes=%lu rejected=%lu replay_lost=%lu text_truncated=%lu rx_errors=%lu socket_errors=%lu",
          static_cast<unsigned long>(overwritten_), static_cast<unsigned long>(sendDrops_), lastSendErrno_, static_cast<unsigned long>(wifiDrops),
          static_cast<unsigned long>(consoleDrops_), static_cast<unsigned long>(serialDrops_), static_cast<unsigned long>(tcpDrops_), static_cast<unsigned long>(rejectedPackets_),
          static_cast<unsigned long>(replayLost_), static_cast<unsigned long>(textTruncations_), static_cast<unsigned long>(receiveErrors_), static_cast<unsigned long>(socketErrors_));

  }
  void retain(uint32_t stage, unsigned error) {
    const RetainedOta next = {0x534b4447, 1, boot_, stage, otaBytes_, otaTotal_, stage ? millis() - otaAt_ : 0, error, 0};
    retained.magic = 0;
    __asm__ __volatile__("" ::: "memory");
    retained.version = next.version; retained.boot = next.boot; retained.stage = next.stage;
    retained.bytes = next.bytes; retained.total = next.total; retained.elapsed = next.elapsed;
    retained.error = next.error; retained.checksum = checksum(next);
    __asm__ __volatile__("" ::: "memory");
    retained.magic = next.magic;
  }
  void otaResult(const char* label, unsigned error, bool prestart) {
    drainWifi();
    const uint32_t now = millis();
    priority("%s error=%u(%s) phase=%s bytes=%lu total=%lu elapsed_ms=%lu rate_Bps=%lu stall_ms=%lu callback_gap_max_ms=%lu starts=%lu errors=%lu heap=%u min_heap=%u largest=%u wifi_reason=%u rssi=%d",
             label, error, otaStage_ == 3 ? "NONE" : otaErrorName(error), prestart ? "prestart" : "transfer", static_cast<unsigned long>(otaBytes_), static_cast<unsigned long>(otaTotal_),
             static_cast<unsigned long>(now - otaAt_), static_cast<unsigned long>(rate(now)), static_cast<unsigned long>(now - lastChangedAt_),
             static_cast<unsigned long>(maxProgressGap_), static_cast<unsigned long>(otaStarts_), static_cast<unsigned long>(otaErrors_),
             esp_get_free_heap_size(), esp_get_minimum_free_heap_size(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), lastReason_, WiFi.RSSI());
  }

  Record history_[HISTORY_SIZE], urgent_, bootRecord_;
  uint32_t boot_ = 0, nextSeq_ = 1, cursor_ = 1;
  size_t count_ = 0;
  int socket_ = -1;
  sockaddr_in peer_ = {};
  bool watching_ = false, urgentPending_ = false, haveLoop_ = false, otaActive_ = false;
  bool haveBoot_ = false, bootPending_ = false, openAttempted_ = false;
  uint32_t lastOpenAttempt_ = 0;
  bool sendBackoff_ = false;
  uint32_t lastSendFailureAt_ = 0;
  int lastSendErrno_ = 0;
  uint32_t renewedAt_ = 0, lastHeartbeat_ = 0, lastLoop_ = 0, maxLoopGap_ = 0;
  uint32_t overwritten_ = 0, sendDrops_ = 0, rejectedPackets_ = 0, replayLost_ = 0;
  uint32_t consoleDrops_ = 0, serialDrops_ = 0, tcpDrops_ = 0, textTruncations_ = 0, socketErrors_ = 0, receiveErrors_ = 0;
  WifiEvent wifiQueue_[8] = {};
  uint8_t wifiHead_ = 0, wifiCount_ = 0;
  uint32_t wifiQueueDrops_ = 0, wifiDisconnects_ = 0, retries_ = 0;
  uint8_t lastReason_ = 0, otaStage_ = 0;
  uint32_t otaStarts_ = 0, otaErrors_ = 0, otaAt_ = 0, otaBytes_ = 0, otaTotal_ = 0;
  uint32_t lastProgressAt_ = 0, lastCallbackAt_ = 0, lastChangedAt_ = 0, maxProgressGap_ = 0;
};
}  // namespace diagnostic
