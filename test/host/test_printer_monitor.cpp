#include <gtest/gtest.h>

#include "domain/printer_monitor.hpp"

using namespace fsense::domain;

namespace {

template <std::size_t N>
std::optional<FixedStr<N>> s(const char* v) {
  FixedStr<N> out{};
  assignStr(out, v);
  return out;
}

BambuReport state(const char* gcode_state, const char* subtask = nullptr, const char* gcode_file = nullptr) {
  BambuReport r;
  r.gcode_state = s<24>(gcode_state);
  if (subtask) r.subtask_name = s<96>(subtask);
  if (gcode_file) r.gcode_file = s<96>(gcode_file);
  return r;
}

}  // namespace

TEST(PrinterMonitor, FirstStateIsBaselineNotEvent) {
  PrinterMonitor m;
  EXPECT_FALSE(m.apply(state("RUNNING", "benchy", "benchy.3mf")).print.has_value());
  EXPECT_TRUE(m.isRunning());
  EXPECT_TRUE(m.printActive());
}

TEST(PrinterMonitor, StartFinishEvents) {
  PrinterMonitor m;
  m.apply(state("IDLE"));
  auto u = m.apply(state("RUNNING", "benchy", "benchy.3mf"));
  ASSERT_TRUE(u.print.has_value());
  EXPECT_EQ(u.print->type, PrintEventType::kStarted);
  EXPECT_STREQ(u.print->file.data(), "benchy.3mf");
  EXPECT_FALSE(m.apply(state("RUNNING")).print.has_value());  // same state
  u = m.apply(state("FINISH", "benchy", ""));
  ASSERT_TRUE(u.print.has_value());
  EXPECT_EQ(u.print->type, PrintEventType::kFinished);
  EXPECT_STREQ(u.print->file.data(), "benchy");  // gcode_file empty in FINISH -> subtask
  EXPECT_STREQ(m.lastGcodeFile(), "benchy.3mf");  // reprint name keeps the extension
}

TEST(PrinterMonitor, PauseAndResumeIsNotNewPrint) {
  PrinterMonitor m;
  m.apply(state("IDLE"));
  m.apply(state("RUNNING", "x"));
  auto u = m.apply(state("PAUSE"));
  ASSERT_TRUE(u.print.has_value());
  EXPECT_EQ(u.print->type, PrintEventType::kPaused);
  EXPECT_STREQ(u.print->reason.data(), "state=PAUSE");
  EXPECT_FALSE(m.apply(state("RUNNING")).print.has_value());
}

TEST(PrinterMonitor, FailedCarriesPrintError) {
  PrinterMonitor m;
  m.apply(state("RUNNING", "x"));
  BambuReport r = state("FAILED");
  r.print_error = 50348044;
  auto u = m.apply(r);
  ASSERT_TRUE(u.print.has_value());
  EXPECT_EQ(u.print->type, PrintEventType::kStopped);
  EXPECT_STREQ(u.print->reason.data(), "print_error=50348044");
  EXPECT_EQ(m.telemetry().print_error, 50348044);
  m.apply(state("RUNNING"));
  EXPECT_EQ(m.telemetry().print_error, 0);
}

TEST(PrinterMonitor, TelemetryIsMergedIncrementally) {
  PrinterMonitor m;
  BambuReport r;
  r.nozzle_temp = 220.5F;
  r.bed_temp = 60.0F;
  r.mc_percent = 10;
  m.apply(r);
  BambuReport r2;
  r2.mc_percent = 11;
  m.apply(r2);
  EXPECT_TRUE(m.telemetry().valid);
  EXPECT_FLOAT_EQ(m.telemetry().nozzle_temp, 220.5F);
  EXPECT_EQ(m.telemetry().mc_percent, 11);
  EXPECT_STREQ(m.telemetry().file_name.data(), "unknown");
}

TEST(PrinterMonitor, RunoutWhilePrinting) {
  PrinterMonitor m;
  BambuReport r = state("RUNNING", "x");
  r.hw_switch_state = 1;
  m.apply(r);
  BambuReport r2;
  r2.hw_switch_state = 0;
  EXPECT_TRUE(m.apply(r2).runout);
  EXPECT_EQ(m.telemetry().hw_switch_state, 0);
}

TEST(PrinterMonitor, UnloadWhileIdleIsNotRunout) {
  PrinterMonitor m;
  BambuReport r = state("IDLE");
  r.hw_switch_state = 1;
  m.apply(r);
  BambuReport r2;
  r2.hw_switch_state = 0;
  EXPECT_FALSE(m.apply(r2).runout);
}

TEST(PrinterMonitor, LearnsFilesFromExternalProjectFile) {
  PrinterMonitor m;
  BambuReport r;
  r.command = s<24>("project_file");
  r.result = s<24>("success");
  r.sequence_id = s<24>("20012");
  r.param = s<48>("Metadata/plate_2.gcode");
  r.subtask_name = s<96>("sokil");
  r.url = s<160>("ftp://sokil.3mf");
  const auto u = m.apply(r);
  ASSERT_TRUE(u.learned.has_value());
  EXPECT_STREQ(u.learned->param.data(), "Metadata/plate_2.gcode");
  EXPECT_STREQ(u.learned->url.data(), "ftp://sokil.3mf");
  EXPECT_STREQ(m.lastProjectParam(), "Metadata/plate_2.gcode");
}

TEST(PrinterMonitor, OwnProjectFileEchoKeepsLearnedParam) {
  PrinterMonitor m;
  BambuReport ext;
  ext.command = s<24>("project_file");
  ext.result = s<24>("success");
  ext.sequence_id = s<24>("999");
  ext.param = s<48>("Metadata/plate_3.gcode");
  m.apply(ext);
  BambuReport own = ext;
  own.sequence_id = s<24>("1");
  own.param = s<48>("Metadata/plate_1.gcode");
  m.apply(own);
  EXPECT_STREQ(m.lastProjectParam(), "Metadata/plate_3.gcode");
}

TEST(PrinterMonitor, ReportsPrintAlreadyRunningAtStart) {
  PrinterMonitor m;
  const MonitorUpdate u = m.apply(state("RUNNING", nullptr, "plate.3mf"));
  ASSERT_TRUE(u.active_at_start.has_value());
  EXPECT_STREQ(u.active_at_start->data(), "plate.3mf");
  EXPECT_FALSE(u.print.has_value());
}

TEST(PrinterMonitor, IdleAtStartIsNotActive) {
  PrinterMonitor m;
  EXPECT_FALSE(m.apply(state("IDLE")).active_at_start.has_value());
}
