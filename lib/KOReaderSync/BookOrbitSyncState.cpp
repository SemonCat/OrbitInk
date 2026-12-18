#include "BookOrbitSyncState.h"

#include <ArduinoJson.h>

#include <cmath>

namespace BookOrbitSyncState {
namespace {
constexpr int RECORD_VERSION = 1;
constexpr size_t MAX_XPATH = 1024;
constexpr size_t MAX_ID = 64;
}  // namespace

const char* stateName(const State state) {
  switch (state) {
    case State::Local:
      return "local";
    case State::Pending:
      return "pending";
    case State::Verified:
      return "verified";
    case State::Conflict:
      return "conflict";
  }
  return "?";
}

std::string encode(const Record& record) {
  JsonDocument doc;
  doc["v"] = RECORD_VERSION;
  doc["owner"] = record.owner;
  doc["doc"] = record.document;
  doc["state"] = static_cast<uint8_t>(record.state);
  doc["reason"] = static_cast<uint8_t>(record.reason);
  JsonObject local = doc["local"].to<JsonObject>();
  local["has"] = record.local.has;
  local["ts"] = record.local.timestamp;
  local["legacy"] = record.local.legacy;
  local["spine"] = record.local.spine;
  local["page"] = record.local.page;
  local["pages"] = record.local.pages;
  local["xpath"] = record.local.xpath;
  if (!record.remoteXpath.empty()) {
    JsonObject remote = doc["remote"].to<JsonObject>();
    remote["xpath"] = record.remoteXpath;
    remote["pct"] = record.remotePercentage;
    remote["ts"] = record.remoteTimestamp;
  }
  if (record.hasPageStart) doc["pgs"] = record.pageStart;
  if (!record.equivalentXpath.empty()) {
    JsonObject equiv = doc["equiv"].to<JsonObject>();
    equiv["xpath"] = record.equivalentXpath;
    equiv["ts"] = record.equivalentTimestamp;
  }
  std::string out;
  serializeJson(doc, out);
  return out;
}

bool decode(const std::string& json, Record& out) {
  out = Record{};
  JsonDocument doc;
  if (json.size() > 4096 || deserializeJson(doc, json) || doc["v"] != RECORD_VERSION) return false;
  const uint8_t state = doc["state"] | 0xFF;
  const uint8_t reason = doc["reason"] | 0xFF;
  if (state > static_cast<uint8_t>(State::Conflict) || reason > static_cast<uint8_t>(Reason::KeptLocal)) {
    return false;
  }
  out.owner = doc["owner"] | "";
  out.document = doc["doc"] | "";
  if (out.owner.empty() || out.owner.size() > MAX_ID || out.document.size() > MAX_ID) return false;
  out.state = static_cast<State>(state);
  out.reason = static_cast<Reason>(reason);
  JsonObjectConst local = doc["local"];
  out.local.has = local["has"] | false;
  out.local.timestamp = local["ts"] | static_cast<uint64_t>(0);
  out.local.legacy = local["legacy"] | false;
  out.local.spine = local["spine"] | static_cast<uint16_t>(0);
  out.local.page = local["page"] | static_cast<uint16_t>(0);
  out.local.pages = local["pages"] | static_cast<uint16_t>(0);
  out.local.xpath = local["xpath"] | "";
  JsonObjectConst remote = doc["remote"];
  out.remoteXpath = remote["xpath"] | "";
  out.remotePercentage = remote["pct"] | 0.0f;
  out.remoteTimestamp = remote["ts"] | static_cast<uint64_t>(0);
  if (doc["pgs"].is<uint32_t>()) {
    out.hasPageStart = true;
    out.pageStart = doc["pgs"].as<uint32_t>();
  }
  JsonObjectConst equiv = doc["equiv"];
  out.equivalentXpath = equiv["xpath"] | "";
  out.equivalentTimestamp = equiv["ts"] | static_cast<uint64_t>(0);
  return out.local.xpath.size() <= MAX_XPATH && out.remoteXpath.size() <= MAX_XPATH &&
         out.equivalentXpath.size() <= MAX_XPATH && std::isfinite(out.remotePercentage);
}

std::string encodeKept(const PositionDifferencePolicy::Kept& kept) {
  JsonDocument doc;
  doc["v"] = RECORD_VERSION;
  doc["ts"] = kept.remoteTimestamp;
  doc["xpath"] = kept.remoteXpath;
  doc["lts"] = kept.localTimestamp;
  doc["legacy"] = kept.localLegacy;
  doc["dir"] = static_cast<uint8_t>(kept.direction);
  doc["answered"] = kept.answered;
  std::string out;
  serializeJson(doc, out);
  return out;
}

bool decodeKept(const std::string& json, PositionDifferencePolicy::Kept& out) {
  using PositionDifferencePolicy::Direction;
  out = PositionDifferencePolicy::Kept{};
  JsonDocument doc;
  if (json.size() > 4096 || deserializeJson(doc, json) || doc["v"] != RECORD_VERSION) return false;
  const uint8_t direction = doc["dir"] | 0xFF;
  if (direction != static_cast<uint8_t>(Direction::Ahead) && direction != static_cast<uint8_t>(Direction::Behind)) {
    return false;
  }
  out.remoteTimestamp = doc["ts"] | static_cast<uint64_t>(0);
  out.remoteXpath = doc["xpath"] | "";
  out.localTimestamp = doc["lts"] | static_cast<uint64_t>(0);
  out.localLegacy = doc["legacy"] | false;
  out.direction = static_cast<Direction>(direction);
  out.answered = doc["answered"] | false;
  return out.remoteTimestamp != 0 && !out.remoteXpath.empty() && out.remoteXpath.size() <= MAX_XPATH;
}

}  // namespace BookOrbitSyncState
