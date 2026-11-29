#include "bluetti_client/bluetti_client.hpp"

#include <cstdio>
#include <cstring>

#include "bluetti/crypto.hpp"
#include "bluetti/modbus.hpp"
#include "esp_log.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_mbuf.h"

namespace fsense::services {
namespace {

constexpr const char* kTag = "fs.bluetti";
constexpr UBaseType_t kPriority = 3;
constexpr uint16_t kNoConn = 0xFFFF;
constexpr uint16_t kServiceUuid = 0xFF00;
constexpr uint16_t kNotifyUuid = 0xFF01;
constexpr uint16_t kWriteUuid = 0xFF02;
constexpr uint16_t kCccdUuid = 0x2902;
constexpr const char* kNamePrefix = "AC50P";
constexpr uint32_t kScanMs = 12000;
constexpr uint32_t kConnectMs = 10000;
constexpr int kConnectAttempts = 3;
constexpr uint32_t kHandshakeMs = 20000;
constexpr uint32_t kResponseMs = 5000;

uint32_t nowMs() { return pdTICKS_TO_MS(xTaskGetTickCount()); }

// Walks the AD structures by hand: ble_hs_adv_parse_fields() rejects the whole BLUETTI
// advertisement (one of its fields does not pass NimBLE's checks), name included.
// Returns the name length (0 if none); sets has_service when 16-bit UUID 0xFF00 is listed.
std::size_t advName(const uint8_t* d, std::size_t len, uint8_t* name, std::size_t cap, bool& has_service) {
  std::size_t out = 0;
  for (std::size_t i = 0; i + 1 < len;) {
    const std::size_t field = d[i];
    if (field == 0 || i + 1 + field > len) break;
    const uint8_t type = d[i + 1];
    const uint8_t* v = d + i + 2;
    const std::size_t vlen = field - 1;
    if ((type == 0x09 || (type == 0x08 && out == 0)) && vlen > 0) {
      out = vlen < cap ? vlen : cap;
      std::memcpy(name, v, out);
    }
    if (type == 0x02 || type == 0x03) {
      for (std::size_t k = 0; k + 1 < vlen; k += 2) {
        if ((v[k] | (v[k + 1] << 8)) == kServiceUuid) has_service = true;
      }
    }
    i += 1 + field;
  }
  return out;
}

int gapCb(struct ble_gap_event* e, void* arg) { return static_cast<BluettiClient*>(arg)->onGap(e); }
int svcCb(uint16_t conn, const struct ble_gatt_error* err, const struct ble_gatt_svc* svc, void* arg) {
  return static_cast<BluettiClient*>(arg)->onDiscSvc(conn, err, svc);
}
int chrCb(uint16_t conn, const struct ble_gatt_error* err, const struct ble_gatt_chr* chr, void* arg) {
  return static_cast<BluettiClient*>(arg)->onDiscChr(conn, err, chr);
}
int dscCb(uint16_t conn, const struct ble_gatt_error* err, uint16_t chr_val, const struct ble_gatt_dsc* dsc,
          void* arg) {
  return static_cast<BluettiClient*>(arg)->onDiscDsc(conn, err, chr_val, dsc);
}
int writeCb(uint16_t conn, const struct ble_gatt_error* err, struct ble_gatt_attr*, void* arg) {
  return static_cast<BluettiClient*>(arg)->onWrite(conn, err);
}
int mtuCb(uint16_t conn, const struct ble_gatt_error* err, uint16_t mtu, void* arg) {
  return static_cast<BluettiClient*>(arg)->onMtu(conn, err, mtu);
}

}  // namespace

// ---------------------------------------------------------------------------- public API

esp_err_t BluettiClient::start(ReadingCallback on_reading, void* ctx) {
  if (task_ != nullptr) return ESP_ERR_INVALID_STATE;
  on_reading_ = on_reading;
  ctx_ = ctx;
  mutex_ = xSemaphoreCreateMutexStatic(&mutex_buf_);
  queue_ = xQueueCreateStatic(kQueueDepth, sizeof(Event), queue_storage_, &queue_buf_);
  if (!bluetti::crypto::init()) return ESP_FAIL;
  task_ = xTaskCreateStatic(&BluettiClient::taskEntry, "bluetti", kStackBytes, this, kPriority, task_stack_,
                            &task_buf_);
  if (enabled_.load()) command(Cmd::kPoll);  // enabled from the stored config before we started
  return task_ != nullptr ? ESP_OK : ESP_FAIL;
}

void BluettiClient::command(Cmd c) {
  Event e{};
  e.type = Ev::kCommand;
  e.cmd = c;
  post(e);
}

// Safe before start(): app_core applies the stored config before the task (and NimBLE) runs.
void BluettiClient::setEnabled(bool on) {
  enabled_ = on;
  command(on ? Cmd::kEnable : Cmd::kDisable);
}
void BluettiClient::setPollSeconds(uint32_t seconds) { poll_ms_ = (seconds < 20 ? 20 : seconds) * 1000U; }
void BluettiClient::pollNow() { command(Cmd::kPoll); }
void BluettiClient::forgetStation() { command(Cmd::kForget); }

BluettiClient::Status BluettiClient::status() const {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  Status s = status_;
  xSemaphoreGive(mutex_);
  s.enabled = enabled_.load();
  return s;
}

bool BluettiClient::post(const Event& e) { return queue_ != nullptr && xQueueSend(queue_, &e, 0) == pdTRUE; }

// ---------------------------------------------------------------------------- NimBLE callbacks

int BluettiClient::onGap(void* raw) {
  auto* e = static_cast<ble_gap_event*>(raw);
  Event ev{};
  switch (e->type) {
    case BLE_GAP_EVENT_DISC: {
      disc_reports_++;
      bool has_service = false;
      ev.len = static_cast<uint16_t>(
          advName(e->disc.data, e->disc.length_data, ev.data, sizeof(ev.data) - 1, has_service));
      if (ev.len == 0 && !has_service) return 0;
      ev.type = Ev::kDisc;
      ev.props = has_service ? 1 : 0;
      ev.addr_type = e->disc.addr.type;
      std::memcpy(ev.addr, e->disc.addr.val, 6);
      break;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
      ev.type = Ev::kDiscDone;
      break;
    case BLE_GAP_EVENT_CONNECT:
      ev.type = e->connect.status == 0 ? Ev::kConnected : Ev::kConnectFailed;
      ev.status = e->connect.status;
      ev.conn = e->connect.conn_handle;
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      ev.type = Ev::kDisconnected;
      ev.status = e->disconnect.reason;
      ev.conn = e->disconnect.conn.conn_handle;
      break;
    case BLE_GAP_EVENT_NOTIFY_RX: {
      ev.type = Ev::kNotify;
      ev.conn = e->notify_rx.conn_handle;
      ev.a = e->notify_rx.attr_handle;
      const uint16_t len = OS_MBUF_PKTLEN(e->notify_rx.om);
      ev.len = len < sizeof(ev.data) ? len : sizeof(ev.data);
      os_mbuf_copydata(e->notify_rx.om, 0, ev.len, ev.data);
      break;
    }
    case BLE_GAP_EVENT_MTU:
      ev.type = Ev::kMtu;
      ev.conn = e->mtu.conn_handle;
      ev.a = e->mtu.value;
      break;
    default:
      return 0;
  }
  post(ev);
  return 0;
}

int BluettiClient::onDiscSvc(uint16_t conn, const void* error, const void* svc) {
  const auto* err = static_cast<const ble_gatt_error*>(error);
  const auto* s = static_cast<const ble_gatt_svc*>(svc);
  Event ev{};
  ev.conn = conn;
  if (err->status == 0 && s != nullptr) {
    ev.type = Ev::kSvc;
    ev.a = s->start_handle;
    ev.b = s->end_handle;
  } else {
    ev.type = Ev::kSvcDone;
    ev.status = err->status == BLE_HS_EDONE ? 0 : err->status;
  }
  post(ev);
  return 0;
}

int BluettiClient::onDiscChr(uint16_t conn, const void* error, const void* chr) {
  const auto* err = static_cast<const ble_gatt_error*>(error);
  const auto* c = static_cast<const ble_gatt_chr*>(chr);
  Event ev{};
  ev.conn = conn;
  if (err->status == 0 && c != nullptr) {
    ev.type = Ev::kChr;
    ev.a = c->uuid.u.type == BLE_UUID_TYPE_16 ? ble_uuid_u16(&c->uuid.u) : 0;
    ev.b = c->val_handle;
    ev.props = c->properties;
  } else {
    ev.type = Ev::kChrDone;
    ev.status = err->status == BLE_HS_EDONE ? 0 : err->status;
  }
  post(ev);
  return 0;
}

int BluettiClient::onDiscDsc(uint16_t conn, const void* error, uint16_t, const void* dsc) {
  const auto* err = static_cast<const ble_gatt_error*>(error);
  const auto* d = static_cast<const ble_gatt_dsc*>(dsc);
  Event ev{};
  ev.conn = conn;
  if (err->status == 0 && d != nullptr) {
    ev.type = Ev::kDsc;
    ev.a = d->uuid.u.type == BLE_UUID_TYPE_16 ? ble_uuid_u16(&d->uuid.u) : 0;
    ev.b = d->handle;
  } else {
    ev.type = Ev::kDscDone;
    ev.status = err->status == BLE_HS_EDONE ? 0 : err->status;
  }
  post(ev);
  return 0;
}

int BluettiClient::onWrite(uint16_t conn, const void* error) {
  Event ev{};
  ev.type = Ev::kWriteDone;
  ev.conn = conn;
  ev.status = static_cast<const ble_gatt_error*>(error)->status;
  post(ev);
  return 0;
}

int BluettiClient::onMtu(uint16_t conn, const void* error, uint16_t mtu) {
  Event ev{};
  ev.type = Ev::kMtu;
  ev.conn = conn;
  ev.status = static_cast<const ble_gatt_error*>(error)->status;
  ev.a = mtu;
  post(ev);
  return 0;
}

// ---------------------------------------------------------------------------- task

void BluettiClient::taskEntry(void* arg) { static_cast<BluettiClient*>(arg)->run(); }

void BluettiClient::run() {
  ESP_LOGI(kTag, "ready, %s", enabled_.load() ? "polling" : "disabled");
  for (;;) {
    const TickType_t wait = enabled_.load() ? pdMS_TO_TICKS(poll_ms_.load()) : portMAX_DELAY;
    bool do_poll = false;
    if (xQueueReceive(queue_, &ev_, wait) == pdTRUE) {
      if (ev_.type != Ev::kCommand) continue;  // late NimBLE event from a finished poll
      switch (ev_.cmd) {
        case Cmd::kEnable:
          enabled_ = true;
          do_poll = true;
          break;
        case Cmd::kDisable:
          enabled_ = false;
          break;
        case Cmd::kForget:
          found_ = false;
          type_checked_ = false;
          break;
        case Cmd::kPoll:
          do_poll = true;
          break;
        case Cmd::kNone:
          break;
      }
    } else {
      do_poll = enabled_.load();
    }
    if (do_poll && ble_hs_synced()) poll();
  }
}

void BluettiClient::fail(const char* what) {
  ESP_LOGW(kTag, "poll failed: %s", what);
  xSemaphoreTake(mutex_, portMAX_DELAY);
  status_.failures++;
  std::snprintf(status_.last_error, sizeof(status_.last_error), "%s", what);
  xSemaphoreGive(mutex_);
}

bool BluettiClient::poll() {
  const uint32_t t0 = nowMs();
  xSemaphoreTake(mutex_, portMAX_DELAY);
  status_.polls++;
  xSemaphoreGive(mutex_);
  stash_count_ = 0;
  err_ = nullptr;
  ble_hs_id_infer_auto(0, &own_addr_type_);

  if (!found_ && !scan(kScanMs)) {
    fail("station not found");
    return false;
  }
  if (!connect()) {
    fail(err_ != nullptr ? err_ : "connect");
    return false;
  }
  bool ok = discover() && handshake();
  if (ok && !type_checked_) {
    uint16_t words[6];
    if (readBlock(bluetti::kDeviceType.address, bluetti::kDeviceType.count, words)) {
      type_checked_ = true;
      if (!bluetti::deviceTypeIs(words, kNamePrefix)) ESP_LOGW(kTag, "station is not an AC50P: registers may differ");
    }
  }
  bluetti::Ac50pReading reading;
  for (std::size_t i = 0; ok && i < bluetti::kAc50pPollBlocks; ++i) {
    uint16_t words[bluetti::kMaxReadCount];
    ok = readBlock(bluetti::kAc50pPoll[i].address, bluetti::kAc50pPoll[i].count, words);
    if (ok) reading.setBlock(i, words);
  }
  disconnect();
  const uint32_t took = nowMs() - t0;
  if (!ok || !reading.complete()) {
    fail(err_ != nullptr ? err_ : "read");
    return false;
  }
  const domain::PowerReading r = reading.reading();
  xSemaphoreTake(mutex_, portMAX_DELAY);
  status_.has_reading = true;
  status_.last = r;
  status_.last_ok_ms = nowMs();
  status_.last_duration_ms = took;
  status_.last_error[0] = '\0';
  xSemaphoreGive(mutex_);
  ESP_LOGI(kTag, "%u%% in ac %u / dc %u W, out ac %u / dc %u W, grid %u.%u V, %lu ms", r.soc, r.ac_in_w, r.dc_in_w,
           r.ac_out_w, r.dc_out_w, r.grid_v_x10 / 10, r.grid_v_x10 % 10, static_cast<unsigned long>(took));
  if (on_reading_ != nullptr) on_reading_(r, ctx_);
  return true;
}

bool BluettiClient::scan(uint32_t ms) {
  ble_gap_disc_params params{};
  params.passive = 0;  // the name may come only in the scan response
  // The controller's duplicate filter can drop the scan response of an address it already
  // reported, and with it the name: keep every report.
  params.filter_duplicates = 0;
  params.itvl = 0x50;    // 50 ms
  params.window = 0x30;  // 30 ms: leaves air time for Wi-Fi and the phone link
  disc_reports_ = 0;
  uint32_t named = 0;
  char seen[64] = {};
  int rc = ble_gap_disc(own_addr_type_, static_cast<int32_t>(ms), &params, gapCb, this);
  if (rc != 0) {
    ESP_LOGW(kTag, "scan start rc=%d", rc);
    return false;
  }
  const uint32_t deadline = nowMs() + ms + 1000;
  while (nowMs() < deadline) {
    if (xQueueReceive(queue_, &ev_, pdMS_TO_TICKS(500)) != pdTRUE) continue;
    if (ev_.type == Ev::kDiscDone) break;
    if (ev_.type != Ev::kDisc) continue;
    ev_.data[ev_.len] = '\0';
    named++;
    if (std::strlen(seen) + ev_.len + 2 < sizeof(seen) && std::strstr(seen, reinterpret_cast<const char*>(ev_.data)) == nullptr) {
      std::strcat(seen, reinterpret_cast<const char*>(ev_.data));
      std::strcat(seen, " ");
    }
    if (std::strncmp(reinterpret_cast<const char*>(ev_.data), kNamePrefix, std::strlen(kNamePrefix)) != 0) continue;
    ble_gap_disc_cancel();
    found_ = true;
    addr_type_ = ev_.addr_type;
    std::memcpy(addr_, ev_.addr, 6);
    std::snprintf(name_, sizeof(name_), "%.23s", reinterpret_cast<const char*>(ev_.data));
    xSemaphoreTake(mutex_, portMAX_DELAY);
    status_.found = true;
    std::memcpy(status_.addr, addr_, 6);
    std::snprintf(status_.name, sizeof(status_.name), "%s", name_);
    xSemaphoreGive(mutex_);
    ESP_LOGI(kTag, "found %s %02x:%02x:%02x:%02x:%02x:%02x", name_, addr_[5], addr_[4], addr_[3], addr_[2], addr_[1],
             addr_[0]);
    return true;
  }
  ble_gap_disc_cancel();
  ESP_LOGW(kTag, "scan: %lu reports, %lu named, names: %s", static_cast<unsigned long>(disc_reports_.load()),
           static_cast<unsigned long>(named), seen[0] != '\0' ? seen : "-");
  return false;
}

bool BluettiClient::connect() {
  ble_addr_t peer{};
  peer.type = addr_type_;
  std::memcpy(peer.val, addr_, 6);
  for (int attempt = 1; attempt <= kConnectAttempts; ++attempt) {
    const int rc = ble_gap_connect(own_addr_type_, &peer, static_cast<int32_t>(kConnectMs), nullptr, gapCb, this);
    if (rc != 0) {
      ESP_LOGW(kTag, "connect attempt %d: rc=%d", attempt, rc);
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    Event out{};
    if (wait(Ev::kConnected, kConnectMs + 2000, out)) {
      conn_ = out.conn;
      return true;
    }
    ESP_LOGW(kTag, "connect attempt %d failed (status %d)", attempt, out.status);
    ble_gap_conn_cancel();
  }
  return false;
}

bool BluettiClient::discover() {
  Event out{};
  mtu_ = 23;
  if (ble_gattc_exchange_mtu(conn_, mtuCb, this) == 0 && wait(Ev::kMtu, 3000, out) && out.status == 0) {
    mtu_ = out.a;
  }
  ble_uuid16_t svc = BLE_UUID16_INIT(kServiceUuid);
  svc_start_ = svc_end_ = 0;
  if (ble_gattc_disc_svc_by_uuid(conn_, &svc.u, svcCb, this) != 0) return false;
  for (;;) {
    if (!wait(Ev::kSvc, 5000, out)) return false;
    if (out.type == Ev::kSvcDone) break;
    svc_start_ = out.a;
    svc_end_ = out.b;
  }
  if (svc_start_ == 0) {
    err_ = "no ff00 service";
    return false;
  }
  notify_handle_ = write_handle_ = cccd_handle_ = 0;
  if (ble_gattc_disc_all_chrs(conn_, svc_start_, svc_end_, chrCb, this) != 0) return false;
  for (;;) {
    if (!wait(Ev::kChr, 5000, out)) return false;
    if (out.type == Ev::kChrDone) break;
    if (out.a == kNotifyUuid) notify_handle_ = out.b;
    if (out.a == kWriteUuid) write_handle_ = out.b;
  }
  if (notify_handle_ == 0 || write_handle_ == 0) {
    err_ = "no ff01/ff02";
    return false;
  }
  if (ble_gattc_disc_all_dscs(conn_, notify_handle_, svc_end_, dscCb, this) != 0) return false;
  for (;;) {
    if (!wait(Ev::kDsc, 5000, out)) return false;
    if (out.type == Ev::kDscDone) break;
    if (out.a == kCccdUuid && cccd_handle_ == 0) cccd_handle_ = out.b;
  }
  if (cccd_handle_ == 0) cccd_handle_ = static_cast<uint16_t>(notify_handle_ + 1);  // usual layout
  return true;
}

bool BluettiClient::handshake() {
  session_.reset();
  const uint8_t enable_notify[2] = {0x01, 0x00};
  Event out{};
  if (ble_gattc_write_flat(conn_, cccd_handle_, enable_notify, sizeof(enable_notify), writeCb, this) != 0 ||
      !wait(Ev::kWriteDone, 3000, out) || out.status != 0) {
    if (err_ == nullptr) err_ = "subscribe";
    return false;
  }
  if (!waitSessionEvent(bluetti::Session::Event::kReady, kHandshakeMs)) {
    if (err_ == nullptr) err_ = "handshake";
    return false;
  }
  return true;
}

bool BluettiClient::waitSessionEvent(bluetti::Session::Event want, uint32_t timeout_ms) {
  const uint32_t deadline = nowMs() + timeout_ms;
  Event out{};
  while (nowMs() < deadline) {
    if (!wait(Ev::kNotify, deadline - nowMs(), out)) return false;
    if (out.a != notify_handle_) continue;
    const bluetti::Session::Event se = session_.onNotify(out.data, out.len);
    if (se == bluetti::Session::Event::kFailed) return false;
    if (se == bluetti::Session::Event::kWrite && !writeFrame(session_.tx(), session_.txLen())) return false;
    if (se == want) return true;
  }
  return false;
}

bool BluettiClient::readBlock(uint16_t address, uint16_t count, uint16_t* words) {
  uint8_t req[bluetti::kReadRequestSize];
  bluetti::buildReadRequest(address, count, req);
  if (!session_.buildCommand(req, sizeof(req)) || !writeFrame(session_.tx(), session_.txLen())) return false;
  if (!waitSessionEvent(bluetti::Session::Event::kMessage, kResponseMs)) {
    ESP_LOGW(kTag, "no answer for %u+%u", address, count);
    if (err_ == nullptr) err_ = "no answer";
    return false;
  }
  const bluetti::ModbusResult r = bluetti::parseReadResponse(session_.message(), session_.messageLen(), count, words);
  if (r != bluetti::ModbusResult::kOk) {
    ESP_LOGW(kTag, "bad answer for %u+%u (%d)", address, count, static_cast<int>(r));
    if (err_ == nullptr) err_ = "bad answer";
    return false;
  }
  return true;
}

bool BluettiClient::writeFrame(const uint8_t* data, std::size_t len) {
  int rc = 0;
  if (len + 3 <= mtu_) {
    rc = ble_gattc_write_flat(conn_, write_handle_, data, static_cast<uint16_t>(len), writeCb, this);
  } else {
    os_mbuf* om = ble_hs_mbuf_from_flat(data, static_cast<uint16_t>(len));
    rc = om == nullptr ? BLE_HS_ENOMEM : ble_gattc_write_long(conn_, write_handle_, 0, om, writeCb, this);
  }
  Event out{};
  if (rc != 0 || !wait(Ev::kWriteDone, 3000, out) || out.status != 0) {
    ESP_LOGW(kTag, "write failed rc=%d status=%d", rc, out.status);
    return false;
  }
  return true;
}

void BluettiClient::disconnect() {
  if (conn_ == kNoConn) return;
  if (ble_gap_terminate(conn_, BLE_ERR_REM_USER_CONN_TERM) == 0) {
    Event out{};
    wait(Ev::kDisconnected, 3000, out);
  }
  conn_ = kNoConn;
}

// Waits for an event of type `want` (its *Done twin also returns). Notifications that arrive
// meanwhile are stashed for the next wait(kNotify); a disconnect aborts.
bool BluettiClient::wait(Ev want, uint32_t timeout_ms, Event& out) {
  if (want == Ev::kNotify && stash_count_ > 0) {
    out = stash_[stash_head_];
    stash_head_ = (stash_head_ + 1) % kStash;
    stash_count_--;
    return true;
  }
  const uint32_t deadline = nowMs() + timeout_ms;
  for (;;) {
    const uint32_t now = nowMs();
    if (now >= deadline) return false;
    if (xQueueReceive(queue_, &ev_, pdMS_TO_TICKS(deadline - now)) != pdTRUE) return false;
    const Ev t = ev_.type;
    if (t == Ev::kCommand) {
      if (ev_.cmd == Cmd::kDisable) enabled_ = false;
      continue;
    }
    if (t == Ev::kConnectFailed && want == Ev::kConnected) {
      out = ev_;
      return false;
    }
    if (t == Ev::kDisconnected && (conn_ == kNoConn || ev_.conn == conn_)) {
      out = ev_;
      if (want == Ev::kDisconnected) return true;
      conn_ = kNoConn;
      if (err_ == nullptr) err_ = "station disconnected";
      return false;
    }
    const bool match = t == want || (want == Ev::kSvc && t == Ev::kSvcDone) ||
                       (want == Ev::kChr && t == Ev::kChrDone) || (want == Ev::kDsc && t == Ev::kDscDone);
    if (match) {
      out = ev_;
      return true;
    }
    if (t == Ev::kNotify && stash_count_ < kStash) {
      stash_[(stash_head_ + stash_count_) % kStash] = ev_;
      stash_count_++;
    }
  }
}

}  // namespace fsense::services
