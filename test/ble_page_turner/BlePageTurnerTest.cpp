// lib/BlePageTurner: the real runtime and policy against FakeRadio. Covers the design-review rules:
// Wi-Fi/BLE mutual exclusion, known paired device only, presses through the ordinary input path
// (Host::deliver only, nothing else), automatic release around Wi-Fi, sleep and heap limits.
#include <BlePageTurner.h>
#include <gtest/gtest.h>

#include <vector>

#include "FakeRadio.h"

#include <cstring>

namespace {

bleturner::Heap gHeap{200000, 100000};
bool gWifi = false;
bool gReleaseOk = true;
std::vector<bleturner::Action> gDelivered;

bleturner::Heap heap() { return gHeap; }
bool releaseCaches() { return gReleaseOk; }
void deliver(bleturner::Action a) { gDelivered.push_back(a); }
void logLine(bool, const char*, va_list) {}
bool wifiOn() { return gWifi; }
const bleturner::Host kHost{heap, releaseCaches, deliver, logLine, wifiOn};

constexpr char kRemote[] = "AA:BB:CC:DD:EE:01";
constexpr char kStranger[] = "AA:BB:CC:DD:EE:99";

class BlePageTurner : public ::testing::Test {
 protected:
  void SetUp() override {
    bleturner::detail::resetForTests();
    radio = FakeRadio{};
    radio.bonds = {{kRemote, "Free3"}};
    gHeap = {200000, 100000};
    gWifi = false;
    gReleaseOk = true;
    gDelivered.clear();
    config = bleturner::Config{};
    config.enabled = 1;
    strcpy(config.peerAddr, kRemote);
    strcpy(config.peerName, "Free3");
    bleturner::begin(kHost, config, /*memoryReserved=*/true);
  }

  bleturner::Scene reader(uint32_t visit = 1) {
    bleturner::Scene s;
    s.where = bleturner::Where::Reader;
    s.visit = visit;
    s.pageShown = true;
    s.wifiOn = gWifi;
    s.nowMs = radio.now;
    return s;
  }
  bleturner::Scene elsewhere() {
    bleturner::Scene s;
    s.where = bleturner::Where::Elsewhere;
    s.wifiOn = gWifi;
    s.nowMs = radio.now;
    return s;
  }
  void press(uint8_t usage, uint8_t mods = 0) {
    radio.keys.push_back({usage, mods, true});
    radio.keys.push_back({usage, mods, false});
  }

  bleturner::Config config;
};

}  // namespace

// --- Policy ------------------------------------------------------------------------------------

TEST(BlePolicy, DefaultKeysLearnedKeysAndModifiers) {
  bleturner::Config c;
  c.enabled = 1;
  EXPECT_EQ(bleturner::pageActionFor(c, bleturner::kUsageRight, 0), bleturner::Action::NextPage);
  EXPECT_EQ(bleturner::pageActionFor(c, bleturner::kUsageVolumeDown, 0), bleturner::Action::PrevPage);
  EXPECT_EQ(bleturner::pageActionFor(c, bleturner::kUsageRight, 0x02), bleturner::Action::None);
  EXPECT_EQ(bleturner::pageActionFor(c, 0x04 /* 'a' */, 0), bleturner::Action::None);
  ASSERT_TRUE(bleturner::learnKey(c, true, 0x04));
  EXPECT_EQ(bleturner::pageActionFor(c, 0x04, 0), bleturner::Action::NextPage);
  // A learned next key replaces the default next set; the previous defaults stay.
  EXPECT_EQ(bleturner::pageActionFor(c, bleturner::kUsageRight, 0), bleturner::Action::None);
  EXPECT_EQ(bleturner::pageActionFor(c, bleturner::kUsageLeft, 0), bleturner::Action::PrevPage);
  // Learning the same key for the other direction moves it.
  ASSERT_TRUE(bleturner::learnKey(c, false, 0x04));
  EXPECT_EQ(bleturner::pageActionFor(c, 0x04, 0), bleturner::Action::PrevPage);
  EXPECT_EQ(c.nextKeyUsage, bleturner::kUsageNone);
  EXPECT_FALSE(bleturner::learnKey(c, true, bleturner::kUsageNone));
  c.enabled = 0;
  EXPECT_EQ(bleturner::pageActionFor(c, 0x04, 0), bleturner::Action::None);
}

TEST(BlePolicy, OnlyThePairedBondedAddressIsAllowed) {
  bleturner::Config c;
  EXPECT_FALSE(bleturner::peerAllowed(c, kRemote, true));  // nothing paired
  strcpy(c.peerAddr, kRemote);
  strcpy(c.peerName, "Free3");
  EXPECT_TRUE(bleturner::peerAllowed(c, kRemote, true));
  EXPECT_TRUE(bleturner::peerAllowed(c, "aa:bb:cc:dd:ee:01", true));
  EXPECT_FALSE(bleturner::peerAllowed(c, kStranger, true));
  // Fail closed: no address (ambiguous or unresolved link), or the chosen remote not bonded.
  EXPECT_FALSE(bleturner::peerAllowed(c, "", true));
  EXPECT_FALSE(bleturner::peerAllowed(c, nullptr, true));
  EXPECT_FALSE(bleturner::peerAllowed(c, kRemote, false));
  EXPECT_FALSE(bleturner::peerAllowed(c, "AA:BB:CC:DD:EE:0", true));  // a prefix is not the address
}

TEST(BlePolicy, HardStopsOutrankEverything) {
  bleturner::Inputs in;
  in.enabled = true;
  in.memoryReserved = true;
  in.where = bleturner::Where::Reader;
  in.hasBond = true;
  in.pageShown = true;
  in.heap = {200000, 100000};
  EXPECT_EQ(bleturner::startVerdict(in), bleturner::Why::Ok);
  in.wifiOn = true;
  EXPECT_EQ(bleturner::startVerdict(in), bleturner::Why::WifiActive);
  in.where = bleturner::Where::PairingScreen;
  EXPECT_EQ(bleturner::startVerdict(in), bleturner::Why::WifiActive);  // pairing does not bypass Wi-Fi
  EXPECT_EQ(bleturner::keepVerdict(in, true, false, 0, 0), bleturner::Why::WifiActive);
  in.wifiOn = false;
  in.sleeping = true;
  EXPECT_EQ(bleturner::keepVerdict(in, true, false, 0, 0), bleturner::Why::Sleeping);
  in.sleeping = false;
  in.memoryReserved = false;
  EXPECT_EQ(bleturner::startVerdict(in), bleturner::Why::MemoryNotReserved);
  in.memoryReserved = true;
  in.where = bleturner::Where::Reader;
  in.heap = {60000, 40000};
  EXPECT_EQ(bleturner::startVerdict(in, bleturner::kX3Profile), bleturner::Why::HeapLow);
  in.heap = {200000, 100000};
  in.bookIndexing = true;
  EXPECT_EQ(bleturner::startVerdict(in), bleturner::Why::Indexing);
  in.bookIndexing = false;
  in.hasBond = false;
  EXPECT_EQ(bleturner::startVerdict(in), bleturner::Why::NoBond);
}

// --- Runtime -----------------------------------------------------------------------------------

TEST_F(BlePageTurner, PressesOfThePairedRemoteGoOnlyThroughDeliver) {
  EXPECT_FALSE(bleturner::tick(reader()));
  ASSERT_TRUE(radio.running);
  EXPECT_EQ(radio.armed, kRemote);
  radio.link(kRemote, "Free3");
  // The pass that first sees a link drops whatever was queued before it (fail closed): a press
  // counts from the pass after the link came up.
  bleturner::tick(reader());
  press(bleturner::kUsageRight);
  press(bleturner::kUsageLeft);
  EXPECT_TRUE(bleturner::tick(reader()));
  ASSERT_EQ(gDelivered.size(), 2u);  // releases never act
  EXPECT_EQ(gDelivered[0], bleturner::Action::NextPage);
  EXPECT_EQ(gDelivered[1], bleturner::Action::PrevPage);
  // The config the runtime holds is the only state it touches, and a key press changes none of it.
  EXPECT_STREQ(config.peerAddr, kRemote);
  EXPECT_EQ(config.nextKeyUsage, 0);
}

TEST_F(BlePageTurner, AnUnknownRemoteIsDroppedBeforeAnyKeyIsRead) {
  bleturner::tick(reader());
  radio.link(kStranger, "Free3");
  press(bleturner::kUsageRight);
  EXPECT_FALSE(bleturner::tick(reader()));
  EXPECT_TRUE(gDelivered.empty());
  EXPECT_EQ(radio.disconnects, 1);
}

TEST_F(BlePageTurner, AnUnresolvedAddressFailsClosedEvenWithThePairedName) {
  radio.reportsAddr = false;  // NimBLE could not tell which peer is linked
  bleturner::tick(reader());
  radio.link(kRemote, "Free3");
  press(bleturner::kUsageRight);
  EXPECT_FALSE(bleturner::tick(reader()));
  EXPECT_TRUE(gDelivered.empty());
  EXPECT_EQ(radio.disconnects, 1);
}

TEST_F(BlePageTurner, ASameNamedRemoteWithAnotherAddressIsRejected) {
  radio.bonds.push_back({kStranger, "Free3"});  // e.g. NVS kept an older bond of the same model
  bleturner::tick(reader());
  // The extra bond was forgotten as the radio came up: the SDK's reconnect cannot pick it.
  ASSERT_EQ(radio.bonds.size(), 1u);
  EXPECT_EQ(radio.bonds[0].first, kRemote);
  radio.link(kStranger, "Free3");
  press(bleturner::kUsageRight);
  bleturner::tick(reader());
  EXPECT_TRUE(gDelivered.empty());
  EXPECT_EQ(radio.disconnects, 1);
}

TEST_F(BlePageTurner, AChosenRemoteMissingFromTheBondsFailsClosed) {
  radio.bonds.clear();  // reflashed NVS, or settings from another device's card
  bleturner::tick(reader());
  EXPECT_EQ(radio.begins, 1);
  EXPECT_FALSE(radio.running);  // stopped again at once
  EXPECT_EQ(bleturner::status().why, bleturner::Why::BondMissing);
  bleturner::tick(reader(2));  // later visits do not retry until it is paired again
  EXPECT_EQ(radio.begins, 1);
  EXPECT_EQ(bleturner::status().why, bleturner::Why::BondMissing);
  // A link reporting the right address is still refused while the bond is missing.
  ASSERT_TRUE(bleturner::switchOn());
  radio.link(kRemote, "Free3");
  press(bleturner::kUsageRight);
  uint8_t usage = 0, mods = 0;
  EXPECT_FALSE(bleturner::pollKey(usage, mods));
}

TEST_F(BlePageTurner, KeysQueuedForAnotherLinkNeverAct) {
  bleturner::tick(reader());
  // A stranger links and presses; its link is dropped and its keys with it.
  radio.link(kStranger, "Other");
  press(bleturner::kUsageRight);
  bleturner::tick(reader());
  EXPECT_TRUE(gDelivered.empty());
  // Keys that arrive while nothing is linked (a late frame of the dropped link) are not carried
  // into the chosen remote's link.
  press(bleturner::kUsageLeft);
  radio.link(kRemote, "Free3");
  bleturner::tick(reader());
  EXPECT_TRUE(gDelivered.empty());
  // The chosen remote's own presses after its link came up do act.
  press(bleturner::kUsageRight);
  EXPECT_TRUE(bleturner::tick(reader()));
  ASSERT_EQ(gDelivered.size(), 1u);
  EXPECT_EQ(gDelivered[0], bleturner::Action::NextPage);
  // Link drops and comes back: what was queued in between is dropped too.
  radio.connected = false;
  bleturner::tick(reader());
  press(bleturner::kUsageRight);
  radio.link(kRemote, "Free3");
  bleturner::tick(reader());
  EXPECT_EQ(gDelivered.size(), 1u);
}

TEST_F(BlePageTurner, NoRadioWithoutAPairedRemoteOrOutsideABook) {
  config.peerAddr[0] = '\0';
  bleturner::tick(reader());
  EXPECT_EQ(radio.begins, 0);
  EXPECT_EQ(bleturner::status().why, bleturner::Why::NoBond);
  strcpy(config.peerAddr, kRemote);
  bleturner::tick(elsewhere());
  EXPECT_EQ(radio.begins, 0);
}

TEST_F(BlePageTurner, WifiStopsTheRadioAndKeepsItOffUntilWifiHasBeenOff) {
  bleturner::tick(reader());
  ASSERT_TRUE(radio.running);
  ASSERT_TRUE(bleturner::beforeWifi(1000));
  EXPECT_FALSE(radio.running);
  gWifi = true;
  radio.now += 10000;
  bleturner::tick(reader(2));  // a new visit while Wi-Fi is up: still refused
  EXPECT_FALSE(radio.running);
  EXPECT_EQ(bleturner::status().why, bleturner::Why::WifiActive);
  gWifi = false;
  radio.now += 1000;
  bleturner::tick(reader(3));
  EXPECT_FALSE(radio.running);  // Wi-Fi only just went off
  radio.now += 3000;
  bleturner::tick(reader(4));
  EXPECT_TRUE(radio.running);
}

TEST_F(BlePageTurner, WifiSeenOnWhileRunningStopsTheRadio) {
  bleturner::tick(reader());
  ASSERT_TRUE(radio.running);
  gWifi = true;  // a start that did not ask beforeWifi() first is still caught
  bleturner::tick(reader());
  EXPECT_FALSE(radio.running);
}

TEST_F(BlePageTurner, PairingScreenRefusesWhileWifiIsOn) {
  gWifi = true;
  EXPECT_FALSE(bleturner::switchOn());
  EXPECT_EQ(radio.begins, 0);
  EXPECT_EQ(bleturner::status().why, bleturner::Why::WifiActive);
}

TEST_F(BlePageTurner, SleepStopsTheRadioForGood) {
  bleturner::tick(reader());
  ASSERT_TRUE(radio.running);
  EXPECT_TRUE(bleturner::beforeSleep(1000));
  EXPECT_FALSE(radio.running);
  bleturner::tick(reader(2));
  EXPECT_FALSE(radio.running);
}

TEST_F(BlePageTurner, HeapLimitsRefuseRollBackAndRelease) {
  gHeap = {70000, 30000};
  bleturner::tick(reader());
  EXPECT_EQ(radio.begins, 0);
  EXPECT_EQ(bleturner::status().why, bleturner::Why::HeapLow);
  gHeap = {200000, 100000};
  bleturner::tick(reader());  // one attempt per visit, refusal included
  EXPECT_EQ(radio.begins, 0);
  bleturner::tick(reader(2));
  ASSERT_TRUE(radio.running);
  // A section build short of heap: the radio stops at the next pass and stays off this visit.
  bleturner::requestHeapRelease();
  bleturner::tick(reader(2));
  EXPECT_FALSE(radio.running);
  bleturner::tick(reader(2));
  EXPECT_FALSE(radio.running);
  bleturner::tick(reader(3));
  EXPECT_TRUE(radio.running);
}

TEST_F(BlePageTurner, IdleRadioStopsAndLeavingTheBookStopsAfterGrace) {
  bleturner::tick(reader());
  ASSERT_TRUE(radio.running);
  radio.now += bleturner::kIdleOffMs + 1;
  bleturner::tick(reader());
  EXPECT_FALSE(radio.running);
  bleturner::tick(reader(2));
  radio.link(kRemote, "Free3");
  ASSERT_TRUE(radio.running);
  bleturner::tick(elsewhere());
  EXPECT_TRUE(radio.running);  // a quick menu visit keeps the link
  press(bleturner::kUsageRight);
  bleturner::tick(elsewhere());
  EXPECT_TRUE(gDelivered.empty());  // nothing in front takes a page turn
  radio.now += bleturner::kElsewhereGraceMs + 1;
  bleturner::tick(elsewhere());
  EXPECT_FALSE(radio.running);
}

TEST_F(BlePageTurner, DisabledOrUnreservedNeverStarts) {
  config.enabled = 0;
  bleturner::tick(reader());
  EXPECT_EQ(radio.begins, 0);
  config.enabled = 1;
  bleturner::detail::resetForTests();
  bleturner::begin(kHost, config, /*memoryReserved=*/false);
  bleturner::tick(reader());
  EXPECT_EQ(radio.begins, 0);
  EXPECT_EQ(bleturner::status().why, bleturner::Why::MemoryNotReserved);
}

TEST_F(BlePageTurner, PairingKeepsOneBondAndLearnsKeysWithoutTurningPages) {
  config.peerAddr[0] = '\0';
  radio.bonds = {{"11:11:11:11:11:11", "Old"}};
  ASSERT_TRUE(bleturner::switchOn());
  radio.found = {{kRemote, "Free3"}};
  ASSERT_TRUE(bleturner::pair(kRemote, "Free3"));
  EXPECT_EQ(radio.connectTarget, kRemote);
  EXPECT_FALSE(bleturner::service());  // not linked yet: the choice is unchanged
  EXPECT_EQ(config.peerAddr[0], '\0');
  radio.link(kRemote, "Free3");
  EXPECT_FALSE(bleturner::service());  // linked but not bonded yet
  radio.bonds.push_back({kRemote, "Free3"});
  ASSERT_TRUE(bleturner::service());
  EXPECT_STREQ(config.peerAddr, kRemote);
  ASSERT_EQ(radio.bonds.size(), 1u);
  EXPECT_EQ(radio.bonds[0].first, kRemote);

  // Key learning on the settings screen reads keys; tick() delivers nothing meanwhile.
  press(0x04);
  bleturner::tick(reader());
  EXPECT_TRUE(gDelivered.empty());
  uint8_t usage = 0;
  uint8_t mods = 0;
  ASSERT_TRUE(bleturner::pollKey(usage, mods));
  EXPECT_EQ(usage, 0x04);

  ASSERT_TRUE(bleturner::switchOff());
  EXPECT_FALSE(radio.running);
  EXPECT_TRUE(bleturner::forgetAll());
  EXPECT_EQ(config.peerAddr[0], '\0');
  EXPECT_TRUE(radio.bonds.empty());
}

TEST_F(BlePageTurner, PairingNeverTakesAnUnknownOrDifferentLinkForTheCandidate) {
  ASSERT_TRUE(bleturner::switchOn());
  ASSERT_TRUE(bleturner::pair(kStranger, "New"));
  radio.bonds.push_back({kStranger, "New"});
  radio.link(kRemote, "Free3");  // the old remote reconnected instead
  EXPECT_FALSE(bleturner::service());
  EXPECT_STREQ(config.peerAddr, kRemote);
  radio.reportsAddr = false;  // address unresolved: never assumed to be the candidate
  radio.link(kStranger, "New");
  EXPECT_FALSE(bleturner::service());
  EXPECT_STREQ(config.peerAddr, kRemote);
}

TEST_F(BlePageTurner, AFailedOrCancelledPairingForgetsTheCandidate) {
  ASSERT_TRUE(bleturner::switchOn());
  ASSERT_TRUE(bleturner::pair(kStranger, "New"));
  radio.bonds.push_back({kStranger, "New"});  // the stack bonded it before the pairing failed
  radio.link(kStranger, "New");
  bleturner::cancelPairing();
  EXPECT_STREQ(config.peerAddr, kRemote);
  ASSERT_EQ(radio.bonds.size(), 1u);
  EXPECT_EQ(radio.bonds[0].first, kRemote);
  EXPECT_FALSE(radio.connected);
  // The cancelled candidate reconnecting later is a stranger.
  bleturner::switchOff();
  bleturner::tick(reader());
  radio.link(kStranger, "New");
  press(bleturner::kUsageRight);
  bleturner::tick(reader());
  EXPECT_TRUE(gDelivered.empty());
  // Closing the screen mid-pairing cancels the same way.
  ASSERT_TRUE(bleturner::switchOn());
  ASSERT_TRUE(bleturner::pair(kStranger, "New"));
  radio.bonds.push_back({kStranger, "New"});
  ASSERT_TRUE(bleturner::switchOff());
  ASSERT_EQ(radio.bonds.size(), 1u);
  EXPECT_EQ(radio.bonds[0].first, kRemote);
}

TEST_F(BlePageTurner, WifiStillExcludesThePairingRadio) {
  ASSERT_TRUE(bleturner::switchOn());
  ASSERT_TRUE(bleturner::beforeWifi(1000));
  EXPECT_FALSE(radio.running);
  gWifi = true;
  EXPECT_FALSE(bleturner::switchOn());
  EXPECT_EQ(radio.begins, 1);
}

// --- Cached peer address (SdkRadio's 500 ms cache) ---------------------------------------------

TEST_F(BlePageTurner, AFastSameNamedPeerSwitchInsideTheCacheWindowNeverDeliversItsKeys) {
  bleturner::tick(reader());
  radio.link(kRemote, "Free3");
  bleturner::tick(reader());  // the chosen remote's link is seen and cached
  ASSERT_EQ(radio.cachedAddr, kRemote);
  // Another remote of the same model takes the link between two polls; the cache still names
  // the chosen one, and its queued keys must not act.
  radio.switchPeerWithoutObservedDrop(kStranger, "Free3");
  press(bleturner::kUsageRight);
  press(bleturner::kUsageLeft);
  EXPECT_FALSE(bleturner::tick(reader()));
  EXPECT_TRUE(gDelivered.empty());
  EXPECT_EQ(radio.disconnects, 1);  // the live check found the stranger and dropped it
  EXPECT_TRUE(radio.keys.empty());
}

TEST_F(BlePageTurner, IdlePassesDoNotQueryTheStackAndKeysAlwaysDo) {
  bleturner::tick(reader());
  radio.link(kRemote, "Free3");
  for (int i = 0; i < 20; ++i) bleturner::tick(reader());
  EXPECT_EQ(radio.liveResolves, 0);  // no allocating NimBLE query while nothing is pressed
  press(bleturner::kUsageRight);
  EXPECT_TRUE(bleturner::tick(reader()));
  EXPECT_EQ(radio.liveResolves, 1);
  EXPECT_EQ(gDelivered.size(), 1u);
}

TEST_F(BlePageTurner, AnObservedDropForgetsTheCachedPeer) {
  bleturner::tick(reader());
  radio.link(kRemote, "Free3");
  bleturner::tick(reader());
  ASSERT_TRUE(radio.cacheValid);
  radio.connected = false;
  bleturner::tick(reader());
  EXPECT_FALSE(radio.cacheValid);
  radio.link(kStranger, "Free3");
  press(bleturner::kUsageRight);
  bleturner::tick(reader());
  EXPECT_TRUE(gDelivered.empty());
  EXPECT_EQ(radio.disconnects, 1);
}

TEST_F(BlePageTurner, KeyLearningAndPairingConfirmTheLivePeer) {
  ASSERT_TRUE(bleturner::switchOn());
  radio.link(kRemote, "Free3");
  uint8_t usage = 0, mods = 0;
  EXPECT_FALSE(bleturner::pollKey(usage, mods));  // caches the chosen remote
  radio.switchPeerWithoutObservedDrop(kStranger, "Free3");
  press(0x04);
  EXPECT_FALSE(bleturner::pollKey(usage, mods));  // learning never takes a stranger's key
  EXPECT_TRUE(radio.keys.empty());

  // Pairing: the cache still names the candidate when another remote has taken the link.
  radio.link(kStranger, "New");
  ASSERT_TRUE(bleturner::pair(kStranger, "New"));
  radio.bonds.push_back({kStranger, "New"});
  radio.link(kStranger, "New");
  bleturner::linked();  // caches the candidate's address
  radio.switchPeerWithoutObservedDrop("AA:BB:CC:DD:EE:77", "New");
  EXPECT_FALSE(bleturner::service());
  EXPECT_STREQ(config.peerAddr, kRemote);
}

// --- CrossPoint #4533 port: the screen change starts the stop and the radio finishes it ----------
TEST_F(BlePageTurner, AsyncWifiStopHoldsTheRadioOffAndFinishesOverLaterTicks) {
  bleturner::tick(reader());
  radio.link(kRemote, "Free3");
  bleturner::tick(reader());
  ASSERT_TRUE(bleturner::holdsCpu());
  radio.stopCallsLeft = 2;  // the stack needs a few passes to come down
  press(bleturner::kUsageRight);
  bleturner::requestStopForWifi();
  EXPECT_TRUE(bleturner::holdsCpu());  // still stopping: the screen change keeps waiting
  EXPECT_TRUE(radio.keys.empty());     // a queued press never acts across the change
  bleturner::tick(reader());
  EXPECT_TRUE(bleturner::holdsCpu());
  bleturner::tick(reader());
  EXPECT_FALSE(bleturner::holdsCpu());  // down: the change proceeds and Wi-Fi may start
  EXPECT_TRUE(gDelivered.empty());
  // The same Wi-Fi hold as beforeWifi(): no restart while Wi-Fi runs or right after.
  const int begins = radio.begins;
  gWifi = true;
  bleturner::tick(reader(2));
  gWifi = false;
  radio.now += 1000;
  bleturner::tick(reader(3));
  EXPECT_EQ(radio.begins, begins);
  radio.now += 3000;
  bleturner::tick(reader(4));
  EXPECT_EQ(radio.begins, begins + 1);  // released only after Wi-Fi has been off for a while
}

TEST_F(BlePageTurner, AsyncWifiStopWithTheRadioOffIsANoOp) {
  bleturner::requestStopForWifi();
  EXPECT_FALSE(bleturner::holdsCpu());
  EXPECT_EQ(radio.ends, 0);
}

// --- CrossPoint 2.1.0: reconnect whichever bonded remote paired here is advertising -------------
namespace {
constexpr char kSecond[] = "AA:BB:CC:DD:EE:02";
constexpr char kThird[] = "AA:BB:CC:DD:EE:03";
}  // namespace

TEST(BlePolicy, RememberedRemotesAreKnownStrangersAndUnbondedAreNot) {
  bleturner::Config c;
  strcpy(c.peerAddr, kRemote);
  strcpy(c.knownAddr[0], kSecond);
  EXPECT_TRUE(bleturner::peerAllowed(c, kRemote, true));
  EXPECT_TRUE(bleturner::peerAllowed(c, kSecond, true));
  EXPECT_FALSE(bleturner::peerAllowed(c, kSecond, false));  // known but not bonded: fail closed
  EXPECT_FALSE(bleturner::peerAllowed(c, kStranger, true));  // bonded but never paired here
  EXPECT_FALSE(bleturner::peerAllowed(c, "", true));
  bleturner::Config empty;
  EXPECT_FALSE(bleturner::anyKnownRemote(empty));
  EXPECT_FALSE(bleturner::peerAllowed(empty, "", true));  // empty slots never match an empty address
}

TEST(BlePolicy, RememberChosenKeepsMostRecentFirstAndEvictsTheOldest) {
  bleturner::Config c;
  char evicted[18];
  strcpy(c.peerAddr, kRemote);
  bleturner::rememberChosen(c, kSecond, evicted);
  EXPECT_STREQ(c.knownAddr[0], kRemote);
  EXPECT_STREQ(evicted, "");
  strcpy(c.peerAddr, kSecond);
  bleturner::rememberChosen(c, kThird, evicted);
  strcpy(c.peerAddr, kThird);
  EXPECT_STREQ(c.knownAddr[0], kSecond);
  EXPECT_STREQ(c.knownAddr[1], kRemote);
  bleturner::rememberChosen(c, kRemote, evicted);  // re-pairing a remembered one: no duplicate
  strcpy(c.peerAddr, kRemote);
  EXPECT_STREQ(c.knownAddr[0], kThird);
  EXPECT_STREQ(c.knownAddr[1], kSecond);
  EXPECT_STREQ(c.knownAddr[2], "");
  strcpy(c.knownAddr[2], "AA:BB:CC:DD:EE:04");  // full list
  bleturner::rememberChosen(c, "AA:BB:CC:DD:EE:05", evicted);
  EXPECT_STREQ(evicted, "AA:BB:CC:DD:EE:04");
  EXPECT_STREQ(c.knownAddr[0], kRemote);
}

TEST(BlePolicy, OnlyWellFormedAddressesAreLoaded) {
  EXPECT_TRUE(bleturner::wellFormedAddr("AA:BB:CC:dd:ee:01"));
  for (const char* bad : {"", "AA:BB:CC:DD:EE", "AA:BB:CC:DD:EE:0G", "AA-BB-CC-DD-EE-01", "AA:BB:CC:DD:EE:011"}) {
    EXPECT_FALSE(bleturner::wellFormedAddr(bad)) << bad;
  }
  EXPECT_FALSE(bleturner::wellFormedAddr(nullptr));
}

TEST_F(BlePageTurner, EitherRememberedRemoteReconnectsAndStrangersStillDoNot) {
  strcpy(config.knownAddr[0], kSecond);
  radio.bonds = {{kRemote, "Free3"}, {kSecond, "Kobo remote"}, {kStranger, "Free3"}};
  bleturner::tick(reader());
  ASSERT_TRUE(radio.running);
  ASSERT_EQ(radio.bonds.size(), 2u);   // the stranger's bond is gone before the SDK can try it
  EXPECT_TRUE(radio.armed.empty());     // no single-peer plan: the SDK tries each known bond
  radio.link(kSecond, "Kobo remote");   // the remembered remote is the one switched on
  bleturner::tick(reader());
  press(bleturner::kUsageRight);
  EXPECT_TRUE(bleturner::tick(reader()));
  ASSERT_EQ(gDelivered.size(), 1u);
  EXPECT_STREQ(config.peerAddr, kRemote);  // advertising never changes the choice
  // A stranger that still manages to link is dropped before a key is read.
  radio.connected = false;
  bleturner::tick(reader());
  radio.link(kStranger, "Free3");
  press(bleturner::kUsageRight);
  bleturner::tick(reader());
  EXPECT_EQ(gDelivered.size(), 1u);
  EXPECT_GE(radio.disconnects, 1);
}

TEST_F(BlePageTurner, ARememberedRemoteAloneUsesTheBoundedSinglePeerPlan) {
  strcpy(config.knownAddr[0], kSecond);
  radio.bonds = {{kSecond, "Kobo remote"}};  // the chosen remote's bond is gone, the other one is not
  bleturner::tick(reader());
  ASSERT_TRUE(radio.running);
  EXPECT_EQ(radio.armed, kSecond);
  EXPECT_NE(bleturner::status().why, bleturner::Why::BondMissing);
}

TEST_F(BlePageTurner, PairingASecondRemoteKeepsTheFirstAndCancellingAKnownOneKeepsIt) {
  ASSERT_TRUE(bleturner::switchOn());
  ASSERT_TRUE(bleturner::pair(kSecond, "Kobo remote"));
  radio.bonds.push_back({kSecond, "Kobo remote"});
  radio.link(kSecond, "Kobo remote");
  ASSERT_TRUE(bleturner::service());
  EXPECT_STREQ(config.peerAddr, kSecond);
  EXPECT_STREQ(config.knownAddr[0], kRemote);
  ASSERT_EQ(radio.bonds.size(), 2u);  // the first remote stays bonded
  // Re-pairing the first one and giving up: it was paired here, so its bond is not forgotten.
  ASSERT_TRUE(bleturner::pair(kRemote, "Free3"));
  bleturner::cancelPairing();
  EXPECT_EQ(radio.bonds.size(), 2u);
  // Forget all clears the choice and the list.
  ASSERT_TRUE(bleturner::forgetAll());
  EXPECT_FALSE(bleturner::anyKnownRemote(config));
  EXPECT_TRUE(radio.bonds.empty());
}
