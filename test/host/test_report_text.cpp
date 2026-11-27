#include <gtest/gtest.h>

#include <string>

#include "domain/report_text.hpp"

using namespace fsense::domain;

TEST(ReportText, StatusWithSpoolAndEnv) {
  StatusTextInput in;
  in.spool_state = SpoolState::kActive;
  in.spool_name = "eSun PLA+";
  in.remaining_g = 812.4F;
  in.tolerance_g = 30.0F;
  in.gross_g = 1055.5F;
  in.baseline_g = 1243.1F;
  in.since_local = "2026-11-20 14:03";
  in.elapsed_s = 3 * 86400 + 4 * 3600 + 12 * 60;
  in.env_valid = true;
  in.temp_c = 23.4F;
  in.humidity_pct = 38.2F;
  in.pressure_hpa = 1012.3F;
  char buf[512];
  formatStatus(buf, sizeof(buf), in);
  const std::string s = buf;
  EXPECT_NE(s.find("Котушка: eSun PLA+"), std::string::npos);
  EXPECT_NE(s.find("Залишок: 812 г (±30)"), std::string::npos);
  EXPECT_NE(s.find("Брутто: 1055.5 г (на старті 1243.1 г)"), std::string::npos);
  EXPECT_NE(s.find("3 д 4 год 12 хв (з 2026-11-20 14:03)"), std::string::npos);
  EXPECT_NE(s.find("23.4 °C · 💧 38 % · 1012 гПа"), std::string::npos);
}

TEST(ReportText, NearEmptyIsApproximate) {
  StatusTextInput in;
  in.spool_state = SpoolState::kActive;
  in.remaining_g = 60.0F;
  in.tolerance_g = 30.0F;
  char buf[256];
  formatStatus(buf, sizeof(buf), in);
  EXPECT_NE(std::string(buf).find("≈ 60 г"), std::string::npos);
}

TEST(ReportText, NoSpoolAndStates) {
  StatusTextInput in;
  char buf[256];
  formatStatus(buf, sizeof(buf), in);
  EXPECT_NE(std::string(buf).find("не зареєстровано"), std::string::npos);
  EXPECT_NE(std::string(buf).find("n/a"), std::string::npos);
  in.spool_state = SpoolState::kRemoved;
  formatStatus(buf, sizeof(buf), in);
  EXPECT_NE(std::string(buf).find("знята"), std::string::npos);
}

TEST(ReportText, TruncatesSafely) {
  StatusTextInput in;
  in.spool_state = SpoolState::kActive;
  in.spool_name = "a very long spool name that will not fit";
  char buf[16];
  const std::size_t n = formatStatus(buf, sizeof(buf), in);
  EXPECT_LT(n, sizeof(buf));
  EXPECT_EQ(buf[n], '\0');
}

TEST(ReportText, PrintEvents) {
  PrintEvent e;
  assignStr(e.file, "benchy.3mf");
  char buf[256];
  formatPrintEvent(buf, sizeof(buf), e, 125);
  EXPECT_NE(std::string(buf).find("Плановий час: 2 год 5 хв"), std::string::npos);
  e.type = PrintEventType::kStopped;
  assignStr(e.reason, "state=FAILED");
  formatPrintEvent(buf, sizeof(buf), e, 0);
  EXPECT_NE(std::string(buf).find("Причина: state=FAILED"), std::string::npos);
  e.type = PrintEventType::kFinished;
  formatPrintEvent(buf, sizeof(buf), e, 0);
  EXPECT_NE(std::string(buf).find("завершився"), std::string::npos);
  e.type = PrintEventType::kPaused;
  formatPrintEvent(buf, sizeof(buf), e, 0);
  EXPECT_NE(std::string(buf).find("паузі"), std::string::npos);
}

TEST(ReportText, Alerts) {
  char buf[256];
  formatWeightAlert(buf, sizeof(buf), WeightAlert::kWarn, 300.0F);
  EXPECT_NE(std::string(buf).find("≤ 300 г"), std::string::npos);
  formatWeightAlert(buf, sizeof(buf), WeightAlert::kCrit, 100.0F);
  EXPECT_NE(std::string(buf).find("Критично"), std::string::npos);
  formatHumidityAlert(buf, sizeof(buf), HumidityLevel::kCrit, 55.0F);
  EXPECT_NE(std::string(buf).find("55 %"), std::string::npos);
  formatHumidityAlert(buf, sizeof(buf), HumidityLevel::kOk, 35.0F);
  EXPECT_NE(std::string(buf).find("норм"), std::string::npos);
  formatSpoolFinished(buf, sizeof(buf), "PETG");
  EXPECT_NE(std::string(buf).find("«PETG»"), std::string::npos);
  formatSuspectNew(buf, sizeof(buf), 812.0F);
  EXPECT_NE(std::string(buf).find("812 г"), std::string::npos);
  PrintUsage u;
  assignStr(u.file, "benchy");
  u.grams = 15.2F;
  u.duration_s = 3600;
  formatPrintUsage(buf, sizeof(buf), u);
  EXPECT_NE(std::string(buf).find("15.2 г за 60 хв"), std::string::npos);
}
