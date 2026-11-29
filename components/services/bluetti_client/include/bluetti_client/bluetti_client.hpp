#pragma once

// BLE central for the BLUETTI power station (docs/bluetti-plan.md, B2). Polls: connect,
// handshake, read the AC50P registers, disconnect — so the BLUETTI app can use the single
// station connection between polls. NimBLE callbacks only copy events into the task queue.

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "bluetti/ac50p.hpp"
#include "bluetti/session.hpp"
#include "domain/power_policy.hpp"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

namespace fsense::services {

class BluettiClient {
 public:
  using ReadingCallback = void (*)(const domain::PowerReading& reading, void* ctx);

  struct Status {
    bool enabled = false;
    bool found = false;
    char name[24] = {};
    uint8_t addr[6] = {};
    bool has_reading = false;
    domain::PowerReading last{};
    uint32_t last_ok_ms = 0;
    uint32_t polls = 0;
    uint32_t failures = 0;
    uint32_t last_duration_ms = 0;
    char last_error[48] = {};
  };

  // Start after BleGateway::start(): the task calls NimBLE (nimble_port_init must have run).
  esp_err_t start(ReadingCallback on_reading, void* ctx);

  void setEnabled(bool on);
  void setPollSeconds(uint32_t seconds);
  void pollNow();
  void forgetStation();  // scan again on the next poll
  Status status() const;

  // NimBLE callbacks (host task); public for the C trampolines.
  int onGap(void* event);
  int onDiscSvc(uint16_t conn, const void* error, const void* svc);
  int onDiscChr(uint16_t conn, const void* error, const void* chr);
  int onDiscDsc(uint16_t conn, const void* error, uint16_t chr_val, const void* dsc);
  int onWrite(uint16_t conn, const void* error);
  int onMtu(uint16_t conn, const void* error, uint16_t mtu);

 private:
  enum class Ev : uint8_t {
    kCommand,
    kDisc, kDiscDone,
    kConnected, kConnectFailed, kDisconnected,
    kMtu,
    kSvc, kSvcDone,
    kChr, kChrDone,
    kDsc, kDscDone,
    kWriteDone,
    kNotify,
  };
  enum class Cmd : uint8_t { kNone, kPoll, kEnable, kDisable, kForget };

  struct Event {
    Ev type;
    Cmd cmd;
    int status;
    uint16_t conn;
    uint16_t a;      // handle / start / mtu / uuid16
    uint16_t b;      // end handle / value handle
    uint8_t props;
    uint8_t addr_type;
    uint8_t addr[6];
    uint16_t len;
    uint8_t data[247];
  };

  static void taskEntry(void* arg);
  void run();
  bool post(const Event& e);
  void command(Cmd c);

  bool poll();
  bool scan(uint32_t ms);
  bool connect();
  bool discover();
  bool handshake();
  bool readBlock(uint16_t address, uint16_t count, uint16_t* words);
  bool writeFrame(const uint8_t* data, std::size_t len);
  void disconnect();
  bool wait(Ev want, uint32_t timeout_ms, Event& out);
  bool waitSessionEvent(bluetti::Session::Event want, uint32_t timeout_ms);
  void fail(const char* what);

  ReadingCallback on_reading_ = nullptr;
  void* ctx_ = nullptr;
  std::atomic<bool> enabled_{false};
  std::atomic<uint32_t> poll_ms_{60000};
  std::atomic<uint32_t> disc_reports_{0};

  // Station (from the scan) and the current connection.
  const char* err_ = nullptr;  // first failure reason of the current poll
  bool found_ = false;
  bool type_checked_ = false;
  uint8_t addr_[6] = {};
  uint8_t addr_type_ = 0;
  char name_[24] = {};
  uint8_t own_addr_type_ = 0;
  uint16_t conn_ = 0xFFFF;
  uint16_t mtu_ = 23;
  uint16_t svc_start_ = 0;
  uint16_t svc_end_ = 0;
  uint16_t notify_handle_ = 0;
  uint16_t write_handle_ = 0;
  uint16_t cccd_handle_ = 0;

  // Notifications that arrive while waiting for something else (e.g. a write response).
  static constexpr std::size_t kStash = 6;
  Event stash_[kStash]{};
  std::size_t stash_head_ = 0;
  std::size_t stash_count_ = 0;

  bluetti::Session session_;
  Event ev_{};  // scratch, too large for the stack

  mutable SemaphoreHandle_t mutex_ = nullptr;
  StaticSemaphore_t mutex_buf_{};
  Status status_{};

  static constexpr std::size_t kQueueDepth = 10;
  QueueHandle_t queue_ = nullptr;
  StaticQueue_t queue_buf_{};
  uint8_t queue_storage_[kQueueDepth * sizeof(Event)]{};

  static constexpr uint32_t kStackBytes = 8192;
  TaskHandle_t task_ = nullptr;
  StaticTask_t task_buf_{};
  StackType_t task_stack_[kStackBytes]{};
};

}  // namespace fsense::services
