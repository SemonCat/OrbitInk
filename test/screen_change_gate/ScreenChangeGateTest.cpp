// Port of CrossPoint 2.1.0 #4533 for OrbitInk: a sync-carrying screen change waits (bounded) for the
// page turner's radio instead of dropping the sync, and the outgoing screen does not run meanwhile.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>

#include "activities/ScreenChangeGate.h"

using screenchange::decide;
using screenchange::Inputs;
using screenchange::Step;

TEST(ScreenChangeGate, OnlyASyncCarryingChangeWithTheRadioBusyWaits) {
  Inputs in;
  EXPECT_EQ(decide(in), Step::Proceed);  // nothing to wait for
  in.carriesSync = true;
  EXPECT_EQ(decide(in), Step::Proceed);  // radio already down
  in.radioBusy = true;
  EXPECT_EQ(decide(in), Step::Wait);
  in.carriesSync = false;
  EXPECT_EQ(decide(in), Step::Proceed);  // ordinary navigation is never delayed
}

TEST(ScreenChangeGate, SleepIsNeverHeldAndTheWaitIsBounded) {
  Inputs in;
  in.carriesSync = true;
  in.radioBusy = true;
  in.forSleep = true;
  EXPECT_EQ(decide(in), Step::Proceed);
  in.forSleep = false;
  in.waiting = true;
  in.waitedMs = screenchange::kRadioStopWaitMs - 1;
  EXPECT_EQ(decide(in), Step::Wait);
  in.waitedMs = screenchange::kRadioStopWaitMs;
  EXPECT_EQ(decide(in), Step::Proceed);  // then the sync's own prepareForWifi() decides, as before
}

namespace {
std::string source(const char* rel) {
  std::ifstream f(std::string(REPO_ROOT) + rel);
  return std::string((std::istreambuf_iterator<char>(f)), {});
}
}  // namespace

TEST(ScreenChangeGate, ActivityManagerKeepsThePendingChangeAndSilencesTheOldScreen) {
  const std::string src = source("/src/activities/ActivityManager.cpp");
  const size_t loop = src.find("void ActivityManager::loop() {");
  ASSERT_NE(loop, std::string::npos);
  const std::string body = src.substr(loop, src.find("\nvoid ActivityManager::exitActivity", loop) - loop);
  // #4533: the outgoing screen (and the Home gesture) only run with no change pending.
  const size_t guard = body.find("if (currentActivity && pendingAction == PendingAction::None) {");
  const size_t oldLoop = body.find("currentActivity->loop();");
  ASSERT_NE(guard, std::string::npos);
  EXPECT_LT(guard, oldLoop);
  EXPECT_LT(guard, body.find("wasHomeGesture()"));
  // The gate runs before the change is processed, keeps it pending, and starts the stop once.
  const size_t gate = body.find("screenchange::decide(gate)");
  ASSERT_NE(gate, std::string::npos);
  EXPECT_LT(gate, body.find("exitActivity(lock);"));
  EXPECT_NE(body.find("pageturner::prepareForWifiAsync();"), std::string::npos);
  EXPECT_NE(body.find("gate.forSleep = pendingForSleep;"), std::string::npos);
  EXPECT_NE(src.find("pendingForSleep = true;\n  replaceActivity(std::make_unique<SleepActivity>"), std::string::npos);
  // Only a sync that would start Wi-Fi waits; a sleep overtaking a waiting close runs no close sync.
  EXPECT_NE(body.find("ProgressSyncNetwork::available();"), std::string::npos);
  EXPECT_NE(body.find("syncOnReaderExit && !changeForSleep"), std::string::npos);
}
