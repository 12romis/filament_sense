#include "bluetti/ac50p.hpp"

#include <cstring>

namespace fsense::bluetti {

void Ac50pReading::setBlock(std::size_t block, const uint16_t* w) {
  switch (block) {
    case 0:
      r_.soc = static_cast<uint8_t>(w[0] > 100 ? 100 : w[0]);
      r_.time_left_x10h = w[2];
      break;
    case 1:
      r_.dc_out_w = w[0];
      r_.ac_out_w = w[2];
      r_.dc_in_w = w[4];
      r_.ac_in_w = w[6];
      break;
    case 2:
      r_.grid_v_x10 = w[0];
      break;
    case 3:
      r_.ac_on = w[0] != 0;
      r_.dc_on = w[1] != 0;
      break;
    default:
      return;
  }
  seen_ |= 1U << block;
}

bool deviceTypeIs(const uint16_t words[6], const char* expected) {
  char name[13] = {};
  for (int i = 0; i < 6; ++i) {
    name[2 * i] = static_cast<char>(words[i] >> 8);
    name[2 * i + 1] = static_cast<char>(words[i] & 0xFF);
  }
  // Swapped string: "CA05P" -> "AC50P"; swap back and stop at the first NUL.
  for (int i = 0; i < 12; i += 2) {
    const char t = name[i];
    name[i] = name[i + 1];
    name[i + 1] = t;
  }
  return std::strncmp(name, expected, std::strlen(expected)) == 0 && name[std::strlen(expected)] == '\0';
}

}  // namespace fsense::bluetti
