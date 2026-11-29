#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <string>

#include "bambu_codec/bambu_codec.hpp"
#include "cJSON.h"

using namespace fsense;

namespace {

std::string field(const std::string& json, const char* path_a, const char* path_b = nullptr) {
  cJSON* root = cJSON_Parse(json.c_str());
  cJSON* node = cJSON_GetObjectItem(root, path_a);
  if (path_b) node = cJSON_GetObjectItem(node, path_b);
  char* printed = cJSON_PrintUnformatted(node);
  std::string out = printed ? printed : "";
  cJSON_free(printed);
  cJSON_Delete(root);
  return out;
}

}  // namespace

TEST(BambuCodec, ParsesRecordedPushStatus) {
  std::ifstream in(FS_REPO_DIR "/bambu_mqcc_example.json");
  ASSERT_TRUE(in.good());
  std::stringstream ss;
  ss << in.rdbuf();
  cJSON* list = cJSON_Parse(ss.str().c_str());
  ASSERT_TRUE(cJSON_IsArray(list));
  char* first = cJSON_PrintUnformatted(cJSON_GetArrayItem(list, 0));
  domain::BambuReport r;
  ASSERT_TRUE(bambu::parseReport(first, std::strlen(first), r));
  EXPECT_STREQ(r.gcode_state->data(), "RUNNING");
  EXPECT_STREQ(r.gcode_file->data(), "0.12mm layer, 2 walls, 15% infill.3mf");
  EXPECT_EQ(*r.mc_percent, 67);
  EXPECT_EQ(*r.hw_switch_state, 1);
  EXPECT_TRUE(r.nozzle_temp.has_value());
  EXPECT_STREQ(r.command->data(), "push_status");
  cJSON_free(first);

  char* info = cJSON_PrintUnformatted(cJSON_GetArrayItem(list, 2));
  EXPECT_FALSE(bambu::parseReport(info, std::strlen(info), r));  // "info" message
  cJSON_free(info);
  cJSON_Delete(list);
}

TEST(BambuCodec, AcceptsNumbersAsStrings) {
  const char* json = R"({"print":{"nozzle_temper":"254.9","mc_percent":"12"}})";
  domain::BambuReport r;
  ASSERT_TRUE(bambu::parseReport(json, std::strlen(json), r));
  EXPECT_FLOAT_EQ(*r.nozzle_temp, 254.9F);
  EXPECT_EQ(*r.mc_percent, 12);
  EXPECT_FALSE(r.gcode_state.has_value());
}

TEST(BambuCodec, RejectsGarbage) {
  domain::BambuReport r;
  EXPECT_FALSE(bambu::parseReport("not json", 8, r));
}

TEST(BambuCodec, ProjectFileFromPlateGcode) {
  char buf[512];
  ASSERT_GT(bambu::buildProjectFile(buf, sizeof(buf), "W62245_sokil_plate_2.gcode", "Metadata/plate_5.gcode", nullptr), 0U);
  const std::string j = buf;
  EXPECT_EQ(field(j, "print", "command"), "\"project_file\"");
  EXPECT_EQ(field(j, "print", "sequence_id"), "\"1\"");
  EXPECT_EQ(field(j, "print", "param"), "\"Metadata/plate_2.gcode\"");
  EXPECT_EQ(field(j, "print", "subtask_name"), "\"W62245_sokil.3mf\"");
  EXPECT_EQ(field(j, "print", "plate_idx"), "1");
  EXPECT_EQ(field(j, "print", "url"), "\"file:///sdcard/cache/W62245_sokil.3mf\"");
  EXPECT_EQ(field(j, "print", "ams_mapping"), "[-1]");  // never [] - printer ignores it
  EXPECT_EQ(field(j, "print", "use_ams"), "false");
  EXPECT_EQ(field(j, "print", "bed_leveling"), "true");
}

TEST(BambuCodec, ProjectFileFrom3mfUsesLearnedParamAndUrl) {
  char buf[512];
  bambu::buildProjectFile(buf, sizeof(buf), "benchy.3mf", "Metadata/plate_3.gcode", "ftp://x/benchy.3mf");
  const std::string j = buf;
  EXPECT_EQ(field(j, "print", "param"), "\"Metadata/plate_3.gcode\"");
  EXPECT_EQ(field(j, "print", "plate_idx"), "2");
  EXPECT_EQ(field(j, "print", "url"), "\"ftp://x/benchy.3mf\"");
  bambu::buildProjectFile(buf, sizeof(buf), "benchy.3mf", "", nullptr);
  EXPECT_EQ(field(buf, "print", "param"), "\"Metadata/plate_1.gcode\"");
  EXPECT_EQ(bambu::buildProjectFile(buf, sizeof(buf), "", nullptr, nullptr), 0U);
}

TEST(BambuCodec, SimpleCommands) {
  char buf[256];
  bambu::buildGcodeLine(buf, sizeof(buf), "M104 S220\n");
  EXPECT_EQ(field(buf, "print", "param"), "\"M104 S220\\n\"");
  EXPECT_EQ(field(buf, "print", "command"), "\"gcode_line\"");
  bambu::buildPushall(buf, sizeof(buf));
  EXPECT_EQ(field(buf, "pushing", "command"), "\"pushall\"");
  bambu::buildPausePrint(buf, sizeof(buf));
  EXPECT_EQ(field(buf, "print", "command"), "\"pause\"");
  bambu::buildLoadFilament(buf, sizeof(buf), 230, 220);
  EXPECT_EQ(field(buf, "print", "target"), "254");
  EXPECT_EQ(field(buf, "print", "ams_id"), "255");
  EXPECT_EQ(field(buf, "print", "curr_temp"), "230");
  EXPECT_EQ(field(buf, "print", "tar_temp"), "220");
  bambu::buildUnloadFilament(buf, sizeof(buf));
  EXPECT_EQ(field(buf, "print", "target"), "255");
  EXPECT_EQ(field(buf, "print", "slot_id"), "255");
  EXPECT_EQ(bambu::buildPushall(buf, 10), 0U);  // does not fit
}

TEST(BambuCodec, FilesRoundTripAndLimit) {
  domain::RecentFiles f;
  f.learn("a", "plate_1", "ua");
  f.learn("b", "plate_2", "");
  char names[512];
  char urls[512];
  ASSERT_GT(bambu::encodeFileNames(f, names, sizeof(names)), 0U);
  ASSERT_GT(bambu::encodeFileUrls(f, urls, sizeof(urls)), 0U);
  EXPECT_STREQ(names, R"(["b_plate_2.gcode","a_plate_1.gcode"])");
  domain::RecentFiles g;
  bambu::decodeFiles(names, urls, g);
  ASSERT_EQ(g.size(), 2U);
  EXPECT_STREQ(g.findUrl("a_plate_1.gcode"), "ua");
  // Limit drops the oldest entries.
  EXPECT_GT(bambu::encodeFileNames(f, names, sizeof(names), 22), 0U);
  EXPECT_STREQ(names, R"(["b_plate_2.gcode"])");
  bambu::decodeFiles("garbage", nullptr, g);
  EXPECT_EQ(g.size(), 0U);
}
