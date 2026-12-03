#ifdef MINI_SKIDI_BLE_CONSOLE

#include "ble_console.hpp"

#include <Arduino.h>
#include <algorithm>
#include <cstring>
#include <esp32-hal-bt-mem.h>  // Retain controller memory when using NimBLE directly.
#include <host/ble_hs.h>
#include <host/ble_sm.h>
#include <host/util/util.h>
#include <nimble/nimble_port.h>
#include <nimble/nimble_port_freertos.h>
#include <services/gap/ble_svc_gap.h>
#include <services/gatt/ble_svc_gatt.h>

extern "C" void ble_store_config_init();

namespace ble_console {
namespace {

constexpr char DeviceName[] = "Mini Skidi V3.1";
constexpr uint32_t PairingCode = 123456;
// Nordic UART UUIDs let BLE terminal apps discover the two characteristics.
constexpr ble_uuid128_t ServiceUuid = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e);
constexpr ble_uuid128_t RxUuid = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x02, 0x00, 0x40, 0x6e);
constexpr ble_uuid128_t TxUuid = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x03, 0x00, 0x40, 0x6e);

// 30–45 ms, zero peripheral latency and 6 s supervision. Negotiate once;
// if the phone declines, use its existing parameters.
constexpr uint16_t MinInterval = 24;
constexpr uint16_t MaxInterval = 36;
constexpr uint16_t Supervision = 600;

portMUX_TYPE stateMux = portMUX_INITIALIZER_UNLOCKED;
uint16_t peer = BLE_HS_CONN_HANDLE_NONE;
uint16_t intervalUnits = 0, supervisionUnits = 0;
Inbox inbox;
AuthWatchdog watchdog;
Diagnostics diagnostics{-1, -1, 0, -1, 0, -1};
bool synced = false, authenticated = false, subscribed = false;

bool enabled = false;
uint8_t ownAddressType = 0;
uint16_t txHandle = 0;

// The firmware loop owns this buffer. Delayed output is scoped to the peer
// session and dropped at capacity rather than blocking actuator updates.
char tx[4096];
size_t txLength = 0, txOffset = 0;
uint32_t txGeneration = 0, lastNotifyMs = 0, lastAdvertiseMs = 0;
bool advertiseAttempted = false;

bool authenticatedBond(const ble_gap_conn_desc& connection) {
  return connection.sec_state.encrypted && connection.sec_state.authenticated &&
         connection.sec_state.bonded;
}

bool isStopAll(const char* text) {
  // The common parser accepts horizontal whitespace and case-insensitive verbs.
  auto consumeWord = [&text](const char* expected) {
    while (*text == ' ' || *text == '\t') ++text;
    while (*expected) {
      char ch = *text++;
      if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
      if (ch != *expected++) return false;
    }
    return *text == '\0' || *text == ' ' || *text == '\t';
  };
  if (!consumeWord("stop") || !consumeWord("all")) return false;
  while (*text == ' ' || *text == '\t') ++text;
  return *text == '\0';
}

int access(uint16_t connectionHandle, uint16_t, ble_gatt_access_ctxt* ctxt, void*) {
  if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_READ_NOT_PERMITTED;

  Command command{};
  size_t size = OS_MBUF_PKTLEN(ctxt->om);
  if (size == 0 || size >= sizeof(command.text)) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
  if (os_mbuf_copydata(ctxt->om, 0, size, command.text) != 0) return BLE_ATT_ERR_UNLIKELY;
  while (size && (command.text[size - 1] == '\r' || command.text[size - 1] == '\n')) --size;
  command.text[size] = '\0';
  if (!size) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
  for (size_t i = 0; i < size; ++i) {
    const auto byte = static_cast<uint8_t>(command.text[i]);
    if (byte != '\t' && (byte < 32 || byte > 126)) return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
  }
  const bool stop = isStopAll(command.text);
  const uint32_t now = millis();

  portENTER_CRITICAL(&stateMux);
  int result = 0;
  if (peer != connectionHandle || !authenticated) {
    result = BLE_ATT_ERR_INSUFFICIENT_AUTHEN;
  } else if (stop) {
    inbox.requestStop();
  } else if (!inbox.enqueue(command, now)) {
    result = BLE_ATT_ERR_INSUFFICIENT_RES;
  }
  portEXIT_CRITICAL(&stateMux);
  return result;
}

const ble_gatt_chr_def Characteristics[] = {
    {.uuid = &RxUuid.u,
     .access_cb = access,
     .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN},
    {.uuid = &TxUuid.u, .access_cb = access, .flags = BLE_GATT_CHR_F_NOTIFY, .val_handle = &txHandle},
    {},
};

const ble_gatt_svc_def Services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &ServiceUuid.u, .characteristics = Characteristics},
    {},
};

void clearConnection() {
  // Called under the lock from the host task. Do not retain partial commands
  // or pre-disconnect commands across a reused BLE connection handle.
  if (peer != BLE_HS_CONN_HANDLE_NONE) inbox.endSession();
  watchdog.disconnect();
  peer = BLE_HS_CONN_HANDLE_NONE;
  intervalUnits = supervisionUnits = 0;
  authenticated = subscribed = false;
}

int gapEvent(ble_gap_event* event, void*) {
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT: {
      if (event->connect.status != 0) break;
      const uint16_t handle = event->connect.conn_handle;
      ble_gap_conn_desc desc{};
      if (ble_gap_conn_find(handle, &desc) != 0) {
        ble_gap_terminate(handle, BLE_ERR_REM_USER_CONN_TERM);
        break;
      }
      portENTER_CRITICAL(&stateMux);
      if (peer != BLE_HS_CONN_HANDLE_NONE) {
        portEXIT_CRITICAL(&stateMux);
        ble_gap_terminate(handle, BLE_ERR_REM_USER_CONN_TERM);
        break;
      }
      peer = handle;
      inbox.beginSession();
      watchdog.connect(millis());
      diagnostics.securityInitiate = diagnostics.encStatus = diagnostics.passkeyAction = -1;
      diagnostics.encFlags = 0;
      intervalUnits = desc.conn_itvl;
      supervisionUnits = desc.supervision_timeout;
      portEXIT_CRITICAL(&stateMux);

      // Start encryption immediately so the phone can show pairing before a
      // command is sent. RX stays locked until a bonded MITM connection exists.
      const int securityResult = ble_gap_security_initiate(handle);
      portENTER_CRITICAL(&stateMux);
      if (peer == handle) diagnostics.securityInitiate = securityResult;
      portEXIT_CRITICAL(&stateMux);
      break;
    }
    case BLE_GAP_EVENT_DISCONNECT:
      portENTER_CRITICAL(&stateMux);
      diagnostics.disconnectReason = event->disconnect.reason;
      if (peer == event->disconnect.conn.conn_handle) clearConnection();
      portEXIT_CRITICAL(&stateMux);
      break;
    case BLE_GAP_EVENT_CONN_UPDATE:
    case BLE_GAP_EVENT_ENC_CHANGE: {
      const bool encryptionEvent = event->type == BLE_GAP_EVENT_ENC_CHANGE;
      const uint16_t handle = encryptionEvent ? event->enc_change.conn_handle : event->conn_update.conn_handle;
      ble_gap_conn_desc desc{};
      if (ble_gap_conn_find(handle, &desc) != 0) break;
      const bool secured = encryptionEvent && event->enc_change.status == 0 && authenticatedBond(desc);
      bool requestParameters = false;
      portENTER_CRITICAL(&stateMux);
      if (peer == handle) {
        intervalUnits = desc.conn_itvl;
        supervisionUnits = desc.supervision_timeout;
        if (encryptionEvent) {
          diagnostics.encStatus = event->enc_change.status;
          diagnostics.encFlags = desc.sec_state.encrypted | (desc.sec_state.authenticated << 1) |
                                 (desc.sec_state.bonded << 2);
          requestParameters = secured && !authenticated;
          authenticated = secured;
        }
      }
      portEXIT_CRITICAL(&stateMux);
      if (encryptionEvent && !secured) {
        ble_gap_terminate(handle, BLE_ERR_REM_USER_CONN_TERM);
      }
      if (requestParameters) {
        const ble_gap_upd_params parameters = {
            .itvl_min = MinInterval,
            .itvl_max = MaxInterval,
            .latency = 0,
            .supervision_timeout = Supervision,
        };
        ble_gap_update_params(handle, &parameters);
      }
      break;
    }
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
      // The phone re-pairs while a stale bond exists (for example after it
      // forgot the robot). Drop the old bond and let pairing continue.
      portENTER_CRITICAL(&stateMux);
      ++diagnostics.repeatPairing;
      portEXIT_CRITICAL(&stateMux);
      ble_gap_conn_desc desc{};
      if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
        ble_store_util_delete_peer(&desc.peer_id_addr);
      }
      return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
      portENTER_CRITICAL(&stateMux);
      diagnostics.passkeyAction = event->passkey.params.action;
      portEXIT_CRITICAL(&stateMux);
      if (event->passkey.params.action == BLE_SM_IOACT_DISP) {
        ble_sm_io input{};
        input.action = BLE_SM_IOACT_DISP;
        input.passkey = PairingCode;
        ble_sm_inject_io(event->passkey.conn_handle, &input);
      }
      break;
    }
    case BLE_GAP_EVENT_SUBSCRIBE:
      if (event->subscribe.attr_handle == txHandle) {
        portENTER_CRITICAL(&stateMux);
        if (peer == event->subscribe.conn_handle) subscribed = event->subscribe.cur_notify;
        portEXIT_CRITICAL(&stateMux);
      }
      break;
    default:
      break;
  }
  return 0;
}

void onReset(int) {
  portENTER_CRITICAL(&stateMux);
  synced = false;
  clearConnection();
  portEXIT_CRITICAL(&stateMux);
}

void onSync() {
  uint8_t addressType;
  if (ble_hs_util_ensure_addr(0) != 0 || ble_hs_id_infer_auto(0, &addressType) != 0) return;
  portENTER_CRITICAL(&stateMux);
  ownAddressType = addressType;
  synced = true;
  portEXIT_CRITICAL(&stateMux);
}

void hostTask(void*) {
  nimble_port_run();
  nimble_port_freertos_deinit();
}

void advertise(uint8_t addressType) {
  ble_hs_adv_fields fields{};
  fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
  fields.uuids128 = &ServiceUuid;
  fields.num_uuids128 = 1;
  fields.uuids128_is_complete = 1;
  if (ble_gap_adv_set_fields(&fields) != 0) return;

  ble_hs_adv_fields response{};
  response.name = reinterpret_cast<const uint8_t*>(DeviceName);
  response.name_len = sizeof(DeviceName) - 1;
  response.name_is_complete = 1;
  if (ble_gap_adv_rsp_set_fields(&response) != 0) return;

  ble_gap_adv_params parameters{};
  parameters.conn_mode = BLE_GAP_CONN_MODE_UND;
  parameters.disc_mode = BLE_GAP_DISC_MODE_GEN;
  parameters.itvl_min = 244;  // 152.5 ms, in 0.625 ms units
  parameters.itvl_max = 244;
  ble_gap_adv_start(addressType, nullptr, BLE_HS_FOREVER, &parameters, gapEvent, nullptr);
}

}  // namespace

bool begin() {
  if (nimble_port_init() != ESP_OK) return false;
  ble_svc_gap_init();
  ble_svc_gatt_init();
  const int nameResult = ble_svc_gap_device_name_set(DeviceName);
  if (nameResult != 0 || ble_gatts_count_cfg(Services) != 0 || ble_gatts_add_svcs(Services) != 0) {
    nimble_port_deinit();
    return false;
  }
  ble_hs_cfg.reset_cb = onReset;
  ble_hs_cfg.sync_cb = onSync;
  // Keep the existing bonds across a firmware restart. Reset both endpoints
  // when a phone has lost its stored bond.
  ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
  ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;
  ble_hs_cfg.sm_bonding = 1;
  ble_hs_cfg.sm_mitm = 1;
  ble_hs_cfg.sm_sc = 1;
  ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_store_config_init();
  nimble_port_freertos_init(hostTask);
  enabled = true;
  return true;
}

uint32_t passkey() { return PairingCode; }

Status status() {
  portENTER_CRITICAL(&stateMux);
  const Status result{enabled, peer != BLE_HS_CONN_HANDLE_NONE, authenticated, intervalUnits, supervisionUnits,
                       diagnostics};
  portEXIT_CRITICAL(&stateMux);
  return result;
}

InboxCounters inboxCounters() {
  portENTER_CRITICAL(&stateMux);
  const InboxCounters result = inbox.counters();
  portEXIT_CRITICAL(&stateMux);
  return result;
}

Stop takeStop() {
  portENTER_CRITICAL(&stateMux);
  const Stop result = inbox.takeStop();
  portEXIT_CRITICAL(&stateMux);
  return result;
}

bool takeCommand(Command& command) {
  portENTER_CRITICAL(&stateMux);
  const bool available = inbox.take(command, millis(), authenticated);
  portEXIT_CRITICAL(&stateMux);
  return available;
}

bool commandAllowed(uint32_t session) {
  portENTER_CRITICAL(&stateMux);
  const bool allowed = authenticated && inbox.canRun(session);
  portEXIT_CRITICAL(&stateMux);
  return allowed;
}

void append(const char* bytes, size_t count) {
  portENTER_CRITICAL(&stateMux);
  const uint32_t session = inbox.session();
  const bool available = authenticated && subscribed;
  portEXIT_CRITICAL(&stateMux);

  if (txGeneration != session) {
    txGeneration = session;
    txLength = txOffset = 0;
  }
  if (!available) {
    txLength = txOffset = 0;
    return;
  }
  if (txOffset && count > sizeof(tx) - txLength) {
    txLength -= txOffset;
    std::memmove(tx, tx + txOffset, txLength);
    txOffset = 0;
  }
  const size_t copied = std::min(count, sizeof(tx) - txLength);
  std::memcpy(tx + txLength, bytes, copied);
  txLength += copied;
}

void pump() {
  if (!enabled) return;
  const uint32_t now = millis();

  portENTER_CRITICAL(&stateMux);
  const uint32_t session = inbox.session();
  const bool canNotify = authenticated && subscribed;
  const uint16_t handle = peer;
  const bool canAdvertise = synced && handle == BLE_HS_CONN_HANDLE_NONE;
  const uint8_t addressType = ownAddressType;
  const bool unauthenticatedTimeout = handle != BLE_HS_CONN_HANDLE_NONE && watchdog.expired(now, authenticated);
  portEXIT_CRITICAL(&stateMux);

  // Terminate outside the lock; the DISCONNECT event clears the link and
  // advertising resumes. Repeats while pending just return BLE_HS_EALREADY.
  if (unauthenticatedTimeout) ble_gap_terminate(handle, BLE_ERR_REM_USER_CONN_TERM);

  if (canAdvertise && (!advertiseAttempted || now - lastAdvertiseMs >= 250)) {
    advertiseAttempted = true;
    lastAdvertiseMs = now;
    if (!ble_gap_adv_active()) advertise(addressType);
  }

  if (!canNotify || txGeneration != session) txLength = txOffset = 0;
  if (txLength == 0 || now - lastNotifyMs < 8) return;
  lastNotifyMs = now;
  const uint16_t mtu = ble_att_mtu(handle);
  if (mtu <= 3) return;
  const size_t count = std::min({txLength - txOffset, size_t(mtu - 3), size_t(128)});
  os_mbuf* packet = ble_hs_mbuf_from_flat(tx + txOffset, count);
  if (packet && ble_gatts_notify_custom(handle, txHandle, packet) == 0) {
    txOffset += count;
    if (txOffset == txLength) txLength = txOffset = 0;
  }
}

}  // namespace ble_console

#endif
