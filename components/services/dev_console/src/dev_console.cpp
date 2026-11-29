#include "dev_console/dev_console.hpp"

#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "esp_console.h"
#include "esp_log.h"
#include "esp_random.h"
#include "domain/config_keys.hpp"
#include "esp_system.h"
#include "esp_timer.h"

namespace fsense::services {
namespace {

constexpr const char* kTag = "fs.console";
const char* mask(bool has) { return has ? "***" : "(empty)"; }

}  // namespace

esp_err_t DevConsole::start(platform::ConfigStore& store, SensorService& sensors, AppCore& app) {
  store_ = &store;
  sensors_ = &sensors;
  app_ = &app;
  reply_ = xQueueCreateStatic(1, sizeof(CommandResult), reply_storage_, &reply_buf_);

  esp_console_repl_t* repl = nullptr;
  esp_console_repl_config_t repl_cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
  repl_cfg.prompt = "fs> ";
  repl_cfg.max_cmdline_length = 256;
  repl_cfg.task_stack_size = 6144;
  esp_console_dev_usb_serial_jtag_config_t dev_cfg = {};
  esp_err_t err = esp_console_new_repl_usb_serial_jtag(&dev_cfg, &repl_cfg, &repl);
  if (err != ESP_OK) return err;

  struct Entry {
    const char* name;
    const char* help;
    const char* hint;
    esp_console_cmd_func_with_context_t fn;
  };
  const Entry entries[] = {
      {"weight", "Current weight, stability and raw HX711 statistics", nullptr, &DevConsole::cmdWeight},
      {"env", "Last BME280 reading", nullptr, &DevConsole::cmdEnv},
      {"calib", "Scale calibration: show | zero (empty platform) | known <grams>", "show|zero|known <g>",
       &DevConsole::cmdCalib},
      {"cfg", "Device config: show | migration | keys | set <key> <value>", "show|migration|keys|set <k> <v>",
       &DevConsole::cmdCfg},
      {"status", "Spool, weight, environment, Wi-Fi and printer state", nullptr, &DevConsole::cmdStatus},
      {"report", "Send the status report to Telegram", nullptr, &DevConsole::cmdReport},
      {"spool", "show | new <nominal_g> [core=<g>] [name...] | update nominal|core|name <v> | archive",
       "show|new|update|archive", &DevConsole::cmdSpool},
      {"printer", "status | files | heat_bed <C> | heat_nozzle <C> | cancel | reprint [file] [bed=<C>] | load [C] | unload",
       "status|files|heat_bed|heat_nozzle|cancel|reprint|load|unload", &DevConsole::cmdPrinter},
      {"power", "BLUETTI station: status | on | off | read | forget | poll <s> (on/off/poll until reboot; "
                "persistent: cfg set bluetti.enabled|bluetti.poll_s)", "status|on|off|read|forget|poll <s>",
       &DevConsole::cmdPower},
      {"diag", "Heap, uptime, reset reason, task stacks", nullptr, &DevConsole::cmdDiag},
      {"reboot", "Restart the device", nullptr, &DevConsole::cmdReboot},
  };
  for (const Entry& e : entries) {
    esp_console_cmd_t cmd{};
    cmd.command = e.name;
    cmd.help = e.help;
    cmd.hint = e.hint;
    cmd.func_w_context = e.fn;
    cmd.context = this;
    err = esp_console_cmd_register(&cmd);
    if (err != ESP_OK) return err;
  }
  esp_console_register_help_command();
  return esp_console_start_repl(repl);
}

int DevConsole::cmdWeight(void* ctx, int, char**) {
  const SensorSnapshot s = static_cast<DevConsole*>(ctx)->sensors_->snapshot();
  if (!s.hx711_ok) {
    printf("hx711: no data (samples=%" PRIu32 " errors=%" PRIu32 ")\n", s.samples, s.read_errors);
    return 1;
  }
  printf("raw last=%" PRId32 " mean=%" PRId32 " spread=%" PRId32 " (n=%u) samples=%" PRIu32 " errors=%" PRIu32 "\n",
         s.raw_last, s.raw_mean, s.raw_spread, s.raw_count, s.samples, s.read_errors);
  if (!s.calibrated) {
    printf("weight: not calibrated (calib zero, then calib known <g>)\n");
    return 0;
  }
  printf("weight %.1f g (%s)\n", static_cast<double>(s.filtered_g), s.stable ? "stable" : "settling");
  if (s.stable) printf("stable %.2f g\n", static_cast<double>(s.stable_g));
  return 0;
}

int DevConsole::cmdEnv(void* ctx, int, char**) {
  const SensorSnapshot s = static_cast<DevConsole*>(ctx)->sensors_->snapshot();
  if (!s.env_ok) {
    printf("bme280: no data\n");
    return 1;
  }
  printf("T=%.2f C  H=%.1f %%  P=%.1f hPa  (%" PRIu32 " s ago)\n", static_cast<double>(s.temp_c),
         static_cast<double>(s.humidity_pct), static_cast<double>(s.pressure_hpa), s.env_age_ms / 1000);
  return 0;
}

int DevConsole::execute(uint32_t timeout_ms) {
  if (!app_->call(cmd_, result_, reply_, timeout_ms)) {
    printf("timeout waiting for app_core\n");
    return 1;
  }
  if (!result_.ok) {
    printf("error %s: %s\n", result_.err, result_.msg);
    return 1;
  }
  if (result_.msg[0] != '\0') printf("%s\n", result_.msg);
  if (result_.res[0] != '\0' && std::strcmp(result_.res, "{}") != 0) printf("res %s\n", result_.res);
  return 0;
}

namespace {

// Joins argv[from..] with spaces (names and values may contain spaces).
void joinArgs(char* out, std::size_t cap, int argc, char** argv, int from) {
  std::size_t n = 0;
  out[0] = '\0';
  for (int i = from; i < argc && n + 1 < cap; ++i) {
    n += std::snprintf(out + n, cap - n, "%s%s", i > from ? " " : "", argv[i]);
  }
}

bool parseFloat(const char* s, float& out) {
  char* end = nullptr;
  out = std::strtof(s, &end);
  return end != s && *end == '\0';
}

}  // namespace

int DevConsole::cmdCalib(void* ctx, int argc, char** argv) {
  auto* self = static_cast<DevConsole*>(ctx);
  Command& c = self->cmd_;
  c = Command{};
  const char* sub = argc >= 2 ? argv[1] : "show";
  if (std::strcmp(sub, "show") == 0) {
    c.type = CommandType::kCalibGet;
  } else if (std::strcmp(sub, "zero") == 0) {
    c.type = CommandType::kCalibZero;
  } else if (std::strcmp(sub, "known") == 0 && argc == 3 && parseFloat(argv[2], c.grams) && c.grams > 0.0F) {
    c.type = CommandType::kCalibKnown;
  } else {
    printf("usage: calib show | zero | known <grams>\n");
    return 1;
  }
  return self->execute();
}

int DevConsole::cmdStatus(void* ctx, int, char**) {
  auto* self = static_cast<DevConsole*>(ctx);
  self->cmd_ = Command{};
  self->cmd_.type = CommandType::kStatus;
  return self->execute();
}

int DevConsole::cmdReport(void* ctx, int, char**) {
  auto* self = static_cast<DevConsole*>(ctx);
  self->cmd_ = Command{};
  self->cmd_.type = CommandType::kManualReport;
  return self->execute();
}

int DevConsole::cmdSpool(void* ctx, int argc, char** argv) {
  auto* self = static_cast<DevConsole*>(ctx);
  Command& c = self->cmd_;
  c = Command{};
  const char* sub = argc >= 2 ? argv[1] : "show";
  if (std::strcmp(sub, "show") == 0) {
    c.type = CommandType::kStatus;
    return self->execute();
  }
  if (std::strcmp(sub, "new") == 0 && argc >= 3) {
    c.type = CommandType::kNewSpool;
    c.spool_id = (esp_random() & 0x7FFFFFFFU) | 1U;  // the app re-binds console-made spools
    if (!parseFloat(argv[2], c.nominal_g)) {
      printf("spool new: nominal must be a number\n");
      return 1;
    }
    c.has_nominal = true;
    int name_from = 3;
    if (argc >= 4 && std::strncmp(argv[3], "core=", 5) == 0) {
      if (!parseFloat(argv[3] + 5, c.core_g)) {
        printf("spool new: core=<grams>\n");
        return 1;
      }
      c.has_core = true;
      name_from = 4;
    }
    joinArgs(c.text, sizeof(c.text), argc, argv, name_from);
    printf("waiting for a stable reading (up to 15 s)...\n");
    return self->execute(20000);
  }
  if (std::strcmp(sub, "update") == 0 && argc >= 4) {
    c.type = CommandType::kUpdateSpool;
    if (std::strcmp(argv[2], "name") == 0) {
      joinArgs(c.text, sizeof(c.text), argc, argv, 3);
    } else if (std::strcmp(argv[2], "nominal") == 0 && parseFloat(argv[3], c.nominal_g)) {
      c.has_nominal = true;
    } else if (std::strcmp(argv[2], "core") == 0 && parseFloat(argv[3], c.core_g)) {
      c.has_core = true;  // 0 clears it
    } else {
      printf("usage: spool update nominal|core|name <value>\n");
      return 1;
    }
    return self->execute();
  }
  if (std::strcmp(sub, "archive") == 0) {
    c.type = CommandType::kArchiveSpool;
    return self->execute();
  }
  printf("usage: spool show | new <nominal_g> [core=<g>] [name...] | update nominal|core|name <v> | archive\n");
  return 1;
}

int DevConsole::cmdPrinter(void* ctx, int argc, char** argv) {
  auto* self = static_cast<DevConsole*>(ctx);
  Command& c = self->cmd_;
  c = Command{};
  const char* sub = argc >= 2 ? argv[1] : "status";
  const int arg = argc >= 3 ? std::atoi(argv[2]) : 0;
  if (std::strcmp(sub, "status") == 0) {
    c.type = CommandType::kGetPrinterStatus;
  } else if (std::strcmp(sub, "files") == 0) {
    c.type = CommandType::kListFiles;
  } else if (std::strcmp(sub, "heat_bed") == 0) {
    c.type = CommandType::kHeatBed;
    c.int_arg = arg;
  } else if (std::strcmp(sub, "heat_nozzle") == 0) {
    c.type = CommandType::kHeatNozzle;
    c.int_arg = arg;
  } else if (std::strcmp(sub, "cancel") == 0) {
    c.type = CommandType::kPrinterCancel;
  } else if (std::strcmp(sub, "reprint") == 0) {
    c.type = CommandType::kReprint;
    int last = argc;
    if (argc >= 3 && std::strncmp(argv[argc - 1], "bed=", 4) == 0) {
      c.int_arg2 = std::atoi(argv[argc - 1] + 4);
      last = argc - 1;
    }
    if (last >= 3) joinArgs(c.text, sizeof(c.text), last, argv, 2);
  } else if (std::strcmp(sub, "load") == 0) {
    c.type = CommandType::kLoadFilament;
    c.int_arg = arg;
  } else if (std::strcmp(sub, "unload") == 0) {
    c.type = CommandType::kUnloadFilament;
  } else {
    printf("usage: printer status|files|heat_bed <C>|heat_nozzle <C>|cancel|reprint [file] [bed=<C>]|load [C]|unload\n");
    return 1;
  }
  return self->execute();
}

int DevConsole::cmdCfg(void* ctx, int argc, char** argv) {
  auto* self = static_cast<DevConsole*>(ctx);
  if (argc >= 2 && std::strcmp(argv[1], "keys") == 0) {
    for (std::size_t i = 0; i < domain::configKeyCount(); ++i) {
      printf("  %s%s\n", domain::configKeyName(i), domain::isSecretKey(domain::configKeyName(i)) ? " (secret)" : "");
    }
    return 0;
  }
  if (argc >= 2 && std::strcmp(argv[1], "set") == 0) {
    if (argc < 3) {
      printf("usage: cfg set <key> <value>   (see cfg keys)\n");
      return 1;
    }
    Command& c = self->cmd_;
    c = Command{};
    c.type = CommandType::kSetConfigKey;
    std::snprintf(c.text, sizeof(c.text), "%s", argv[2]);
    joinArgs(c.value, sizeof(c.value), argc, argv, 3);
    return self->execute();
  }
  if (argc >= 2 && std::strcmp(argv[1], "migration") == 0) {
    const platform::MigrationReport& m = self->store_->migration();
    printf("migration this boot: %s\n", m.ran ? "yes" : "no (already done earlier)");
    if (m.ran) {
      printf("  legacy namespace: %s\n  calibration=%d spool=%d mqtt_host=%d files=%d alert_flags=%d\n",
             m.legacy_found ? "found" : "absent", m.calibration, m.spool, m.mqtt_host, m.files, m.alert_flags);
    }
    domain::ActiveSpool spool;
    if (self->store_->loadSpool(spool) == ESP_OK) {
      printf("active spool: id=%" PRIu32 " name=\"%s\" nominal=%.0f g baseline=%.1f g ts=%" PRIu32 "\n",
             spool.info.id, spool.info.name.data(), static_cast<double>(spool.info.nominal_net_g),
             static_cast<double>(spool.baseline_gross_g), spool.baseline_ts);
    }
    return 0;
  }
  if (argc >= 2 && std::strcmp(argv[1], "show") != 0) {
    printf("usage: cfg show | migration | keys | set <key> <value>\n");
    return 1;
  }
  auto c = std::make_unique<domain::DeviceConfig>();
  const esp_err_t err = self->store_->loadConfig(*c);
  printf("config (%s)\n", err == ESP_OK ? "stored" : "defaults");
  printf("  wifi.ssid=\"%s\" pass=%s\n", c->wifi.ssid.data(), mask(!domain::strEmpty(c->wifi.pass)));
  printf("  tz=\"%s\"\n", c->tz.data());
  printf("  telegram.enabled=%d token=%s chat=\"%s\"\n", c->telegram.enabled,
         mask(!domain::strEmpty(c->telegram.token)), c->telegram.chat.data());
  printf("  bambu.enabled=%d host=\"%s\" serial=\"%s\" code=%s\n", c->bambu.enabled, c->bambu.host.data(),
         c->bambu.serial.data(), mask(!domain::strEmpty(c->bambu.code)));
  printf("  alerts warn=%.0f crit=%.0f hyst=%.0f hum_warn=%.0f hum_crit=%.0f\n",
         static_cast<double>(c->alerts.warn_g), static_cast<double>(c->alerts.crit_g),
         static_cast<double>(c->alerts.hyst_g), static_cast<double>(c->alerts.hum_warn_pct),
         static_cast<double>(c->alerts.hum_crit_pct));
  printf("  scale stable_range=%.1f history=%u s core=%.0f..%.0f net_tol=%.1f %%\n",
         static_cast<double>(c->scale.stable_range_g), c->scale.history_period_s,
         static_cast<double>(c->scale.core_min_g), static_cast<double>(c->scale.core_max_g),
         static_cast<double>(c->scale.net_tolerance_pct));
  printf("  printer bed_step=%d C/%d s reprint_bed=%d C load_temp=%d C\n", c->printer.bed_step_c,
         c->printer.bed_step_s, c->printer.reprint_bed_c, c->printer.load_temp_c);
  printf("  bluetti.enabled=%d poll=%u s\n  power capacity=%u Wh warn=%u %% crit=%u %% outage_delay=%u s "
         "pause_print=%u %%\n",
         c->bluetti.enabled, c->bluetti.poll_s, c->power.capacity_wh, c->power.soc_warn, c->power.soc_crit,
         c->power.outage_delay_s, c->power.pause_print_soc);
  printf("  cloud.enabled=%d uri=\"%s\"\n  ble.name=\"%s\"\n", c->cloud.enabled, c->cloud.uri.data(),
         c->ble.name.data());
  return 0;
}

int DevConsole::cmdPower(void* ctx, int argc, char** argv) {
  BluettiClient* b = static_cast<DevConsole*>(ctx)->bluetti_;
  if (b == nullptr) return 1;
  const char* sub = argc > 1 ? argv[1] : "status";
  if (std::strcmp(sub, "on") == 0) {
    b->setEnabled(true);
  } else if (std::strcmp(sub, "off") == 0) {
    b->setEnabled(false);
  } else if (std::strcmp(sub, "read") == 0) {
    b->pollNow();
  } else if (std::strcmp(sub, "forget") == 0) {
    b->forgetStation();
  } else if (std::strcmp(sub, "poll") == 0 && argc > 2) {
    b->setPollSeconds(static_cast<uint32_t>(std::strtoul(argv[2], nullptr, 10)));
  } else if (std::strcmp(sub, "status") != 0) {
    printf("usage: power status|on|off|read|forget|poll <s>\n");
    return 1;
  }
  const BluettiClient::Status s = b->status();
  printf("enabled=%d station=%s polls=%" PRIu32 " failures=%" PRIu32 " last_error=%s\n", s.enabled,
         s.found ? s.name : "-", s.polls, s.failures, s.last_error[0] != '\0' ? s.last_error : "-");
  if (s.has_reading) {
    const auto& r = s.last;
    printf("soc=%u%% in ac=%uW dc=%uW out ac=%uW dc=%uW grid=%u.%uV time=%u.%uh ac_on=%d dc_on=%d "
           "(%" PRIu32 " s ago, poll took %" PRIu32 " ms)\n",
           r.soc, r.ac_in_w, r.dc_in_w, r.ac_out_w, r.dc_out_w, r.grid_v_x10 / 10, r.grid_v_x10 % 10,
           r.time_left_x10h / 10, r.time_left_x10h % 10, r.ac_on, r.dc_on,
           static_cast<uint32_t>((esp_timer_get_time() / 1000 - s.last_ok_ms) / 1000), s.last_duration_ms);
  }
  return 0;
}

int DevConsole::cmdDiag(void* ctx, int, char**) {
  const SensorSnapshot s = static_cast<DevConsole*>(ctx)->sensors_->snapshot();
  printf("uptime %lld s, reset reason %d\n", static_cast<long long>(esp_timer_get_time() / 1000000),
         static_cast<int>(esp_reset_reason()));
  printf("heap free=%" PRIu32 " min=%" PRIu32 "\n", esp_get_free_heap_size(), esp_get_minimum_free_heap_size());
  printf("sensor task stack free=%" PRIu32 " B, hx711 samples=%" PRIu32 " errors=%" PRIu32 "\n",
         s.stack_free_bytes, s.samples, s.read_errors);
  return 0;
}

int DevConsole::cmdReboot(void*, int, char**) {
  ESP_LOGW(kTag, "reboot requested from console");
  esp_restart();
  return 0;
}

}  // namespace fsense::services
