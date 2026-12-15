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

TEST(BlePolicy, OnlyThePairedRemoteIsAllowed) {
  bleturner::Config c;
  EXPECT_FALSE(bleturner::peerAllowed(c, kRemote, "Free3"));  // nothing paired
  strcpy(c.peerAddr, kRemote);
  strcpy(c.peerName, "Free3");
  EXPECT_TRUE(bleturner::peerAllowed(c, kRemote, "anything"));
  EXPECT_TRUE(bleturner::peerAllowed(c, "aa:bb:cc:dd:ee:01", ""));
  EXPECT_FALSE(bleturner::peerAllowed(c, kStranger, "Free3"));  // address wins over a matching name
  // X3 SDK: no address reported, the paired name stands in.
  EXPECT_TRUE(bleturner::peerAllowed(c, "", "Free3"));
  EXPECT_FALSE(bleturner::peerAllowed(c, "", "Other"));
  EXPECT_FALSE(bleturner::peerAllowed(c, "", ""));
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

TEST_F(BlePageTurner, X3SdkWithoutAddressesFallsBackToThePairedName) {
  radio.reportsAddr = false;
  bleturner::tick(reader());
  radio.link("", "Other");
  press(bleturner::kUsageRight);
  bleturner::tick(reader());
  EXPECT_TRUE(gDelivered.empty());
  radio.link("", "Free3");
  press(bleturner::kUsageRight);
  EXPECT_TRUE(bleturner::tick(reader()));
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
  radio.bonds.push_back({kRemote, "Free3"});
  radio.link(kRemote, "Free3");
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

TEST_F(BlePageTurner, AFailedPairingLeavesTheChosenRemote) {
  ASSERT_TRUE(bleturner::switchOn());
  ASSERT_TRUE(bleturner::pair(kStranger, "New"));
  radio.link(kRemote, "Free3");  // the old remote reconnected instead
  EXPECT_FALSE(bleturner::service());
  EXPECT_STREQ(config.peerAddr, kRemote);
}
