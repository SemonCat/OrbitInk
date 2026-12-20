// The real ReadingResumeSync::run() and ProgressSyncNetwork batch over host Wi-Fi, buttons and
// heap: the heap gate before the radio, the receipt line, and presses during a request and during
// the radio's teardown.
#include <gtest/gtest.h>

#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <MappedInputManager.h>
#include <activities/reader/ReaderUtils.h>
#include <WiFi.h>

#include "BookOrbitAutoSync.h"
#include "LowBatteryGuard.h"
#include "ProgressSyncDeferred.h"
#include "ProgressSyncNetwork.h"
#include "ProgressSyncReceipt.h"
#include "ReadingResumeSync.h"

MappedInputManager mappedInputManager;

namespace LowBatteryGuard {
bool unattendedAllowed() { return true; }
bool backgroundAllowed() { return true; }
bool critical() { return false; }
void pollSoon() {}
}  // namespace LowBatteryGuard

namespace ProgressSyncDeferred {
bool applyForBook(const std::string&, GfxRenderer&) { return false; }
}  // namespace ProgressSyncDeferred

namespace {
std::vector<ProgressSyncReceipt::Trigger> receiptsBegun;
int receiptsCommitted = 0;
int syncs = 0;
// What the scripted BookOrbit transaction does: connect, then optionally poll input the way the
// client's abort callback does during a request, then report a staged newer remote.
bool pollDuringRequest = false;
}  // namespace

namespace ProgressSyncReceipt {
void begin(Trigger trigger) { receiptsBegun.push_back(trigger); }
void commit(uint64_t) { ++receiptsCommitted; }
void noteWifi(bool, uint32_t) {}
void noteOutcome(ProgressSyncRetry::Provider, ProgressSyncRetry::Outcome) {}
}  // namespace ProgressSyncReceipt

namespace BookOrbitAutoSync {
ResumeResult syncOnResume(const std::string&, GfxRenderer&) {
  ++syncs;
  EXPECT_TRUE(ProgressSyncNetwork::connect());
  if (pollDuringRequest) ProgressSyncNetwork::inputInterrupted();  // the request's abort poll
  ResumeResult r;
  r.interrupted = ProgressSyncNetwork::interrupted();
  r.remoteStaged = true;  // BookOrbit had a newer position: staged for the reader to adopt
  return r;
}
}  // namespace BookOrbitAutoSync

namespace {
class ResumeCompare : public ::testing::Test {
 protected:
  void SetUp() override {
    receiptsBegun.clear();
    receiptsCommitted = 0;
    syncs = 0;
    pollDuringRequest = false;
    mappedInputManager.injected.clear();
    WiFi = {};
    gpio = {};
    ESP = {};
  }
  BookOrbitAutoSync::ResumeResult run() { return ReadingResumeSync::run("/book.epub", renderer); }
  GfxRenderer renderer;
};

TEST_F(ResumeCompare, APressDuringTheRadioTeardownStopsTheJumpAndIsHandedBackOnce) {
  // The GET has completed; the button goes down while the batch stops Wi-Fi.
  gpio.pressNow = [] { return WiFi.stops > 0; };
  const auto r = run();
  EXPECT_EQ(syncs, 1);
  EXPECT_EQ(WiFi.stops, 1) << "the radio was stopped before the last poll";
  EXPECT_TRUE(r.interrupted) << "the reader must not adopt the staged remote under the press";
  EXPECT_EQ(mappedInputManager.injected, std::vector<bool>{true}) << "the page turn is returned, once";
  EXPECT_EQ(receiptsBegun, std::vector<ProgressSyncReceipt::Trigger>{ProgressSyncReceipt::Trigger::Resume});
  EXPECT_EQ(receiptsCommitted, 1);
}

TEST_F(ResumeCompare, APressDuringTheRequestIsHandedBackOnceAndNotPolledAgain) {
  gpio.pressNow = [] { return WiFi.associations > 0; };
  pollDuringRequest = true;
  const auto r = run();
  EXPECT_TRUE(r.interrupted);
  EXPECT_EQ(mappedInputManager.injected, std::vector<bool>{true}) << "once, not again after teardown";
}

TEST_F(ResumeCompare, APressThatIsNotAPageTurnStillStopsTheJump) {
  gpio.pressNow = [] { return WiFi.stops > 0; };
  ReaderUtils::pressIsPageTurn = false;
  const auto r = run();
  ReaderUtils::pressIsPageTurn = true;
  EXPECT_TRUE(r.interrupted);
  EXPECT_TRUE(mappedInputManager.injected.empty()) << "only page turns are injected; menu keys act on release";
}

TEST_F(ResumeCompare, WithoutAPressTheStagedRemoteIsOfferedToTheReader) {
  const auto r = run();
  EXPECT_FALSE(r.interrupted);
  EXPECT_TRUE(r.remoteStaged);
  EXPECT_FALSE(r.refused);
  EXPECT_TRUE(mappedInputManager.injected.empty());
  EXPECT_EQ(receiptsCommitted, 1);
}

TEST_F(ResumeCompare, TooLittleHeapWithTheReaderOpenDoesNoNetworkAndLeavesAReceipt) {
  // Enough for the per-request TLS gate (35,000 / 20,000), not for starting Wi-Fi as well.
  ESP.freeHeap = 50000;
  ESP.largest = 30000;
  const auto r = run();
  EXPECT_TRUE(r.refused);
  EXPECT_FALSE(r.remoteStaged);
  EXPECT_EQ(syncs, 0);
  EXPECT_EQ(WiFi.associations, 0) << "no radio at all";
  EXPECT_EQ(gpio.updates, 0) << "no input consumed";
  EXPECT_EQ(receiptsBegun, std::vector<ProgressSyncReceipt::Trigger>{ProgressSyncReceipt::Trigger::Resume});
  EXPECT_EQ(receiptsCommitted, 1) << "the refusal is on the card";
  // The block size alone also refuses.
  SetUp();
  ESP.largest = ReadingResumeSync::MIN_LARGEST_BLOCK_BEFORE_WIFI - 1;
  EXPECT_TRUE(run().refused);
  EXPECT_EQ(WiFi.associations, 0);
  SetUp();
  ESP.freeHeap = ReadingResumeSync::MIN_FREE_HEAP_BEFORE_WIFI;
  ESP.largest = ReadingResumeSync::MIN_LARGEST_BLOCK_BEFORE_WIFI;
  EXPECT_FALSE(run().refused) << "at the threshold it runs";
}

TEST_F(ResumeCompare, TheHeapGateIsTheTlsGatePlusAWifiAllowance) {
  static_assert(ReadingResumeSync::MIN_FREE_HEAP_BEFORE_WIFI > 35000, "above the TLS gate");
  static_assert(ReadingResumeSync::MIN_LARGEST_BLOCK_BEFORE_WIFI > 20000, "above the TLS block gate");
  EXPECT_FALSE(ReadingResumeSync::heapAllowsCompare(52000, 40000)) << "52,000 free, 40,000 largest: below the 75,000 gate";
  EXPECT_TRUE(ReadingResumeSync::heapAllowsCompare(140000, 60000));
}

}  // namespace
