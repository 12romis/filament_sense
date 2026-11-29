#include "domain/report_text.hpp"

#include <cstdarg>
#include <cstdio>

namespace fsense::domain {
namespace {

class Writer {
 public:
  Writer(char* buf, std::size_t cap) : buf_(buf), cap_(cap) {
    if (cap_ > 0) buf_[0] = '\0';
  }

  void add(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
    if (len_ + 1 >= cap_) return;
    va_list args;
    va_start(args, fmt);
    const int n = std::vsnprintf(buf_ + len_, cap_ - len_, fmt, args);
    va_end(args);
    if (n > 0) len_ = (len_ + static_cast<std::size_t>(n) < cap_) ? len_ + static_cast<std::size_t>(n) : cap_ - 1;
  }

  std::size_t len() const { return len_; }

 private:
  char* buf_;
  std::size_t cap_;
  std::size_t len_ = 0;
};

double d(float v) { return static_cast<double>(v); }

// "2 год 14 хв" / "40 хв"
void addDuration(Writer& w, uint32_t minutes) {
  if (minutes >= 60) {
    w.add("%lu год %lu хв", static_cast<unsigned long>(minutes / 60), static_cast<unsigned long>(minutes % 60));
  } else {
    w.add("%lu хв", static_cast<unsigned long>(minutes));
  }
}

void addPrintVsBattery(Writer& w, int32_t print_remaining_min, uint32_t runtime_min) {
  if (print_remaining_min < 0) return;
  w.add("\n🖨️ Друк: лишилось ");
  addDuration(w, static_cast<uint32_t>(print_remaining_min));
  if (runtime_min == 0) return;
  w.add(static_cast<uint32_t>(print_remaining_min) <= runtime_min ? " — заряду вистачить ✅"
                                                                   : " — заряду може не вистачити ⚠️");
}

}  // namespace

std::size_t formatStatus(char* buf, std::size_t cap, const StatusTextInput& in) {
  Writer w(buf, cap);
  if (in.spool_state == SpoolState::kNone) {
    w.add("🧵 Котушку не зареєстровано");
  } else {
    const char* suffix = "";
    switch (in.spool_state) {
      case SpoolState::kRemoved: suffix = " (знята з ваг)"; break;
      case SpoolState::kSuspectNew: suffix = " (схоже, на вагах інша котушка)"; break;
      case SpoolState::kFinished: suffix = " (закінчилась)"; break;
      default: break;
    }
    w.add("🧵 Котушка: %s%s", in.spool_name[0] != '\0' ? in.spool_name : "без назви", suffix);
  }

  if (in.remaining_g.has_value()) {
    const float r = *in.remaining_g;
    const bool approx = in.tolerance_g > 0.0F && r < 100.0F;
    w.add("\n⚖️ Залишок: %s%.0f г", approx ? "≈ " : "", d(r));
    if (in.tolerance_g > 0.0F) w.add(" (±%.0f)", d(in.tolerance_g));
  }
  if (in.gross_g.has_value()) {
    w.add("\n📦 Брутто: %.1f г", d(*in.gross_g));
    if (in.spool_state != SpoolState::kNone) w.add(" (на старті %.1f г)", d(in.baseline_g));
  } else {
    w.add("\n📦 Брутто: n/a");
  }
  if (in.elapsed_s > 0) {
    const uint32_t days = in.elapsed_s / 86400;
    const uint32_t hours = (in.elapsed_s % 86400) / 3600;
    const uint32_t minutes = (in.elapsed_s % 3600) / 60;
    w.add("\n⏱️ На вагах: %lu д %lu год %lu хв", static_cast<unsigned long>(days),
          static_cast<unsigned long>(hours), static_cast<unsigned long>(minutes));
    if (in.since_local != nullptr && in.since_local[0] != '\0') w.add(" (з %s)", in.since_local);
  }
  if (in.env_valid) {
    w.add("\n🌡️ %.1f °C · 💧 %.0f %% · %.0f гПа", d(in.temp_c), d(in.humidity_pct), d(in.pressure_hpa));
  }
  if (in.power.has_value()) {
    const PowerReading& p = *in.power;
    w.add("\n🔋 Станція %u %%", p.soc);
    if (in.power_on_battery) {
      w.add(" · від батареї");
    } else if (p.charging()) {
      w.add(" · ⚡ заряджається %u Вт", static_cast<unsigned>(p.ac_in_w + p.dc_in_w));
    } else {
      w.add(" · ⚡ мережа");
    }
    if (p.outW() > 0) w.add(" · ↗ %u Вт", static_cast<unsigned>(p.outW()));
    if (in.power_on_battery && in.power_runtime_min > 0) {
      w.add(" · ≈ ");
      addDuration(w, in.power_runtime_min);
    }
  }
  return w.len();
}

std::size_t formatPowerEvent(char* buf, std::size_t cap, const PowerEvent& e, int32_t print_remaining_min) {
  Writer w(buf, cap);
  switch (e.type) {
    case PowerEventType::kOutageStarted:
      w.add("⚡❌ Світло зникло. Станція %u %%, навантаження %u Вт", e.soc, static_cast<unsigned>(e.out_w));
      if (e.runtime_min > 0) {
        w.add(" — вистачить ≈ ");
        addDuration(w, e.runtime_min);
      }
      addPrintVsBattery(w, print_remaining_min, e.runtime_min);
      break;
    case PowerEventType::kOutageEnded:
      w.add("⚡✅ Світло є. Відключення тривало ");
      addDuration(w, e.duration_s / 60U);
      w.add(", витрачено %u %%. Станція %u %%", e.soc_used, e.soc);
      break;
    case PowerEventType::kSocWarn:
    case PowerEventType::kSocCrit:
      w.add(e.type == PowerEventType::kSocCrit ? "🪫 Заряд станції %u %%!" : "🔋 Заряд станції %u %% від батареї",
            e.soc);
      if (e.runtime_min > 0) {
        w.add(" Вистачить ≈ ");
        addDuration(w, e.runtime_min);
      }
      addPrintVsBattery(w, print_remaining_min, e.runtime_min);
      break;
    case PowerEventType::kFullyCharged:
      w.add("🔌 Станцію заряджено до 100 %%");
      break;
    case PowerEventType::kLinkLost:
      w.add("⚠️ Немає зв'язку зі станцією ");
      addDuration(w, e.duration_s / 60U);
      break;
    case PowerEventType::kLinkRestored:
      w.add("✅ Зв'язок зі станцією відновлено, заряд %u %%", e.soc);
      break;
  }
  return w.len();
}

std::size_t formatPrintEvent(char* buf, std::size_t cap, const PrintEvent& e, int32_t planned_min) {
  Writer w(buf, cap);
  switch (e.type) {
    case PrintEventType::kStarted:
      w.add("🖨️ Друк розпочався: %s", e.file.data());
      if (planned_min > 0) {
        w.add("\n⏱️ Плановий час: ");
        if (planned_min >= 60) w.add("%ld год ", static_cast<long>(planned_min / 60));
        w.add("%ld хв", static_cast<long>(planned_min % 60));
      }
      break;
    case PrintEventType::kFinished:
      w.add("✅ Друк завершився: %s", e.file.data());
      break;
    case PrintEventType::kStopped:
      w.add("⛔ Друк зупинився: %s\nПричина: %s", e.file.data(), e.reason.data());
      break;
    case PrintEventType::kPaused:
      w.add("⏸️ Друк на паузі: %s\nПричина: %s", e.file.data(), e.reason.data());
      break;
  }
  return w.len();
}

std::size_t formatWeightAlert(char* buf, std::size_t cap, WeightAlert level, float threshold_g) {
  Writer w(buf, cap);
  if (level == WeightAlert::kCrit) {
    w.add("⚠️ Критично мало філаменту (≤ %.0f г).", d(threshold_g));
  } else if (level == WeightAlert::kWarn) {
    w.add("📉 Закінчується філамент (≤ %.0f г).", d(threshold_g));
  }
  return w.len();
}

std::size_t formatHumidityAlert(char* buf, std::size_t cap, HumidityLevel level, float humidity_pct) {
  Writer w(buf, cap);
  const char* what = level == HumidityLevel::kCrit ? "критична, філамент вбирає вологу"
                     : level == HumidityLevel::kWarn ? "висока, варто перевірити силікагель"
                                                     : "знову в нормі";
  w.add("💧 Вологість у боксі %.0f %% — %s", d(humidity_pct), what);
  return w.len();
}

std::size_t formatSpoolFinished(char* buf, std::size_t cap, const char* spool_name) {
  Writer w(buf, cap);
  w.add("🏁 Котушка «%s» закінчилась (спрацював датчик філаменту принтера)",
        spool_name != nullptr && spool_name[0] != '\0' ? spool_name : "без назви");
  return w.len();
}

std::size_t formatSuspectNew(char* buf, std::size_t cap, float gross_g) {
  Writer w(buf, cap);
  w.add("❓ На вагах інша котушка (%.0f г). Зареєструй її в застосунку.", d(gross_g));
  return w.len();
}

std::size_t formatPrintUsage(char* buf, std::size_t cap, const PrintUsage& u) {
  Writer w(buf, cap);
  w.add("🧮 %s: витрачено %.1f г за %lu хв", u.file.data(), d(u.grams),
        static_cast<unsigned long>(u.duration_s / 60));
  return w.len();
}

}  // namespace fsense::domain
