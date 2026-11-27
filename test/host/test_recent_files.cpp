#include <gtest/gtest.h>

#include <string>

#include "domain/recent_files.hpp"

using namespace fsense::domain;

TEST(RecentFiles, LearnBuildsPlateEntry) {
  RecentFiles f;
  EXPECT_TRUE(f.learn("sokil.3mf", "Metadata/plate_2.gcode", "ftp://a"));
  ASSERT_EQ(f.size(), 1U);
  EXPECT_STREQ(f.name(0), "sokil_plate_2.gcode");
  EXPECT_STREQ(f.findUrl("sokil_plate_2.gcode"), "ftp://a");
  EXPECT_FALSE(f.learn("sokil", "Metadata/plate_2.gcode", "ftp://b"));  // already first
}

TEST(RecentFiles, MovesExistingToFrontWithoutGrowing) {
  RecentFiles f;
  f.learn("a", "plate_1", "");
  f.learn("b", "plate_1", "");
  f.learn("c", "plate_1", "");
  EXPECT_TRUE(f.learn("a", "plate_1", "u"));
  ASSERT_EQ(f.size(), 3U);
  EXPECT_STREQ(f.name(0), "a_plate_1.gcode");
  EXPECT_STREQ(f.name(1), "c_plate_1.gcode");
  EXPECT_STREQ(f.name(2), "b_plate_1.gcode");
  EXPECT_STREQ(f.url(0), "u");
}

TEST(RecentFiles, KeepsAtMostTen) {
  RecentFiles f;
  for (int i = 0; i < 15; ++i) f.learn(("f" + std::to_string(i)).c_str(), "plate_1", "");
  EXPECT_EQ(f.size(), RecentFiles::kMax);
  EXPECT_STREQ(f.name(0), "f14_plate_1.gcode");
  EXPECT_STREQ(f.name(9), "f5_plate_1.gcode");
}

TEST(RecentFiles, RejectsMissingDataAndDefaultsPlate) {
  RecentFiles f;
  EXPECT_FALSE(f.learn("", "plate_1", ""));
  EXPECT_FALSE(f.learn("x", nullptr, ""));
  EXPECT_TRUE(f.learn("x", "Metadata/unknown", nullptr));
  EXPECT_STREQ(f.name(0), "x_plate_1.gcode");
  EXPECT_EQ(f.findUrl("x_plate_1.gcode"), nullptr);
  EXPECT_EQ(f.findUrl(nullptr), nullptr);
}

TEST(RecentFiles, AppendForLoading) {
  RecentFiles f;
  f.append("a_plate_1.gcode", "u");
  f.append("", "ignored");
  EXPECT_EQ(f.size(), 1U);
  f.clear();
  EXPECT_EQ(f.size(), 0U);
}
