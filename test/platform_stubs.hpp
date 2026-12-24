#pragma once
// Host-only substitutes for platform I/O. The parser and motor logic come from main.cpp.
#include <cassert>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <utility>
#include <deque>
#include <map>
#include <mutex>
#include <cstring>
#include <cerrno>
#include <cstdio>
using String = std::string;
constexpr int OUTPUT = 1, INPUT_PULLUP = 2, LOW = 0, HIGH = 1, FALLING = 2;
#define IRAM_ATTR
#define ESP_ARDUINO_VERSION_STR "host-test"
inline uint32_t clockMs = 0;
inline int faultPinValue = HIGH;
inline bool failAttach = false, failWrite = false, failDetach = false;
inline int serialSpace = 128, tcpWriteLimit = 128;
inline std::string tcpOutput;
inline unsigned attachCalls = 0, detachCalls = 0, ledcReadCalls = 0, ledcReadFreqCalls = 0;
inline int ledcReadOverride = -1;
inline int pinDuty[32] = {};
inline bool pinAttached[32] = {};
inline uint32_t pinFrequency[32] = {};
inline uint8_t pinResolution[32] = {};
inline std::vector<std::string> electricalEvents;
inline uint32_t millis() { return clockMs; }
inline void pinMode(uint8_t, int) {}
inline void digitalWrite(uint8_t pin, int value) {
  if (!pinAttached[pin]) pinDuty[pin] = value;
  electricalEvents.push_back("gpio");
}
inline int digitalRead(uint8_t pin) { assert(pin == 20); return faultPinValue; }  // smoke::PIN_ARM_FAULT.
// -1: derive the pad level from what the stub drivers put on the pin.
inline int padLevelOverride = -1;
using gpio_num_t = int;
inline unsigned padInputEnableCalls = 0;
inline void gpio_input_enable(gpio_num_t pin) { assert(pinAttached[pin]); ++padInputEnableCalls; }
inline int gpio_get_level(gpio_num_t pin) {
  return padLevelOverride >= 0 ? padLevelOverride : (pinDuty[pin] != 0 ? 1 : 0);
}
inline int digitalPinToInterrupt(int pin) { return pin; }
inline void attachInterrupt(int, void (*)(), int) {}
inline void delayMicroseconds(uint16_t) {}
inline void delay(uint32_t milliseconds) { clockMs += milliseconds; }
inline bool ledcAttach(uint8_t pin, uint32_t frequency, uint8_t resolution) {
  ++attachCalls;
  if (failAttach) return false;
  pinAttached[pin] = true;
  pinFrequency[pin] = frequency;
  pinResolution[pin] = resolution;
  unsigned channels = 0;
  for (bool attached : pinAttached) channels += attached;
  assert(channels <= 6);
  return true;
}
inline bool ledcWrite(uint8_t pin, uint32_t duty) {
  electricalEvents.push_back("pwm");
  if (failWrite) return false;
  assert(pinAttached[pin]);
  pinDuty[pin] = static_cast<int>(duty);
  return true;
}
inline uint32_t ledcRead(uint8_t pin) {
  ++ledcReadCalls;
  if (ledcReadOverride >= 0) return static_cast<uint32_t>(ledcReadOverride);
  if (!pinAttached[pin]) return 0;
  const uint32_t duty = static_cast<uint32_t>(pinDuty[pin]);
  return duty == (1U << pinResolution[pin]) - 1 ? duty + 1 : duty;
}
inline uint32_t ledcReadFreq(uint8_t pin) {
  ++ledcReadFreqCalls;
  return pinAttached[pin] && pinDuty[pin] ? pinFrequency[pin] : 0;
}
inline bool ledcDetach(uint8_t pin) {
  ++detachCalls;
  electricalEvents.push_back("detach");
  if (failDetach) return false;
  pinAttached[pin] = false;
  return true;
}
struct Stream {
  std::string input, output;
  size_t position = 0;
  virtual ~Stream() = default;
  virtual int available() { return static_cast<int>(input.size() - position); }
  virtual int read() { return available() ? static_cast<unsigned char>(input[position++]) : -1; }
  void print(const char* text) { electricalEvents.push_back("log"); output += text; }
  void println(const char* text = "") { print(text); output += '\n'; }
  template <typename... Args>
  void printf(const char* format, Args... args) {
    char buffer[256];
    std::snprintf(buffer, sizeof(buffer), format, args...);
    print(buffer);
  }
  void begin(uint32_t) {}
  void setTxTimeoutMs(uint32_t) {}
  int availableForWrite() { return serialSpace; }
  size_t write(const uint8_t* data, size_t count) {
    electricalEvents.push_back("log"); output.append(reinterpret_cast<const char*>(data), count); return count;
  }
  void feed(const std::string& text) { input += text; }
};
inline Stream Serial;
struct NetworkClient : Stream {
  bool online = false;
  explicit operator bool() const { return online; }
  bool connected() { return online; }
  int fd() { return 1; }
  void setNoDelay(bool) {}
  void stop() { online = false; }
};
struct NetworkServer {
  explicit NetworkServer(uint16_t) {}
  unsigned begins = 0, ends = 0;
  void begin() { ++begins; }
  void end() { ++ends; }
  void setNoDelay(bool) {}
  bool hasClient() { return false; }
  NetworkClient accept() { return {}; }
};
constexpr int WIFI_OFF = 0, WIFI_STA = 1, WIFI_AP = 2, WL_CONNECTED = 3;
constexpr int ARDUINO_EVENT_WIFI_AP_START = 10, ARDUINO_EVENT_WIFI_AP_STOP = 11, ARDUINO_EVENT_WIFI_AP_STACONNECTED = 12, ARDUINO_EVENT_WIFI_AP_STADISCONNECTED = 13;
constexpr int ARDUINO_EVENT_WIFI_STA_DISCONNECTED = 4;
constexpr int ARDUINO_EVENT_WIFI_STA_START = 5, ARDUINO_EVENT_WIFI_STA_CONNECTED = 6;
constexpr int ARDUINO_EVENT_WIFI_STA_GOT_IP = 7, ARDUINO_EVENT_WIFI_STA_STOP = 8;
using WiFiEvent_t = int;
using wifi_err_reason_t = int;
using wifi_power_t = int8_t;
struct WiFiEventInfo_t { struct { uint8_t reason; } wifi_sta_disconnected; };
struct IPAddress { bool ap = false; String toString() const { return ap ? "192.168.4.1" : "192.0.2.1"; } };
struct FakeWiFi {
  int state = 0, modeValue = 0;
  unsigned apBegins = 0;
  bool failApStart = false, failModeAp = false;
  unsigned begins = 0, powerSets = 0, offAttempts = 0, eventRegistrations = 0;
  wifi_power_t txPower = 78;
  bool failPowerSet = false, mismatchPowerReadback = false, failModeOff = false;
  bool hostnameSet = false, autoReconnect = true, persist = true;
  std::string configuredSSID, configuredPassword;
  void (*event)(WiFiEvent_t, WiFiEventInfo_t) = nullptr;
  struct AccessPoint { bool running = false; bool started() const { return running; } } AP;
  struct Station {
    const char* disconnectReasonName(wifi_err_reason_t reason) { return reason == 36 ? "STA_LEAVING" : "UNKNOWN"; }
  } STA;
  bool mode(int mode) {
    if (mode == WIFI_OFF) {
      ++offAttempts;
      if (failModeOff) return false;
      state = 0; AP.running = false;
    } else {
      assert((mode == WIFI_STA || mode == WIFI_AP) && hostnameSet);
      if (mode == WIFI_AP && failModeAp) return false;
    }
    modeValue = mode;
    return true;
  }
  bool setHostname(const char*) { hostnameSet = true; return true; }
  void persistent(bool value) { persist = value; }
  void setAutoReconnect(bool value) { autoReconnect = value; }
  void onEvent(void (*fn)(WiFiEvent_t, WiFiEventInfo_t), int = 0) { event = fn; ++eventRegistrations; }
  int begin(const char* ssid, const char* password) {
    ++begins; configuredSSID = ssid; configuredPassword = password; return state;
  }
  bool softAP(const char* ssid, const char* password) {
    ++apBegins; configuredSSID = ssid; configuredPassword = password;
    assert(modeValue == WIFI_AP && std::strlen(password) >= 8);
    AP.running = !failApStart;
    return !failApStart;
  }
  IPAddress softAPIP() { return {true}; }
  bool setTxPower(wifi_power_t power) {
    assert(begins + apBegins > powerSets); // Every setting must follow a fresh begin().
    ++powerSets;
    if (failPowerSet) return false;
    txPower = power;
    return true;
  }
  wifi_power_t getTxPower() { return mismatchPowerReadback ? 78 : txPower; }
  int status() { return state; }
  int getMode() { return modeValue; }
  String SSID() { return configuredSSID; }
  IPAddress localIP() { return {}; }
  int RSSI() { return -55; }
  int32_t channel() { return 6; }
  uint8_t* BSSID(uint8_t* bytes) { for (int i = 0; i < 6; ++i) bytes[i] = static_cast<uint8_t>(i); return bytes; }
  int getSleep() { return 1; }
};
inline FakeWiFi WiFi;
using ota_error_t = int;
struct FakeOTA {
  unsigned handles = 0, begins = 0, ends = 0;
  std::function<void()> start, endCallback;
  std::function<void(unsigned int, unsigned int)> progress;
  std::function<void(int)> error;
  void setHostname(const char*) {}
  void setPassword(const char*) {}
  FakeOTA& onStart(std::function<void()> fn) { start = std::move(fn); return *this; }
  FakeOTA& onEnd(std::function<void()> fn) { endCallback = std::move(fn); return *this; }
  FakeOTA& onProgress(std::function<void(unsigned, unsigned)> fn) { progress = std::move(fn); return *this; }
  FakeOTA& onError(std::function<void(int)> fn) { error = std::move(fn); return *this; }
  void begin() { ++begins; }
  void end() { ++ends; }
  void handle() { ++handles; }
};
inline FakeOTA ArduinoOTA;

// NVS stand-in: `store` is the calibration flash (namespace "skidical", uint8_t values) and `blobs` the
// event log flash (namespace "skidilog": blob and uint32 keys). Both survive a simulated reboot.
// failBegin/failPut/failBlobPut simulate a flash failure.
struct Preferences {
  static inline std::map<std::string, uint8_t> store;
  static inline std::map<std::string, std::vector<uint8_t>> blobs;
  static inline bool failBegin = false, failPut = false, failBlobPut = false;
  static inline unsigned puts = 0, removes = 0, blobPuts = 0, blobRemoves = 0, blobBegins = 0, resetPuts = 0;
  bool logNamespace = false;
  bool begin(const char* name, bool = false) {
    logNamespace = std::strcmp(name, "skidilog") == 0;
    assert(logNamespace || std::strcmp(name, "skidical") == 0);
    if (logNamespace) ++blobBegins;
    return !failBegin;
  }
  void end() {}
  uint8_t getUChar(const char* key, uint8_t fallback = 0) {
    const auto found = store.find(key);
    return found == store.end() ? fallback : found->second;
  }
  size_t putUChar(const char* key, uint8_t value) {
    if (failPut) return 0;
    ++puts; store[key] = value; return 1;
  }
  size_t putBytes(const char* key, const void* data, size_t length) {
    assert(logNamespace);
    if (failBlobPut) return 0;
    if (std::strcmp(key, "rst") == 0) ++resetPuts; else ++blobPuts;  // blobPuts counts log saves only.
    blobs[key].assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + length);
    return length;
  }
  size_t getBytesLength(const char* key) {
    const auto found = blobs.find(key);
    return found == blobs.end() ? 0 : found->second.size();
  }
  size_t getBytes(const char* key, void* buffer, size_t maxLength) {
    const auto found = blobs.find(key);
    if (found == blobs.end() || found->second.size() > maxLength) return 0;
    std::memcpy(buffer, found->second.data(), found->second.size());
    return found->second.size();
  }
  size_t putUInt(const char* key, uint32_t value) {
    assert(logNamespace);
    if (failBlobPut) return 0;
    ++blobPuts;
    blobs[key].assign(reinterpret_cast<const uint8_t*>(&value), reinterpret_cast<const uint8_t*>(&value) + sizeof(value));
    return sizeof(value);
  }
  uint32_t getUInt(const char* key, uint32_t fallback = 0) {
    const auto found = blobs.find(key);
    uint32_t value = fallback;
    if (found != blobs.end() && found->second.size() == sizeof(value)) std::memcpy(&value, found->second.data(), sizeof(value));
    return value;
  }
  bool remove(const char* key) {
    if (logNamespace) { ++blobRemoves; return blobs.erase(key) != 0; }
    ++removes; return store.erase(key) != 0;
  }
};

constexpr int MSG_DONTWAIT = 1;
inline int send(int, const void* data, size_t length, int) {
  if (tcpWriteLimit < 0) return -1;
  const auto written = length < static_cast<size_t>(tcpWriteLimit) ? length : static_cast<size_t>(tcpWriteLimit);
  tcpOutput.append(static_cast<const char*>(data), written);
  return static_cast<int>(written);
}

#define RTC_NOINIT_ATTR
#define portMUX_INITIALIZER_UNLOCKED {}
using portMUX_TYPE = std::mutex;
inline void portENTER_CRITICAL(portMUX_TYPE* mutex) { mutex->lock(); }
inline void (*afterCriticalExit)() = nullptr;
inline void portEXIT_CRITICAL(portMUX_TYPE* mutex) {
  mutex->unlock();
  if (afterCriticalExit) { const auto callback = afterCriticalExit; afterCriticalExit = nullptr; callback(); }
}
inline void portENTER_CRITICAL_ISR(portMUX_TYPE* mutex) { mutex->lock(); }
inline void portEXIT_CRITICAL_ISR(portMUX_TYPE* mutex) { mutex->unlock(); }
enum esp_reset_reason_t { ESP_RST_UNKNOWN, ESP_RST_POWERON, ESP_RST_EXT, ESP_RST_SW, ESP_RST_PANIC,
                         ESP_RST_INT_WDT, ESP_RST_TASK_WDT, ESP_RST_WDT, ESP_RST_DEEPSLEEP, ESP_RST_BROWNOUT, ESP_RST_SDIO, ESP_RST_USB, ESP_RST_JTAG,
                         ESP_RST_EFUSE, ESP_RST_PWR_GLITCH, ESP_RST_CPU_LOCKUP };
inline esp_reset_reason_t fakeResetReason = ESP_RST_POWERON;
inline esp_reset_reason_t esp_reset_reason() { return fakeResetReason; }
inline uint32_t esp_random() { static uint32_t sequence = 0x10203040; return ++sequence; }
inline unsigned esp_get_free_heap_size() { return 150000; }
inline unsigned esp_get_minimum_free_heap_size() { return 140000; }
constexpr int MALLOC_CAP_8BIT = 1;
inline unsigned heap_caps_get_largest_free_block(int) { return 100000; }
constexpr unsigned OTA_AUTH_ERROR = 0, OTA_BEGIN_ERROR = 1, OTA_CONNECT_ERROR = 2, OTA_RECEIVE_ERROR = 3, OTA_END_ERROR = 4;
constexpr int AF_INET = 2, SOCK_DGRAM = 2, IPPROTO_UDP = 17;
constexpr uint32_t INADDR_ANY = 0;
using socklen_t = unsigned;
struct in_addr { uint32_t s_addr; };
struct sockaddr { uint16_t sa_family; char data[14]; };
struct sockaddr_in { uint16_t sin_family; uint16_t sin_port; in_addr sin_addr; char zero[8]; };
#ifndef htons
inline uint16_t htons(uint16_t n) { return static_cast<uint16_t>((n << 8) | (n >> 8)); }
#endif
#ifndef htonl
inline uint32_t htonl(uint32_t n) { return n; }
#endif
struct UdpPacket { std::string text; sockaddr_in peer; };
inline std::deque<UdpPacket> udpInput;
inline std::vector<UdpPacket> udpOutput;
inline std::string udpLastAttempt;
inline bool failUdpSocket = false, failUdpBind = false, failUdpSend = false;
inline int udpReceiveError = EAGAIN;
inline unsigned udpSocketCalls = 0, udpRecvCalls = 0, udpSendCalls = 0, udpCloseCalls = 0;
inline int socket(int family, int type, int protocol) {
  assert(family == AF_INET && type == SOCK_DGRAM && protocol == IPPROTO_UDP);
  ++udpSocketCalls; return failUdpSocket ? -1 : 42;
}
inline int bind(int, const sockaddr* address, socklen_t) {
  assert(reinterpret_cast<const sockaddr_in*>(address)->sin_port == htons(3233));
  return failUdpBind ? -1 : 0;
}
inline int lwip_close(int) { ++udpCloseCalls; return 0; }
inline int recvfrom(int, void* buffer, size_t length, int flags, sockaddr* source, socklen_t* sourceLength) {
  assert(flags == MSG_DONTWAIT); ++udpRecvCalls;
  if (udpInput.empty()) { errno = udpReceiveError; return -1; }
  const UdpPacket packet = udpInput.front(); udpInput.pop_front();
  const size_t copied = packet.text.size() < length ? packet.text.size() : length;
  std::memcpy(buffer, packet.text.data(), copied); std::memcpy(source, &packet.peer, sizeof(packet.peer));
  *sourceLength = sizeof(packet.peer); return static_cast<int>(copied);
}
inline int sendto(int, const void* buffer, size_t length, int flags, const sockaddr* peer, socklen_t) {
  assert(flags == MSG_DONTWAIT && length <= 512); ++udpSendCalls;
  udpLastAttempt.assign(static_cast<const char*>(buffer), length);
  if (failUdpSend) { errno = EAGAIN; return -1; }
  udpOutput.push_back({std::string(static_cast<const char*>(buffer), length), *reinterpret_cast<const sockaddr_in*>(peer)});
  return static_cast<int>(length);
}
