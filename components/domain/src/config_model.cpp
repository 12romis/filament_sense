#include "domain/config_model.hpp"

#include <cmath>

namespace fsense::domain {
namespace {

bool inRange(float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; }
bool inRange(int v, int lo, int hi) { return v >= lo && v <= hi; }

bool sameWifi(const WifiSection& a, const WifiSection& b) {
  return strEqual(a.ssid, b.ssid) && strEqual(a.pass, b.pass);
}
bool sameTelegram(const TelegramSection& a, const TelegramSection& b) {
  return a.enabled == b.enabled && strEqual(a.token, b.token) && strEqual(a.chat, b.chat);
}
bool sameBambu(const BambuSection& a, const BambuSection& b) {
  return a.enabled == b.enabled && strEqual(a.host, b.host) && strEqual(a.serial, b.serial) &&
         strEqual(a.code, b.code);
}
bool sameCloud(const CloudSection& a, const CloudSection& b) {
  return a.enabled == b.enabled && strEqual(a.uri, b.uri) && strEqual(a.user, b.user) &&
         strEqual(a.pass, b.pass);
}
bool sameAlerts(const AlertsSection& a, const AlertsSection& b) {
  return a.warn_g == b.warn_g && a.crit_g == b.crit_g && a.hyst_g == b.hyst_g &&
         a.hum_warn_pct == b.hum_warn_pct && a.hum_crit_pct == b.hum_crit_pct;
}
bool sameScale(const ScaleSection& a, const ScaleSection& b) {
  return a.stable_range_g == b.stable_range_g && a.history_period_s == b.history_period_s &&
         a.core_min_g == b.core_min_g && a.core_max_g == b.core_max_g &&
         a.net_tolerance_pct == b.net_tolerance_pct;
}
bool sameBluetti(const BluettiSection& a, const BluettiSection& b) {
  return a.enabled == b.enabled && a.poll_s == b.poll_s;
}

bool samePower(const PowerSection& a, const PowerSection& b) {
  return a.capacity_wh == b.capacity_wh && a.soc_warn == b.soc_warn && a.soc_crit == b.soc_crit &&
         a.outage_delay_s == b.outage_delay_s && a.pause_print_soc == b.pause_print_soc;
}

bool samePrinter(const PrinterSection& a, const PrinterSection& b) {
  return a.bed_step_c == b.bed_step_c && a.bed_step_s == b.bed_step_s &&
         a.reprint_bed_c == b.reprint_bed_c && a.load_temp_c == b.load_temp_c;
}

}  // namespace

DeviceConfig defaultConfig() {
  DeviceConfig c;
  assignStr(c.tz, "EET-2EEST,M3.5.0/3,M10.5.0/4");
  assignStr(c.ble.name, "FilamentSense");
  return c;
}

const char* validate(const DeviceConfig& c) {
  const AlertsSection& a = c.alerts;
  if (!inRange(a.warn_g, 0.0F, 5000.0F)) return "alerts.warn_g must be 0..5000";
  if (!inRange(a.crit_g, 0.0F, 5000.0F)) return "alerts.crit_g must be 0..5000";
  if (a.crit_g >= a.warn_g) return "alerts.crit_g must be < alerts.warn_g";
  if (!inRange(a.hyst_g, 0.0F, 500.0F)) return "alerts.hyst_g must be 0..500";
  if (!inRange(a.hum_warn_pct, 0.0F, 100.0F)) return "alerts.hum_warn_pct must be 0..100";
  if (!inRange(a.hum_crit_pct, 0.0F, 100.0F)) return "alerts.hum_crit_pct must be 0..100";
  if (a.hum_crit_pct <= a.hum_warn_pct) return "alerts.hum_crit_pct must be > alerts.hum_warn_pct";

  const ScaleSection& s = c.scale;
  if (!inRange(s.stable_range_g, 0.5F, 20.0F)) return "scale.stable_range_g must be 0.5..20";
  if (!inRange(static_cast<int>(s.history_period_s), 60, 3600)) return "scale.history_period_s must be 60..3600";
  if (!inRange(s.core_min_g, 0.0F, 2000.0F)) return "scale.core_min_g must be 0..2000";
  if (!inRange(s.core_max_g, 0.0F, 2000.0F)) return "scale.core_max_g must be 0..2000";
  if (s.core_min_g >= s.core_max_g) return "scale.core_min_g must be < scale.core_max_g";
  if (!inRange(s.net_tolerance_pct, 0.0F, 20.0F)) return "scale.net_tolerance_pct must be 0..20";

  const PrinterSection& p = c.printer;
  if (!inRange(p.bed_step_c, 1, 30)) return "printer.bed_step_c must be 1..30";
  if (!inRange(p.bed_step_s, 5, 120)) return "printer.bed_step_s must be 5..120";
  if (!inRange(p.reprint_bed_c, 0, 110)) return "printer.reprint_bed_c must be 0..110";
  if (!inRange(p.load_temp_c, 150, 300)) return "printer.load_temp_c must be 150..300";

  if (!inRange(static_cast<int>(c.bluetti.poll_s), 20, 3600)) return "bluetti.poll_s must be 20..3600";
  const PowerSection& w = c.power;
  if (!inRange(static_cast<int>(w.capacity_wh), 100, 10000)) return "power.capacity_wh must be 100..10000";
  if (!inRange(static_cast<int>(w.soc_warn), 5, 90)) return "power.soc_warn must be 5..90";
  if (!inRange(static_cast<int>(w.soc_crit), 1, 89) || w.soc_crit >= w.soc_warn) {
    return "power.soc_crit must be 1..89 and below power.soc_warn";
  }
  if (!inRange(static_cast<int>(w.outage_delay_s), 10, 600)) return "power.outage_delay_s must be 10..600";
  if (w.pause_print_soc > 50) return "power.pause_print_soc must be 0..50";

  if (strEmpty(c.tz)) return "tz must not be empty";
  if (strEmpty(c.ble.name)) return "ble.name must not be empty";
  if (c.telegram.enabled && (strEmpty(c.telegram.token) || strEmpty(c.telegram.chat))) {
    return "telegram.token and telegram.chat are required when enabled";
  }
  if (c.bambu.enabled &&
      (strEmpty(c.bambu.host) || strEmpty(c.bambu.serial) || strEmpty(c.bambu.code))) {
    return "bambu.host, bambu.serial and bambu.code are required when enabled";
  }
  if (c.cloud.enabled && strEmpty(c.cloud.uri)) return "cloud.uri is required when enabled";
  return nullptr;
}

bool isComplete(const DeviceConfig& c) { return !strEmpty(c.wifi.ssid); }

uint32_t changedSubsystems(const DeviceConfig& before, const DeviceConfig& after) {
  uint32_t mask = 0;
  if (!sameWifi(before.wifi, after.wifi)) mask |= kSubWifi;
  if (!strEqual(before.tz, after.tz)) mask |= kSubTime;
  if (!sameTelegram(before.telegram, after.telegram)) mask |= kSubTelegram;
  if (!sameBambu(before.bambu, after.bambu)) mask |= kSubBambu;
  if (!sameCloud(before.cloud, after.cloud)) mask |= kSubCloud;
  if (!strEqual(before.ble.name, after.ble.name)) mask |= kSubBle;
  if (!sameAlerts(before.alerts, after.alerts)) mask |= kSubAlerts;
  if (!sameScale(before.scale, after.scale)) mask |= kSubScale;
  if (!samePrinter(before.printer, after.printer)) mask |= kSubPrinter;
  if (!sameBluetti(before.bluetti, after.bluetti)) mask |= kSubBluetti;
  if (!samePower(before.power, after.power)) mask |= kSubPower;
  return mask;
}

}  // namespace fsense::domain
