#include "ble_gateway/ble_gateway.hpp"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "protocol/evt_frame.hpp"
#include "protocol/history_record.hpp"
#include "services/dis/ble_svc_dis.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

extern "C" void ble_store_config_init(void);
extern "C" int ble_store_config_write(int obj_type, const union ble_store_value* val);

namespace fsense::services {
namespace {

constexpr const char* kTag = "fs.ble";
constexpr int kProtocolVersion = 2;
constexpr uint16_t kAppearance = 0x0540;
constexpr uint16_t kAdvFastItvl = 48;     // 30 ms in 0.625 ms units
constexpr uint16_t kAdvSlowItvl = 480;    // 300 ms
constexpr uint64_t kFastAdvUs = 30ULL * 1000 * 1000;
constexpr uint64_t kPairingWindowUs = 120ULL * 1000 * 1000;
constexpr uint64_t kCalibTickUs = 200ULL * 1000;  // 5 Hz
constexpr uint32_t kCalibStreamMs = 120000;
constexpr uint32_t kDefaultTimeoutMs = 5000;
constexpr uint32_t kLongTimeoutMs = 20000;  // new_spool, calibration: wait for a stable reading
constexpr UBaseType_t kWorkerPriority = 4;

BleGateway* g_self = nullptr;

// Set when the stack tried to persist keys of a NEW pairing outside the pairing window.
// NimBLE persists keys and then reports ENC_CHANGE for the same connection in one call
// chain (ble_sm_process_result), so the flag is consumed by that very ENC_CHANGE.
std::atomic<bool> g_rejected_new_keys{false};

// 6ab7xxxx-cf0c-4a31-bff2-b42590dc21b7, stored little-endian as NimBLE expects.
ble_uuid128_t makeUuid(uint16_t x) {
  ble_uuid128_t u{};
  u.u.type = BLE_UUID_TYPE_128;
  const uint8_t base[16] = {0xb7, 0x21, 0xdc, 0x90, 0x25, 0xb4, 0xf2, 0xbf,
                            0x31, 0x4a, 0x0c, 0xcf, 0x00, 0x00, 0xb7, 0x6a};
  std::memcpy(u.value, base, sizeof(base));
  u.value[12] = static_cast<uint8_t>(x & 0xFF);
  u.value[13] = static_cast<uint8_t>(x >> 8);
  return u;
}

ble_uuid128_t g_svc_uuid = makeUuid(0x0001);
ble_uuid128_t g_state_uuid = makeUuid(0x0010);
ble_uuid128_t g_printer_uuid = makeUuid(0x0011);
ble_uuid128_t g_power_uuid = makeUuid(0x0012);
ble_uuid128_t g_cmd_uuid = makeUuid(0x0020);
ble_uuid128_t g_evt_uuid = makeUuid(0x0021);
ble_uuid128_t g_history_uuid = makeUuid(0x0030);

ble_gatt_chr_def g_chrs[7] = {};
ble_gatt_svc_def g_svcs[2] = {};

int gapTrampoline(struct ble_gap_event* event, void* arg) {
  return static_cast<BleGateway*>(arg)->handleGap(event);
}

int accessTrampoline(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt* ctxt, void* arg) {
  return static_cast<BleGateway*>(arg)->handleAccess(conn_handle, attr_handle, ctxt);
}

void onSyncTrampoline() {
  if (g_self != nullptr) g_self->handleSync();
}

void onReset(int reason) { ESP_LOGW(kTag, "host reset, reason=%d", reason); }

void hostTask(void*) {
  nimble_port_run();  // returns only after nimble_port_stop()
  nimble_port_freertos_deinit();
}

const char* resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "poweron";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_INT_WDT: return "int_wdt";
    case ESP_RST_BROWNOUT: return "brownout";
    default: return "other";
  }
}

esp_timer_handle_t timer(void* p) { return static_cast<esp_timer_handle_t>(p); }

void* makeTimer(void (*cb)(void*), void* arg, const char* name) {
  esp_timer_create_args_t args{};
  args.callback = cb;
  args.arg = arg;
  args.name = name;
  esp_timer_handle_t t = nullptr;
  esp_timer_create(&args, &t);
  return t;
}

uint32_t nowMs() { return pdTICKS_TO_MS(xTaskGetTickCount()); }

}  // namespace

// ---------------------------------------------------------------------------- start

esp_err_t BleGateway::start(const Deps& deps, const char* device_name) {
  if (worker_ != nullptr) return ESP_ERR_INVALID_STATE;
  d_ = deps;
  g_self = this;
  conn_mutex_ = xSemaphoreCreateMutexStatic(&conn_mutex_buf_);
  tx_mutex_ = xSemaphoreCreateMutexStatic(&tx_mutex_buf_);
  inbound_ = xQueueCreateStatic(kInboundDepth, sizeof(Inbound), inbound_storage_, &inbound_buf_);
  reply_ = xQueueCreateStatic(1, sizeof(CommandResult), reply_storage_, &reply_buf_);
  fast_adv_timer_ = makeTimer(&BleGateway::onFastAdvTimeout, this, "ble_adv");
  pairing_timer_ = makeTimer(&BleGateway::onPairingTimeout, this, "ble_pair");
  calib_timer_ = makeTimer(&BleGateway::onCalibTick, this, "ble_calib");

  esp_err_t err = nimble_port_init();
  if (err != ESP_OK) return err;

  ble_hs_cfg.reset_cb = onReset;
  ble_hs_cfg.sync_cb = onSyncTrampoline;
  ble_hs_cfg.store_status_cb = ble_store_util_status_rr;  // oldest bond is replaced when full
  ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;              // Just Works; the pairing window is the guard
  ble_hs_cfg.sm_bonding = 1;
  ble_hs_cfg.sm_mitm = 0;
  ble_hs_cfg.sm_sc = 1;
  ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

  ble_svc_gap_init();
  ble_svc_gatt_init();
  ble_svc_dis_init();
  ble_svc_gap_device_name_set(device_name);
  ble_svc_gap_device_appearance_set(kAppearance);
  ble_svc_dis_model_number_set("FilamentSense");
  ble_svc_dis_firmware_revision_set(esp_app_get_description()->version);
  ble_svc_dis_software_revision_set("proto=2");

  struct ChrSpec {
    const ble_uuid128_t* uuid;
    ble_gatt_chr_flags flags;
    uint16_t* handle;
  };
  const ChrSpec specs[] = {
      {&g_state_uuid, BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_NOTIFY, &state_handle_},
      {&g_printer_uuid, BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_NOTIFY, &printer_handle_},
      {&g_power_uuid, BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_NOTIFY, &power_handle_},
      {&g_cmd_uuid, BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC, &cmd_handle_},
      {&g_evt_uuid, BLE_GATT_CHR_F_NOTIFY, &evt_handle_},
      {&g_history_uuid, BLE_GATT_CHR_F_NOTIFY, &history_handle_},
  };
  for (std::size_t i = 0; i < sizeof(specs) / sizeof(specs[0]); ++i) {
    g_chrs[i] = ble_gatt_chr_def{};
    g_chrs[i].uuid = &specs[i].uuid->u;
    g_chrs[i].access_cb = accessTrampoline;
    g_chrs[i].arg = this;
    g_chrs[i].flags = specs[i].flags;
    g_chrs[i].val_handle = specs[i].handle;
  }
  g_chrs[sizeof(specs) / sizeof(specs[0])] = ble_gatt_chr_def{};  // terminator
  g_svcs[0] = ble_gatt_svc_def{};
  g_svcs[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
  g_svcs[0].uuid = &g_svc_uuid.u;
  g_svcs[0].characteristics = g_chrs;
  g_svcs[1] = ble_gatt_svc_def{};

  int rc = ble_gatts_count_cfg(g_svcs);
  if (rc == 0) rc = ble_gatts_add_svcs(g_svcs);
  if (rc != 0) {
    ESP_LOGE(kTag, "GATT registration failed rc=%d", rc);
    return ESP_FAIL;
  }

  ble_store_config_init();
  worker_ = xTaskCreateStatic(&BleGateway::workerEntry, "ble_cmd", kStackBytes, this, kWorkerPriority,
                              worker_stack_, &worker_buf_);
  nimble_port_freertos_init(hostTask);
  updateLed();
  return worker_ != nullptr ? ESP_OK : ESP_FAIL;
}

void BleGateway::handleSync() {
  // A new pairing is the only thing that writes peer/our security keys; re-encrypting with a
  // stored bond does not. Judge pairings here rather than on PAIRING_COMPLETE, which NimBLE
  // also raises when a bonded phone merely restores encryption. Installed on sync, not in
  // start(): host startup (ble_hs_pvcy) calls ble_store_config_init() again and resets the hook.
  ble_hs_cfg.store_write_cb = &BleGateway::storeWrite;
  ble_hs_util_ensure_addr(0);
  ble_hs_id_infer_auto(0, &own_addr_type_);
  uint8_t addr[6] = {};
  ble_hs_id_copy_addr(own_addr_type_, addr, nullptr);
  ESP_LOGI(kTag, "ready, addr %02x:%02x:%02x:%02x:%02x:%02x", addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
  startAdvertising(true);
}

// ---------------------------------------------------------------------------- advertising

void BleGateway::startAdvertising(bool fast) {
  if (connCount() >= kMaxConns) return;
  ble_gap_adv_stop();

  ble_hs_adv_fields fields{};
  fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
  fields.uuids128 = &g_svc_uuid;
  fields.num_uuids128 = 1;
  fields.uuids128_is_complete = 1;
  int rc = ble_gap_adv_set_fields(&fields);
  if (rc != 0) ESP_LOGW(kTag, "adv fields rc=%d", rc);

  ble_hs_adv_fields rsp{};
  const char* name = ble_svc_gap_device_name();
  rsp.name = reinterpret_cast<const uint8_t*>(name);
  rsp.name_len = static_cast<uint8_t>(std::strlen(name));
  rsp.name_is_complete = 1;
  ble_gap_adv_rsp_set_fields(&rsp);

  ble_gap_adv_params params{};
  params.conn_mode = BLE_GAP_CONN_MODE_UND;
  params.disc_mode = BLE_GAP_DISC_MODE_GEN;
  params.itvl_min = fast ? kAdvFastItvl : kAdvSlowItvl;
  params.itvl_max = params.itvl_min;
  rc = ble_gap_adv_start(own_addr_type_, nullptr, BLE_HS_FOREVER, &params, gapTrampoline, this);
  if (rc != 0 && rc != BLE_HS_EALREADY) {
    ESP_LOGW(kTag, "adv start rc=%d", rc);
    return;
  }
  fast_adv_ = fast;
  esp_timer_stop(timer(fast_adv_timer_));
  if (fast) esp_timer_start_once(timer(fast_adv_timer_), kFastAdvUs);
}

void BleGateway::onFastAdvTimeout(void* arg) {
  auto* self = static_cast<BleGateway*>(arg);
  if (ble_gap_adv_active()) self->startAdvertising(false);
}

// ---------------------------------------------------------------------------- bond store

int BleGateway::storeWrite(int obj_type, const union ble_store_value* val) {
  const bool keys = obj_type == BLE_STORE_OBJ_TYPE_PEER_SEC || obj_type == BLE_STORE_OBJ_TYPE_OUR_SEC;
  if (keys && g_self != nullptr) {
    if (!g_self->pairing_window_.load()) {
      g_rejected_new_keys = true;
      return BLE_HS_EREJECT;  // keys are not stored; ENC_CHANGE then drops the link
    }
    if (obj_type == BLE_STORE_OBJ_TYPE_PEER_SEC) g_self->onBondStored();
  }
  return ble_store_config_write(obj_type, val);
}

void BleGateway::onBondStored() {
  // One phone per button press: close the window so the LED shows "connected" right away.
  esp_timer_stop(timer(pairing_timer_));
  pairing_window_ = false;
  ESP_LOGI(kTag, "new bond stored, pairing window closed");
  updateLed();
}

// ---------------------------------------------------------------------------- pairing window

void BleGateway::openPairingWindow() {
  pairing_window_ = true;
  esp_timer_stop(timer(pairing_timer_));
  esp_timer_start_once(timer(pairing_timer_), kPairingWindowUs);
  ESP_LOGI(kTag, "pairing window open for %llu s", static_cast<unsigned long long>(kPairingWindowUs / 1000000));
  updateLed();
  if (connCount() < kMaxConns) startAdvertising(true);
}

void BleGateway::onPairingTimeout(void* arg) {
  auto* self = static_cast<BleGateway*>(arg);
  self->pairing_window_ = false;
  ESP_LOGI(kTag, "pairing window closed");
  self->updateLed();
}

void BleGateway::withPairingFlag(protocol::StateBytes& bytes) const {
  if (pairing_window_.load()) {
    const uint16_t flags = static_cast<uint16_t>(bytes[2] | (bytes[3] << 8)) | protocol::state_flags::kPairingWindow;
    bytes[2] = static_cast<uint8_t>(flags);
    bytes[3] = static_cast<uint8_t>(flags >> 8);
  }
}

void BleGateway::updateLed() {
  bool encrypted = false;
  xSemaphoreTake(conn_mutex_, portMAX_DELAY);
  for (const Conn& c : conns_) encrypted |= c.used && c.encrypted;
  xSemaphoreGive(conn_mutex_);
  d_.sensors->setLedPattern(pairing_window_.load() ? drivers::LedPattern::kPairing
                            : encrypted            ? drivers::LedPattern::kOn
                                                   : drivers::LedPattern::kAdvertising);
}

// ---------------------------------------------------------------------------- connections

BleGateway::Conn* BleGateway::findConn(uint16_t handle) {
  for (Conn& c : conns_) {
    if (c.used && c.handle == handle) return &c;
  }
  return nullptr;
}

std::size_t BleGateway::connCount() const {
  std::size_t n = 0;
  xSemaphoreTake(conn_mutex_, portMAX_DELAY);
  for (const Conn& c : conns_) n += c.used ? 1 : 0;
  xSemaphoreGive(conn_mutex_);
  return n;
}

int BleGateway::handleGap(void* raw) {
  auto* event = static_cast<ble_gap_event*>(raw);
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT: {
      if (event->connect.status != 0) {
        ESP_LOGW(kTag, "connect failed status=%d", event->connect.status);
        startAdvertising(true);
        return 0;
      }
      const uint16_t h = event->connect.conn_handle;
      xSemaphoreTake(conn_mutex_, portMAX_DELAY);
      for (Conn& c : conns_) {
        if (!c.used) {
          c = Conn{};
          c.used = true;
          c.handle = h;
          break;
        }
      }
      xSemaphoreGive(conn_mutex_);
      ESP_LOGI(kTag, "connected, handle=%u", h);
      // Short supervision timeout so a frozen phone app does not hold the link for long.
      ble_gap_upd_params upd{};
      upd.itvl_min = 24;  // 30 ms
      upd.itvl_max = 40;  // 50 ms
      upd.latency = 0;
      upd.supervision_timeout = 400;  // 4 s in 10 ms units
      ble_gap_update_params(h, &upd);
      startAdvertising(false);  // keep a second slot reachable
      return 0;
    }
    case BLE_GAP_EVENT_DISCONNECT: {
      const uint16_t h = event->disconnect.conn.conn_handle;
      xSemaphoreTake(conn_mutex_, portMAX_DELAY);
      if (Conn* c = findConn(h)) *c = Conn{};
      xSemaphoreGive(conn_mutex_);
      ESP_LOGI(kTag, "disconnected, handle=%u reason=0x%x", h, event->disconnect.reason);
      updateLed();
      startAdvertising(true);
      return 0;
    }
    case BLE_GAP_EVENT_ENC_CHANGE: {
      const uint16_t h = event->enc_change.conn_handle;
      const bool ok = event->enc_change.status == 0;
      bool send_state = false;
      bool send_printer = false;
      bool send_power = false;
      xSemaphoreTake(conn_mutex_, portMAX_DELAY);
      if (Conn* c = findConn(h)) {
        c->encrypted = ok;
        send_state = ok && c->sub_state;
        send_printer = ok && c->sub_printer;
        send_power = ok && c->sub_power;
      }
      xSemaphoreGive(conn_mutex_);
      if (ok && g_rejected_new_keys.exchange(false)) {
        ESP_LOGW(kTag, "new pairing outside the pairing window rejected, handle=%u", h);
        xSemaphoreTake(conn_mutex_, portMAX_DELAY);
        if (Conn* c = findConn(h)) c->encrypted = false;
        xSemaphoreGive(conn_mutex_);
        ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
        return 0;
      }
      if (ok) {
        ESP_LOGI(kTag, "encryption on, handle=%u", h);
      } else {
        // 0x206 / BLE_HS_ERR_HCI_BASE+0x06 = key missing: the phone has a bond we do not know.
        ESP_LOGW(kTag, "encryption failed, handle=%u status=0x%x", h, event->enc_change.status);
      }
      if (send_state) sendStateTo(h, false);
      if (send_printer) sendPrinterTo(h, false);
      if (send_power) sendPowerTo(h, false);
      updateLed();
      return 0;
    }
    case BLE_GAP_EVENT_PARING_COMPLETE:
      // Also raised when a bonded phone just restores encryption: not a pairing decision point.
      ESP_LOGD(kTag, "security procedure done, status=%d", event->pairing_complete.status);
      return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
      if (!pairing_window_.load()) return BLE_GAP_REPEAT_PAIRING_IGNORE;
      ble_gap_conn_desc desc{};
      if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
        ble_store_util_delete_peer(&desc.peer_id_addr);
      }
      return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_SUBSCRIBE: {
      const uint16_t h = event->subscribe.conn_handle;
      const uint16_t attr = event->subscribe.attr_handle;
      const bool on = event->subscribe.cur_notify != 0;
      bool send_state = false;
      bool send_printer = false;
      bool send_power = false;
      xSemaphoreTake(conn_mutex_, portMAX_DELAY);
      if (Conn* c = findConn(h)) {
        if (attr == state_handle_) c->sub_state = on;
        if (attr == printer_handle_) c->sub_printer = on;
        if (attr == power_handle_) c->sub_power = on;
        if (attr == evt_handle_) c->sub_evt = on;
        if (attr == history_handle_) c->sub_history = on;
        send_state = on && attr == state_handle_ && c->encrypted;
        send_printer = on && attr == printer_handle_ && c->encrypted;
        send_power = on && attr == power_handle_ && c->encrypted;
      }
      xSemaphoreGive(conn_mutex_);
      // Contract v2 §3: STATE goes out right after subscription, no extra read needed.
      if (send_state) sendStateTo(h, false);
      if (send_printer) sendPrinterTo(h, false);
      if (send_power) sendPowerTo(h, false);
      return 0;
    }
    case BLE_GAP_EVENT_MTU: {
      xSemaphoreTake(conn_mutex_, portMAX_DELAY);
      if (Conn* c = findConn(event->mtu.conn_handle)) c->mtu = event->mtu.value;
      xSemaphoreGive(conn_mutex_);
      ESP_LOGI(kTag, "mtu=%u handle=%u", event->mtu.value, event->mtu.conn_handle);
      return 0;
    }
    case BLE_GAP_EVENT_ADV_COMPLETE:
      startAdvertising(fast_adv_.load());
      return 0;
    default:
      return 0;
  }
}

// ---------------------------------------------------------------------------- GATT access

int BleGateway::handleAccess(uint16_t conn_handle, uint16_t attr_handle, void* raw) {
  auto* ctxt = static_cast<ble_gatt_access_ctxt*>(raw);
  if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
    if (attr_handle == state_handle_) {
      protocol::StateBytes bytes = d_.app->latestState();
      withPairingFlag(bytes);
      return os_mbuf_append(ctxt->om, bytes.data(), bytes.size()) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (attr_handle == power_handle_) {
      const protocol::PowerBytes bytes = d_.app->latestPower();
      return os_mbuf_append(ctxt->om, bytes.data(), bytes.size()) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (attr_handle == printer_handle_) {
      char json[256];
      const std::size_t n = d_.app->latestPrinter(json, sizeof(json));
      return os_mbuf_append(ctxt->om, json, n) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return BLE_ATT_ERR_READ_NOT_PERMITTED;
  }
  if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR && attr_handle == cmd_handle_) {
    const uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
    if (len == 0 || len > kMaxCmd) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    auto* in = &current_;  // host task only; copied into the queue right away
    in->conn_handle = conn_handle;
    uint16_t copied = 0;
    if (ble_hs_mbuf_to_flat(ctxt->om, in->data, kMaxCmd, &copied) != 0) return BLE_ATT_ERR_UNLIKELY;
    in->data[copied] = '\0';
    in->len = copied;
    // history_cancel must reach a running sync, which occupies the worker: flag it right here.
    if (std::strstr(in->data, "\"history_cancel\"") != nullptr) history_cancel_ = true;
    if (xQueueSend(inbound_, in, 0) != pdTRUE) return BLE_ATT_ERR_PREPARE_QUEUE_FULL;
    return 0;
  }
  return BLE_ATT_ERR_UNLIKELY;
}

// ---------------------------------------------------------------------------- notifications

bool BleGateway::notifyRaw(uint16_t conn_handle, uint16_t attr_handle, const void* data, std::size_t len,
                           bool may_wait) {
  for (int attempt = 0; attempt < (may_wait ? 20 : 1); ++attempt) {
    os_mbuf* om = ble_hs_mbuf_from_flat(data, static_cast<uint16_t>(len));
    if (om != nullptr) {
      const int rc = ble_gatts_notify_custom(conn_handle, attr_handle, om);  // consumes om
      if (rc == 0) return true;
      if (rc != BLE_HS_ENOMEM && rc != BLE_HS_EBUSY) return false;
    }
    if (may_wait) vTaskDelay(pdMS_TO_TICKS(5));
  }
  return false;
}

void BleGateway::sendStateTo(uint16_t conn_handle, bool may_wait) {
  protocol::StateBytes bytes = d_.app->latestState();
  withPairingFlag(bytes);
  notifyRaw(conn_handle, state_handle_, bytes.data(), bytes.size(), may_wait);
}

void BleGateway::sendPrinterTo(uint16_t conn_handle, bool may_wait) {
  char json[256];
  const std::size_t n = d_.app->latestPrinter(json, sizeof(json));
  if (n > 2) notifyRaw(conn_handle, printer_handle_, json, n, may_wait);
}

void BleGateway::sendPowerTo(uint16_t conn_handle, bool may_wait) {
  const protocol::PowerBytes bytes = d_.app->latestPower();
  notifyRaw(conn_handle, power_handle_, bytes.data(), bytes.size(), may_wait);
}

void BleGateway::broadcast(Target target, const void* data, std::size_t len, bool may_wait) {
  uint16_t handles[kMaxConns];
  std::size_t n = 0;
  xSemaphoreTake(conn_mutex_, portMAX_DELAY);
  for (const Conn& c : conns_) {
    const bool sub = target == Target::kState     ? c.sub_state
                     : target == Target::kPrinter ? c.sub_printer
                     : target == Target::kPower   ? c.sub_power
                                                  : c.sub_evt;
    if (c.used && c.encrypted && sub) handles[n++] = c.handle;
  }
  xSemaphoreGive(conn_mutex_);
  const uint16_t attr = target == Target::kState ? state_handle_ : target == Target::kPower ? power_handle_ : printer_handle_;
  for (std::size_t i = 0; i < n; ++i) notifyRaw(handles[i], attr, data, len, may_wait);
}

void BleGateway::sendEvt(const char* json, std::size_t len, int only_conn, bool may_wait) {
  struct Target {
    uint16_t handle;
    uint16_t mtu;
  } targets[kMaxConns];
  std::size_t n = 0;
  xSemaphoreTake(conn_mutex_, portMAX_DELAY);
  for (const Conn& c : conns_) {
    if (!c.used || !c.encrypted || !c.sub_evt) continue;
    if (only_conn >= 0 && c.handle != static_cast<uint16_t>(only_conn)) continue;
    targets[n++] = {c.handle, c.mtu};
  }
  xSemaphoreGive(conn_mutex_);
  if (n == 0 || len > protocol::kEvtMaxMessage) return;

  xSemaphoreTake(tx_mutex_, portMAX_DELAY);
  const uint8_t id = next_msg_id_++;
  for (std::size_t t = 0; t < n; ++t) {
    const std::size_t payload = static_cast<std::size_t>(targets[t].mtu) - 3;
    const std::size_t frames = protocol::evtFrameCount(len, payload);
    uint8_t frame[256];
    for (std::size_t i = 0; i < frames; ++i) {
      const std::size_t flen = protocol::evtFrame(json, len, id, i, payload < sizeof(frame) ? payload : sizeof(frame), frame);
      if (!notifyRaw(targets[t].handle, evt_handle_, frame, flen, may_wait)) break;
    }
  }
  xSemaphoreGive(tx_mutex_);
}

void BleGateway::onState(const protocol::StateBytes& state, void* ctx) {
  auto* self = static_cast<BleGateway*>(ctx);
  protocol::StateBytes bytes = state;
  self->withPairingFlag(bytes);
  self->broadcast(Target::kState, bytes.data(), bytes.size(), true);
}

void BleGateway::onPrinter(const char* json, void* ctx) {
  static_cast<BleGateway*>(ctx)->broadcast(Target::kPrinter, json, std::strlen(json), true);
}

void BleGateway::onPower(const protocol::PowerBytes& power, void* ctx) {
  static_cast<BleGateway*>(ctx)->broadcast(Target::kPower, power.data(), power.size(), true);
}

void BleGateway::onEvent(const char* json, void* ctx) {
  static_cast<BleGateway*>(ctx)->sendEvt(json, std::strlen(json), -1, true);
}

void BleGateway::onCalibTick(void* arg) {
  auto* self = static_cast<BleGateway*>(arg);
  if (!self->calib_stream_.load() || static_cast<int32_t>(nowMs() - self->calib_stream_until_ms_) >= 0) {
    self->calib_stream_ = false;
    esp_timer_stop(timer(self->calib_timer_));
    return;
  }
  const SensorSnapshot s = self->d_.sensors->snapshot();
  char json[128];
  const int n = std::snprintf(json, sizeof(json), "{\"evt\":\"calib_raw\",\"raw\":%ld,\"g\":%.1f,\"stable\":%s}",
                              static_cast<long>(s.raw_last), static_cast<double>(s.weight_valid ? s.filtered_g : 0.0F),
                              s.stable ? "true" : "false");
  if (n > 0) self->sendEvt(json, static_cast<std::size_t>(n), -1, false);  // esp_timer task: no waiting
}

// ---------------------------------------------------------------------------- commands

void BleGateway::workerEntry(void* arg) { static_cast<BleGateway*>(arg)->workerRun(); }

void BleGateway::workerRun() {
  static Inbound in;  // ~520 bytes, kept off the task stack
  for (;;) {
    if (xQueueReceive(inbound_, &in, portMAX_DELAY) == pdTRUE) {
      handleCommand(in.conn_handle, in.data, in.len);
    }
  }
}

uint16_t BleGateway::mtuOf(uint16_t conn_handle) {
  uint16_t mtu = 23;
  xSemaphoreTake(conn_mutex_, portMAX_DELAY);
  if (Conn* c = findConn(conn_handle)) mtu = c->mtu;
  xSemaphoreGive(conn_mutex_);
  return mtu;
}

namespace {

constexpr std::size_t kHistoryBatch = 200;

struct HistoryBatch {
  protocol::HistoryRecord records[kHistoryBatch];
  std::size_t n = 0;
  bool power = false;  // which record kind to collect
};

bool isPowerRecord(const protocol::HistoryRecord& r) { return (r.flags & protocol::history_flags::kPowerRecord) != 0; }

struct KindCount {
  bool power;
  uint32_t n;
};

}  // namespace

// limit: a page size, so a long first sync does not hold the command worker for minutes and the
// app's other commands get answered between pages (contract v2 §4.4).
void BleGateway::streamHistory(uint16_t conn, uint32_t seq, uint32_t since, uint32_t limit, bool power) {
  history_cancel_ = false;
  // Both kinds share the journal: count only the requested one.
  KindCount kc{power, 0};
  d_.history->forEach(
      since,
      [](const protocol::HistoryRecord& r, void* ctx) {
        auto* k = static_cast<KindCount*>(ctx);
        if (isPowerRecord(r) == k->power) k->n++;
        return true;
      },
      &kc);
  const uint32_t total = std::min(limit, kc.n);
  char res[32];
  std::snprintf(res, sizeof(res), "{\"count\":%lu}", static_cast<unsigned long>(total));
  respondOk(conn, seq, res);

  const std::size_t payload = static_cast<std::size_t>(mtuOf(conn)) - 3;
  const std::size_t per_frame =
      std::min<std::size_t>(255, (payload - protocol::kHistoryFrameHeader) / protocol::kHistoryRecordSize);
  if (per_frame == 0) {
    ESP_LOGW(kTag, "MTU too small for history");
    return;
  }

  // Read in batches so the journal lock is never held while waiting on the radio.
  static HistoryBatch batch;
  batch.power = power;
  uint8_t frame[256];
  uint16_t frames = 0;
  uint32_t sent = 0;
  uint32_t cursor = since;
  bool done = false;
  while (!done && !history_cancel_.load() && sent < total) {
    batch.n = 0;
    d_.history->forEach(
        cursor,
        [](const protocol::HistoryRecord& r, void* ctx) {
          auto* b = static_cast<HistoryBatch*>(ctx);
          if (isPowerRecord(r) != b->power) return true;
          b->records[b->n++] = r;
          return b->n < kHistoryBatch;
        },
        &batch);
    if (batch.n == 0) break;
    done = batch.n < kHistoryBatch;
    cursor = batch.records[batch.n - 1].ts + 1;  // ts are unique within a kind

    // Only as many records as the page allows.
    batch.n = std::min<std::size_t>(batch.n, total - sent);
    for (std::size_t i = 0; i < batch.n && !history_cancel_.load(); i += per_frame) {
      const std::size_t count = std::min(per_frame, batch.n - i);
      frame[0] = protocol::kHistoryFrameData;
      frame[1] = static_cast<uint8_t>(count);
      frame[2] = static_cast<uint8_t>(frames);
      frame[3] = static_cast<uint8_t>(frames >> 8);
      for (std::size_t k = 0; k < count; ++k) {
        protocol::encodeHistory(batch.records[i + k], &frame[protocol::kHistoryFrameHeader + k * protocol::kHistoryRecordSize], false);
      }
      const std::size_t len = protocol::kHistoryFrameHeader + count * protocol::kHistoryRecordSize;
      if (!notifyRaw(conn, history_handle_, frame, len, true)) {
        ESP_LOGW(kTag, "history stream interrupted after %lu records", static_cast<unsigned long>(sent));
        return;
      }
      ++frames;
      sent += static_cast<uint32_t>(count);
    }
  }

  frame[0] = protocol::kHistoryFrameEnd;
  frame[1] = 0;
  frame[2] = static_cast<uint8_t>(frames);
  frame[3] = static_cast<uint8_t>(frames >> 8);
  notifyRaw(conn, history_handle_, frame, protocol::kHistoryFrameHeader, true);
  char done_json[64];
  const int n = std::snprintf(done_json, sizeof(done_json), "{\"evt\":\"history_done\",\"count\":%lu}",
                              static_cast<unsigned long>(sent));
  sendEvt(done_json, static_cast<std::size_t>(n), conn, true);
  ESP_LOGI(kTag, "history sync: %lu records in %u frames%s", static_cast<unsigned long>(sent), frames,
           history_cancel_.load() ? " (cancelled)" : "");
  history_cancel_ = false;
}

void BleGateway::respondOk(uint16_t conn_handle, uint32_t seq, const char* res_json) {
  const int n = std::snprintf(response_, sizeof(response_), "{\"seq\":%lu,\"ok\":true,\"res\":%s}",
                              static_cast<unsigned long>(seq), (res_json && res_json[0]) ? res_json : "{}");
  if (n > 0 && static_cast<std::size_t>(n) < sizeof(response_)) sendEvt(response_, n, conn_handle, true);
}

void BleGateway::respondErr(uint16_t conn_handle, uint32_t seq, const char* code, const char* msg) {
  char escaped[400];
  protocol::jsonEscape(msg != nullptr ? msg : "", escaped, sizeof(escaped));
  const int n = std::snprintf(response_, sizeof(response_), "{\"seq\":%lu,\"ok\":false,\"err\":\"%s\",\"msg\":\"%s\"}",
                              static_cast<unsigned long>(seq), code, escaped);
  if (n > 0 && static_cast<std::size_t>(n) < sizeof(response_)) sendEvt(response_, n, conn_handle, true);
}

namespace {

struct JsonPtr {
  explicit JsonPtr(cJSON* p) : ptr(p) {}
  ~JsonPtr() { cJSON_Delete(ptr); }
  JsonPtr(const JsonPtr&) = delete;
  JsonPtr& operator=(const JsonPtr&) = delete;
  cJSON* ptr;
};

bool num(const cJSON* root, const char* key, double& out) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, key);
  if (!cJSON_IsNumber(item)) return false;
  out = item->valuedouble;
  return true;
}

const char* str(const cJSON* root, const char* key) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, key);
  return cJSON_IsString(item) ? item->valuestring : nullptr;
}

struct CmdName {
  const char* name;
  CommandType type;
  uint32_t timeout_ms;
};

const CmdName kCommands[] = {
    {"get_state", CommandType::kGetState, kDefaultTimeoutMs},
    {"get_config", CommandType::kGetConfig, kDefaultTimeoutMs},
    {"set_config", CommandType::kSetConfig, kDefaultTimeoutMs},
    {"factory_reset", CommandType::kFactoryReset, kDefaultTimeoutMs},
    {"manual_report", CommandType::kManualReport, kDefaultTimeoutMs},
    {"bluetti_status", CommandType::kBluettiStatus, kDefaultTimeoutMs},
    {"new_spool", CommandType::kNewSpool, kLongTimeoutMs},
    {"activate_spool", CommandType::kActivateSpool, kDefaultTimeoutMs},
    {"update_spool", CommandType::kUpdateSpool, kDefaultTimeoutMs},
    {"archive_spool", CommandType::kArchiveSpool, kDefaultTimeoutMs},
    {"calib_get", CommandType::kCalibGet, kDefaultTimeoutMs},
    {"calib_zero", CommandType::kCalibZero, kLongTimeoutMs},
    {"calib_known", CommandType::kCalibKnown, kLongTimeoutMs},
    {"get_printer_status", CommandType::kGetPrinterStatus, kDefaultTimeoutMs},
    {"heat_bed", CommandType::kHeatBed, kDefaultTimeoutMs},
    {"heat_nozzle", CommandType::kHeatNozzle, kDefaultTimeoutMs},
    {"printer_cancel", CommandType::kPrinterCancel, kDefaultTimeoutMs},
    {"reprint", CommandType::kReprint, kDefaultTimeoutMs},
    {"load_filament", CommandType::kLoadFilament, kDefaultTimeoutMs},
    {"unload_filament", CommandType::kUnloadFilament, kDefaultTimeoutMs},
    {"list_files", CommandType::kListFiles, kDefaultTimeoutMs},
};

}  // namespace

void BleGateway::handleCommand(uint16_t conn, const char* json, std::size_t len) {
  JsonPtr root(cJSON_ParseWithLength(json, len));
  if (!cJSON_IsObject(root.ptr)) return respondErr(conn, 0, "invalid_json", "cannot parse command");
  double seq_d = 0;
  const uint32_t seq = num(root.ptr, "seq", seq_d) ? static_cast<uint32_t>(seq_d) : 0;
  const char* name = str(root.ptr, "cmd");
  if (name == nullptr) return respondErr(conn, seq, "invalid_args", "cmd is missing");
  ESP_LOGI(kTag, "cmd %s seq=%lu", name, static_cast<unsigned long>(seq));

  // Commands handled here: no domain state involved.
  if (std::strcmp(name, "get_info") == 0) {
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_BT);
    char res[256];
    std::snprintf(res, sizeof(res),
                  "{\"fw\":\"%s\",\"idf\":\"%s\",\"proto\":%d,\"mac\":\"%02x:%02x:%02x:%02x:%02x:%02x\","
                  "\"uptime\":%llu,\"heap_min\":%lu,\"rssi\":%d,\"reset\":\"%s\"}",
                  esp_app_get_description()->version, esp_get_idf_version(), kProtocolVersion, mac[0], mac[1], mac[2],
                  mac[3], mac[4], mac[5], static_cast<unsigned long long>(esp_timer_get_time() / 1000000),
                  static_cast<unsigned long>(esp_get_minimum_free_heap_size()), d_.wifi->rssi(), resetReason());
    return respondOk(conn, seq, res);
  }
  if (std::strcmp(name, "reboot") == 0) {
    respondOk(conn, seq, "{}");
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
  }
  if (std::strcmp(name, "calib_stream") == 0) {
    const cJSON* on = cJSON_GetObjectItemCaseSensitive(root.ptr, "on");
    if (!cJSON_IsBool(on)) return respondErr(conn, seq, "invalid_args", "on must be true/false");
    calib_stream_ = cJSON_IsTrue(on);
    esp_timer_stop(timer(calib_timer_));
    if (calib_stream_) {
      calib_stream_until_ms_ = nowMs() + kCalibStreamMs;
      esp_timer_start_periodic(timer(calib_timer_), kCalibTickUs);
    }
    return respondOk(conn, seq, "{}");
  }
  if (std::strcmp(name, "history_info") == 0) {
    if (d_.history == nullptr || !d_.history->ready()) return respondErr(conn, seq, "internal", "history unavailable");
    const platform::HistoryLog::Info i = d_.history->info();
    char res[128];
    std::snprintf(res, sizeof(res), "{\"count\":%lu,\"oldest\":%lu,\"newest\":%lu,\"period\":%u,\"capacity\":%lu}",
                  static_cast<unsigned long>(i.count), static_cast<unsigned long>(i.oldest),
                  static_cast<unsigned long>(i.newest), static_cast<unsigned>(d_.app->historyPeriodSeconds()),
                  static_cast<unsigned long>(i.capacity));
    return respondOk(conn, seq, res);
  }
  if (std::strcmp(name, "history_sync") == 0) {
    if (d_.history == nullptr || !d_.history->ready()) return respondErr(conn, seq, "internal", "history unavailable");
    double since = 0;
    double limit = 0;
    num(root.ptr, "since", since);
    num(root.ptr, "limit", limit);
    const char* kind = str(root.ptr, "kind");
    return streamHistory(conn, seq, since > 0 ? static_cast<uint32_t>(since) : 0,
                         limit > 0 ? static_cast<uint32_t>(limit) : UINT32_MAX,
                         kind != nullptr && std::strcmp(kind, "power") == 0);
  }
  if (std::strcmp(name, "history_cancel") == 0) {
    history_cancel_ = false;  // nothing is running if we got here
    return respondOk(conn, seq, "{}");
  }

  const CmdName* spec = nullptr;
  for (const CmdName& c : kCommands) {
    if (std::strcmp(c.name, name) == 0) spec = &c;
  }
  if (spec == nullptr) return respondErr(conn, seq, "unknown_cmd", name);

  Command cmd;
  cmd.type = spec->type;
  double v = 0;
  if (num(root.ptr, "spool_id", v)) cmd.spool_id = static_cast<uint32_t>(v);
  if (num(root.ptr, "nominal", v)) {
    cmd.has_nominal = true;
    cmd.nominal_g = static_cast<float>(v);
  }
  if (num(root.ptr, "core", v)) {
    cmd.has_core = true;
    cmd.core_g = static_cast<float>(v);
  }
  if (num(root.ptr, "baseline", v)) cmd.baseline_g = static_cast<float>(v);
  if (num(root.ptr, "baseline_ts", v)) cmd.baseline_ts = static_cast<uint32_t>(v);
  if (num(root.ptr, "grams", v)) cmd.grams = static_cast<float>(v);
  if (num(root.ptr, "target", v) || num(root.ptr, "target_temp", v)) cmd.int_arg = static_cast<int32_t>(v);
  if (num(root.ptr, "bed", v)) cmd.int_arg2 = static_cast<int32_t>(v);
  const char* text = str(root.ptr, spec->type == CommandType::kReprint         ? "file"
                                   : spec->type == CommandType::kFactoryReset ? "scope"
                                                                               : "name");
  if (text != nullptr && std::snprintf(cmd.text, sizeof(cmd.text), "%s", text) >= static_cast<int>(sizeof(cmd.text))) {
    return respondErr(conn, seq, "invalid_args", "text field too long");
  }
  if (spec->type == CommandType::kBluettiStatus &&
      cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root.ptr, "forget"))) {
    cmd.int_arg = 1;
  }
  if (spec->type == CommandType::kCalibKnown && !(cmd.grams > 0.0F)) {
    return respondErr(conn, seq, "invalid_args", "grams is required");
  }

  char* patch = nullptr;
  if (spec->type == CommandType::kSetConfig) {
    const cJSON* p = cJSON_GetObjectItemCaseSensitive(root.ptr, "patch");
    if (!cJSON_IsObject(p)) return respondErr(conn, seq, "invalid_args", "patch must be an object");
    patch = cJSON_PrintUnformatted(p);
    cmd.payload = patch;
  }

  const bool answered = d_.app->call(cmd, result_, reply_, spec->timeout_ms);
  cJSON_free(patch);
  if (!answered) return respondErr(conn, seq, "internal", "timeout");
  if (!result_.ok) return respondErr(conn, seq, result_.err, result_.msg);
  respondOk(conn, seq, result_.res);

  if (spec->type == CommandType::kFactoryReset && std::strcmp(cmd.text, "all") == 0) {
    ESP_LOGW(kTag, "factory reset: removing bonds and rebooting");
    vTaskDelay(pdMS_TO_TICKS(500));
    ble_store_clear();
    esp_restart();
  }
}

}  // namespace fsense::services
