#include <gtest/gtest.h>

#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "bluetti/ac50p.hpp"
#include "bluetti/crypto.hpp"
#include "bluetti/modbus.hpp"
#include "bluetti/session.hpp"
#include "cJSON.h"

using namespace fsense::bluetti;

namespace {

using Bytes = std::vector<uint8_t>;

Bytes hex(const char* s) {
  Bytes out;
  for (std::size_t i = 0; s[i] != '\0' && s[i + 1] != '\0'; i += 2) {
    out.push_back(static_cast<uint8_t>(std::stoi(std::string(s + i, 2), nullptr, 16)));
  }
  return out;
}

// Session recorded with tools/bluetti/b0.py against a real AC50P (2026-11-29).
class Recorded {
 public:
  Recorded() {
    std::ifstream f(std::string(FS_REPO_DIR) + "/test/host/data/bluetti_ac50p_idle.json");
    std::stringstream ss;
    ss << f.rdbuf();
    root_ = cJSON_Parse(ss.str().c_str());
  }
  ~Recorded() { cJSON_Delete(root_); }
  bool ok() const { return root_ != nullptr; }
  cJSON* log() const { return cJSON_GetObjectItem(root_, "log"); }
  // First log entry of a kind.
  cJSON* first(const char* kind) const {
    cJSON* e = nullptr;
    cJSON_ArrayForEach(e, log()) {
      if (std::strcmp(cJSON_GetObjectItem(e, "kind")->valuestring, kind) == 0) return e;
    }
    return nullptr;
  }
  Bytes field(cJSON* e, const char* name) const { return hex(cJSON_GetObjectItem(e, name)->valuestring); }
  std::vector<uint16_t> registers(int address) const {
    std::vector<uint16_t> out;
    cJSON* arr = cJSON_GetObjectItem(cJSON_GetObjectItem(root_, "registers"), std::to_string(address).c_str());
    cJSON* v = nullptr;
    cJSON_ArrayForEach(v, arr) out.push_back(static_cast<uint16_t>(v->valueint));
    return out;
  }

 private:
  cJSON* root_ = nullptr;
};

}  // namespace

TEST(Modbus, ReadRequestMatchesRecordedCommand) {
  uint8_t req[kReadRequestSize];
  buildReadRequest(100, 10, req);
  EXPECT_EQ(Bytes(req, req + sizeof(req)), hex("01030064000a8412"));
}

TEST(Modbus, RejectsBadCrcAndException) {
  uint16_t w[1];
  const Bytes bad = hex("010302003900ff");
  EXPECT_EQ(parseReadResponse(bad.data(), bad.size(), 1, w), ModbusResult::kBadCrc);
  uint8_t exc[5] = {0x01, 0x83, 0x02, 0, 0};
  const uint16_t crc = modbusCrc(exc, 3);
  exc[3] = static_cast<uint8_t>(crc);
  exc[4] = static_cast<uint8_t>(crc >> 8);
  EXPECT_EQ(parseReadResponse(exc, sizeof(exc), 1, w), ModbusResult::kException);
}

TEST(BluettiCrypto, Md5AndAesRoundTrip) {
  ASSERT_TRUE(crypto::init());
  uint8_t digest[16];
  ASSERT_TRUE(crypto::md5(reinterpret_cast<const uint8_t*>("abc"), 3, digest));
  EXPECT_EQ(Bytes(digest, digest + 16), hex("900150983cd24fb0d6963f7d28e17f72"));
  const uint8_t key[32] = {1, 2, 3};
  const uint8_t iv[16] = {9};
  uint8_t plain[32] = {'h', 'e', 'l', 'l', 'o'};
  uint8_t enc[32];
  uint8_t dec[32];
  ASSERT_TRUE(crypto::aesCbc(true, key, 32, iv, plain, 32, enc));
  ASSERT_TRUE(crypto::aesCbc(false, key, 32, iv, enc, 32, dec));
  EXPECT_EQ(0, std::memcmp(plain, dec, 32));
}

// Replays the real session: the station's notification fragments go in, and every frame we
// produce must be byte-identical to what the reference implementation sent (except the ECDSA
// signature, which is randomised and is verified instead).
TEST(BluettiSession, ReplaysRecordedAc50pSession) {
  Recorded rec;
  ASSERT_TRUE(rec.ok()) << "test/host/data/bluetti_ac50p_idle.json missing";
  ASSERT_TRUE(crypto::init());

  const Bytes my_priv = rec.field(rec.first("my_keypair"), "priv");
  const Bytes my_pub = rec.field(rec.first("my_keypair"), "pub");
  const Bytes challenge_reply = rec.field(rec.first("challenge"), "reply");
  const Bytes unsecure_key = rec.field(rec.first("challenge"), "unsecure_key");
  const Bytes unsecure_iv = rec.field(rec.first("challenge"), "unsecure_iv");
  const Bytes secure_key = rec.field(rec.first("key_accepted"), "secure_key");

  Session s;
  s.reset();
  s.useLocalKey(my_priv.data());

  int writes = 0;
  int responses = 0;
  Bytes pending_plain;  // last command we built, to know the register count of the response
  std::map<int, std::vector<uint16_t>> parsed;

  cJSON* e = nullptr;
  cJSON_ArrayForEach(e, rec.log()) {
    const std::string kind = cJSON_GetObjectItem(e, "kind")->valuestring;
    if (kind == "aes_encrypt" && cJSON_IsNull(cJSON_GetObjectItem(e, "iv"))) {
      // A command after the key exchange: rebuild it with the recorded IV seed.
      const Bytes plain = rec.field(e, "plain");
      const Bytes cipher = rec.field(e, "cipher");
      const Bytes cmd(plain.begin(), plain.begin() + 8);  // plain is zero-padded to the block
      ASSERT_TRUE(s.buildCommand(cmd.data(), cmd.size(), cipher.data() + 2));
      EXPECT_EQ(Bytes(s.tx(), s.tx() + s.txLen()), cipher);
      pending_plain = cmd;
      continue;
    }
    if (kind != "rx") continue;
    const Bytes data = rec.field(e, "data");
    const Session::Event ev = s.onNotify(data.data(), data.size());
    ASSERT_NE(ev, Session::Event::kFailed);
    if (ev == Session::Event::kWrite) {
      ++writes;
      const Bytes tx(s.tx(), s.tx() + s.txLen());
      if (writes == 1) {
        EXPECT_EQ(tx, challenge_reply);
      } else {
        // Our public key exchange: decrypt with the temporary key and check content.
        ASSERT_EQ(tx.size(), 2U + 144U);
        EXPECT_EQ(tx[0], 0x00);
        EXPECT_EQ(tx[1], 0x86);
        uint8_t plain[144];
        ASSERT_TRUE(crypto::aesCbc(false, unsecure_key.data(), 16, unsecure_iv.data(), tx.data() + 2, 144, plain));
        EXPECT_EQ(plain[0], '*');
        EXPECT_EQ(plain[2], 0x05);
        EXPECT_EQ(Bytes(plain + 4, plain + 68), my_pub);
        uint8_t l1_pub[64];
        const Bytes l1 = hex("4F19A16E3E87BDD9BD24D3E5495B88041511943CBC8B969ADE9641D0F56AF337");
        ASSERT_TRUE(crypto::publicFromPrivate(l1.data(), l1_pub));
        uint8_t signed_data[80];
        std::memcpy(signed_data, plain + 4, 64);
        std::memcpy(signed_data + 64, unsecure_iv.data(), 16);
        EXPECT_TRUE(crypto::ecdsaVerify(l1_pub, signed_data, 80, plain + 68));
      }
    } else if (ev == Session::Event::kReady) {
      EXPECT_EQ(Bytes(s.secureKey(), s.secureKey() + 32), secure_key);
    } else if (ev == Session::Event::kMessage) {
      ++responses;
      const uint16_t address = static_cast<uint16_t>((pending_plain[2] << 8) | pending_plain[3]);
      const uint16_t count = static_cast<uint16_t>((pending_plain[4] << 8) | pending_plain[5]);
      std::vector<uint16_t> words(count);
      const ModbusResult r = parseReadResponse(s.message(), s.messageLen(), count, words.data());
      if (r == ModbusResult::kOk) parsed[address] = words;
    }
  }
  EXPECT_EQ(writes, 2);
  EXPECT_EQ(s.phase(), Session::Phase::kReady);
  EXPECT_EQ(responses, 18);
  // Every block the station answered decodes to the values the reference implementation saw.
  ASSERT_FALSE(parsed.empty());
  for (const auto& [address, words] : parsed) EXPECT_EQ(words, rec.registers(address)) << address;
}

TEST(BluettiSession, RejectsForgedStationKey) {
  Recorded rec;
  ASSERT_TRUE(rec.ok());
  ASSERT_TRUE(crypto::init());
  Session s;
  s.reset();
  s.useLocalKey(rec.field(rec.first("my_keypair"), "priv").data());
  int frames = 0;
  cJSON* e = nullptr;
  cJSON_ArrayForEach(e, rec.log()) {
    if (std::strcmp(cJSON_GetObjectItem(e, "kind")->valuestring, "rx") != 0) continue;
    Bytes data = rec.field(e, "data");
    // Corrupt one byte of the first encrypted fragment (the station's signed key).
    if (++frames == 3) data[10] ^= 0x01;
    const Session::Event ev = s.onNotify(data.data(), data.size());
    if (ev == Session::Event::kFailed) {
      SUCCEED();
      return;
    }
  }
  FAIL() << "a corrupted station key was accepted";
}

TEST(Ac50p, ReadingFromRecordedRegisters) {
  Recorded rec;
  ASSERT_TRUE(rec.ok());
  const auto r100 = rec.registers(100);
  const auto r110 = rec.registers(110);
  const auto r140 = rec.registers(140);
  const auto r1310 = rec.registers(1310);
  const auto r2010 = rec.registers(2010);
  EXPECT_TRUE(deviceTypeIs(r110.data(), "AC50P"));
  EXPECT_FALSE(deviceTypeIs(r110.data(), "AC50"));

  Ac50pReading reading;
  reading.setBlock(0, &r100[2]);
  reading.setBlock(1, &r140[0]);
  EXPECT_FALSE(reading.complete());
  reading.setBlock(2, &r1310[4]);
  reading.setBlock(3, &r2010[1]);
  ASSERT_TRUE(reading.complete());
  const auto p = reading.reading();
  EXPECT_EQ(p.soc, 57);
  EXPECT_EQ(p.time_left_x10h, 191);
  EXPECT_EQ(p.ac_out_w, 0);
  EXPECT_EQ(p.grid_v_x10, 17);
  EXPECT_FALSE(p.gridPresent());
  EXPECT_TRUE(p.ac_on);
  EXPECT_TRUE(p.dc_on);
}

TEST(Ac50p, PollPlanFitsOneModbusRead) {
  for (const auto& block : kAc50pPoll) EXPECT_LE(block.count, kMaxReadCount);
}
