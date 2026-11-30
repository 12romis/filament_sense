#include <gtest/gtest.h>

#include "domain/spool_ledger.hpp"

using namespace fsense::domain;

namespace {

SpoolInfo info(uint32_t id, float nominal, std::optional<float> core = std::nullopt) {
  SpoolInfo i;
  i.id = id;
  assignStr(i.name, "eSun PLA+ black");
  i.nominal_net_g = nominal;
  i.core_g = core;
  return i;
}

}  // namespace

TEST(SpoolLedger, RegisterReportsPlausibility) {
  SpoolLedger l;
  const Registration r = l.registerNew(info(7, 1000.0F), 1243.0F, 1795000000);
  EXPECT_EQ(l.state(), SpoolState::kActive);
  EXPECT_FLOAT_EQ(r.implied_core_g, 243.0F);
  EXPECT_FLOAT_EQ(r.net_start_g, 1000.0F);
  EXPECT_TRUE(r.plausible);
  EXPECT_FLOAT_EQ(*l.remainingGrams(), 1000.0F);
  EXPECT_FLOAT_EQ(l.remainingToleranceGrams(), 30.0F);
}

TEST(SpoolLedger, WrongNominalIsImplausible) {
  SpoolLedger l;
  EXPECT_FALSE(l.registerNew(info(7, 1000.0F), 1000.0F, 0).plausible);  // 750 g spool entered as 1 kg
}

TEST(SpoolLedger, KnownCoreGivesAbsoluteRemaining) {
  SpoolLedger l;
  const Registration r = l.registerNew(info(7, 1000.0F, 250.0F), 1265.0F, 0);
  EXPECT_FLOAT_EQ(r.net_start_g, 1015.0F);
  EXPECT_TRUE(r.plausible);
  EXPECT_FLOAT_EQ(l.remainingToleranceGrams(), 0.0F);
}

TEST(SpoolLedger, TracksConsumption) {
  SpoolLedger l;
  l.registerNew(info(7, 1000.0F), 1243.0F, 0);
  EXPECT_EQ(l.onStableWeight(1200.0F, true), LedgerEvent::kNone);
  EXPECT_EQ(l.onStableWeight(1143.0F, true), LedgerEvent::kNone);
  EXPECT_FLOAT_EQ(*l.consumedGrams(), 100.0F);
  EXPECT_FLOAT_EQ(*l.remainingGrams(), 900.0F);
}

TEST(SpoolLedger, RemovedAndReturned) {
  SpoolLedger l;
  l.registerNew(info(7, 1000.0F), 1243.0F, 0);
  EXPECT_EQ(l.onStableWeight(3.0F, false), LedgerEvent::kRemoved);
  EXPECT_EQ(l.state(), SpoolState::kRemoved);
  EXPECT_FLOAT_EQ(*l.remainingGrams(), 1000.0F);  // last known value kept
  EXPECT_EQ(l.onStableWeight(2.0F, false), LedgerEvent::kNone);
  EXPECT_EQ(l.onStableWeight(1250.0F, false), LedgerEvent::kReturned);
  EXPECT_EQ(l.state(), SpoolState::kActive);
}

TEST(SpoolLedger, DifferentSpoolAfterRemovalIsSuspect) {
  SpoolLedger l;
  l.registerNew(info(7, 1000.0F), 1243.0F, 0);
  l.onStableWeight(3.0F, false);
  EXPECT_EQ(l.onStableWeight(800.0F, false), LedgerEvent::kSuspectNew);
  EXPECT_EQ(l.state(), SpoolState::kSuspectNew);
  // Puts the original back: resolves itself.
  EXPECT_EQ(l.onStableWeight(1240.0F, false), LedgerEvent::kReturned);
}

TEST(SpoolLedger, QuickSwapWithoutEmptyPlatformIsSuspect) {
  SpoolLedger l;
  l.registerNew(info(7, 1000.0F), 800.0F, 0);
  EXPECT_EQ(l.onStableWeight(1250.0F, false), LedgerEvent::kSuspectNew);  // jump up
  SpoolLedger l2;
  l2.registerNew(info(8, 1000.0F), 1250.0F, 0);
  EXPECT_EQ(l2.onStableWeight(900.0F, false), LedgerEvent::kSuspectNew);  // big drop, not printing
}

TEST(SpoolLedger, BigDropWhilePrintingIsConsumption) {
  SpoolLedger l;
  l.registerNew(info(7, 1000.0F), 1250.0F, 0);
  EXPECT_EQ(l.onStableWeight(1050.0F, true), LedgerEvent::kNone);
}

TEST(SpoolLedger, SuspectThenEmptyGoesRemoved) {
  SpoolLedger l;
  l.registerNew(info(7, 1000.0F), 800.0F, 0);
  l.onStableWeight(1250.0F, false);
  EXPECT_EQ(l.onStableWeight(10.0F, false), LedgerEvent::kRemoved);
  EXPECT_EQ(l.onStableWeight(820.0F, false), LedgerEvent::kReturned);
}

TEST(SpoolLedger, RunoutFinishesActiveSpoolOnly) {
  SpoolLedger l;
  EXPECT_EQ(l.onRunout(), LedgerEvent::kNone);
  l.registerNew(info(7, 1000.0F), 1243.0F, 0);
  EXPECT_EQ(l.onRunout(), LedgerEvent::kFinished);
  EXPECT_EQ(l.state(), SpoolState::kFinished);
  EXPECT_EQ(l.onStableWeight(250.0F, false), LedgerEvent::kNone);
  EXPECT_EQ(l.onRunout(), LedgerEvent::kNone);
}

TEST(SpoolLedger, ActivateRestoresSpool) {
  SpoolLedger l;
  ActiveSpool s{info(9, 1000.0F), 1243.0F, 1795000000};
  l.activate(s, 1043.0F);
  EXPECT_EQ(l.state(), SpoolState::kActive);
  EXPECT_FLOAT_EQ(*l.remainingGrams(), 800.0F);
  l.activate(s, 5.0F);
  EXPECT_EQ(l.state(), SpoolState::kRemoved);
  l.activate(s, std::nullopt);
  EXPECT_EQ(l.state(), SpoolState::kActive);
  EXPECT_FLOAT_EQ(*l.remainingGrams(), 1000.0F);
}

TEST(SpoolLedger, UpdateAndArchiveCheckId) {
  SpoolLedger l;
  EXPECT_FALSE(l.update(1, nullptr, 750.0F, std::nullopt));
  l.registerNew(info(7, 1000.0F), 1243.0F, 0);
  EXPECT_FALSE(l.update(8, nullptr, 750.0F, std::nullopt));
  EXPECT_TRUE(l.update(7, "Renamed", std::nullopt, 243.0F));
  EXPECT_STREQ(l.spool().info.name.data(), "Renamed");
  EXPECT_FLOAT_EQ(*l.remainingGrams(), 1000.0F);  // 1243 - 243
  EXPECT_TRUE(l.update(7, nullptr, 1000.0F, 0.0F));  // clear core
  EXPECT_FALSE(l.spool().info.core_g.has_value());
  EXPECT_FALSE(l.update(7, "a name that is way too long for thirty-two bytes", std::nullopt, std::nullopt));
  EXPECT_FALSE(l.archive(8));
  EXPECT_TRUE(l.archive(7));
  EXPECT_EQ(l.state(), SpoolState::kNone);
  EXPECT_FALSE(l.remainingGrams().has_value());
  EXPECT_FALSE(l.consumedGrams().has_value());
  EXPECT_FALSE(l.plausible());
  EXPECT_FLOAT_EQ(l.remainingToleranceGrams(), 0.0F);
}

TEST(SpoolLedger, FirstWeightAfterRebootIsAccepted) {
  SpoolLedger l;
  ActiveSpool s{info(9, 1000.0F), 1243.0F, 1795000000};
  l.activate(s, std::nullopt);
  EXPECT_FALSE(l.weightKnown());  // history must not record the start value
  // 450 g used before the reboot: a big drop without printing, but not a swap.
  EXPECT_EQ(l.onStableWeight(793.0F, false), LedgerEvent::kNone);
  EXPECT_EQ(l.state(), SpoolState::kActive);
  EXPECT_FLOAT_EQ(*l.remainingGrams(), 550.0F);
  EXPECT_TRUE(l.weightKnown());
  // From now on jumps are checked again.
  EXPECT_EQ(l.onStableWeight(1243.0F, false), LedgerEvent::kSuspectNew);
}

TEST(SpoolLedger, FirstWeightAfterRebootEmptyPlatform) {
  SpoolLedger l;
  l.activate(ActiveSpool{info(9, 1000.0F), 1243.0F, 0}, std::nullopt);
  EXPECT_EQ(l.onStableWeight(4.0F, false), LedgerEvent::kRemoved);
}
