#pragma once

// Bambu Lab P1S MQTT payloads (see CLAUDE.md "Bambu MQTT"): report parsing and request builders.
// Builders write NUL-terminated JSON and return its length, or 0 when it does not fit.

#include <cstddef>

#include "domain/printer_monitor.hpp"
#include "domain/recent_files.hpp"

namespace fsense::bambu {

// false when the payload is not JSON or has no "print" object (e.g. "info" messages).
bool parseReport(const char* json, std::size_t len, domain::BambuReport& out);

std::size_t buildGcodeLine(char* buf, std::size_t cap, const char* gcode);
std::size_t buildPushall(char* buf, std::size_t cap);
// {"print":{"command":"pause"}} — the printer keeps the part and resumes from its own screen.
std::size_t buildPausePrint(char* buf, std::size_t cap);

// gcode_file: "name.3mf" or "name_plate_N.gcode" (from RecentFiles). learned_param: plate
// parameter seen from Bambu Studio. url_override: original URL learned with the file.
// ams_mapping is always [-1]: an empty array makes the printer silently ignore the command.
std::size_t buildProjectFile(char* buf, std::size_t cap, const char* gcode_file, const char* learned_param,
                             const char* url_override);

// External spool, no AMS (reverse-engineered, untested on hardware).
std::size_t buildLoadFilament(char* buf, std::size_t cap, int current_nozzle_c, int target_c);
std::size_t buildUnloadFilament(char* buf, std::size_t cap);

// RecentFiles <-> two parallel JSON string arrays (names, urls), as the Arduino firmware stored them.
// max_bytes limits the names array (BLE responses); 0 = only cap applies.
std::size_t encodeFileNames(const domain::RecentFiles& files, char* buf, std::size_t cap, std::size_t max_bytes = 0);
std::size_t encodeFileUrls(const domain::RecentFiles& files, char* buf, std::size_t cap);
void decodeFiles(const char* names_json, const char* urls_json, domain::RecentFiles& out);

}  // namespace fsense::bambu
