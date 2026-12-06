#include <gtest/gtest.h>
#include <string.h>
#include <timesync/TimeSync.h>
#include <helpers/AdvertDataHelpers.h>

using namespace timesync;

static const uint32_t NOW = 1767225600UL;   // 2026-01-01, the source's clock

class FakeClock : public mesh::RTCClock {
public:
  uint32_t t;
  int sets = 0;
  explicit FakeClock(uint32_t start) : t(start) { }
  uint32_t getCurrentTime() override { return t; }
  void setCurrentTime(uint32_t time) override { t = time; sets++; }
};

class SavingSync : public TimeSync {
public:
  int saves = 0;
protected:
  void savePrefs() override { saves++; }
};

struct Advert {
  mesh::Packet pkt;
  uint8_t key[PUB_KEY_SIZE];
  uint8_t data[MAX_ADVERT_DATA_SIZE];
  uint8_t len;

  Advert(uint8_t key_byte = 0xA1, uint8_t type = ADV_TYPE_REPEATER, uint16_t feat1 = FEAT1_AUTH) {
    memset(key, key_byte, sizeof(key));
    AdvertDataBuilder builder(type, "src");
    builder.setFeat1(feat1);
    len = builder.encodeTo(data);
    zeroHop();
  }
  void zeroHop() {
    pkt.header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT);
    pkt.path_len = 0;
    pkt.transport_codes[0] = pkt.transport_codes[1] = 0;
  }
};

static Verdict feed(TimeSync& sync, Advert& adv, uint32_t ts, FakeClock& clock, ClockSource own = CLOCK_NONE,
                    uint32_t now_ms = 1000) {
  return sync.onAdvert(&adv.pkt, adv.key, ts, adv.data, adv.len, clock, own, now_ms);
}

// ---------------------------------------------------------------- receiving

TEST(TimeSyncRecv, ZeroHopSourceSetsClockForwards) {
  TimeSync sync;
  Advert adv;
  FakeClock clock(NOW - 3600);
  EXPECT_EQ(APPLIED, feed(sync, adv, NOW, clock));
  EXPECT_EQ(NOW, clock.t);
  EXPECT_EQ(1u, sync.applied_count);
  EXPECT_EQ(3600, sync.last_delta);
  EXPECT_EQ(0xA1, sync.last_source[0]);
}

TEST(TimeSyncRecv, ClockInTheFutureComesBack) {
  TimeSync sync;
  Advert adv;
  FakeClock clock(NOW + 86400);
  EXPECT_EQ(APPLIED, feed(sync, adv, NOW, clock));
  EXPECT_EQ(NOW, clock.t);
  EXPECT_EQ(-86400, sync.last_delta);
}

TEST(TimeSyncRecv, HugeStepKeepsItsSign) {
  TimeSync sync;
  Advert adv;
  FakeClock clock(0);                       // an RTC that was never set
  EXPECT_EQ(APPLIED, feed(sync, adv, 2400000000UL, clock));
  EXPECT_GT(sync.last_delta, 0);
}

TEST(TimeSyncRecv, FloodAdvertIsIgnored) {
  TimeSync sync;
  Advert adv;
  adv.pkt.header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT);
  FakeClock clock(NOW - 3600);
  EXPECT_EQ(SKIP_NOT_ZERO_HOP, feed(sync, adv, NOW, clock));
  EXPECT_EQ(0, clock.sets);
}

TEST(TimeSyncRecv, RelayedAdvertIsIgnored) {
  TimeSync sync;
  Advert adv;
  adv.pkt.path_len = 1;   // one hop
  FakeClock clock(NOW - 3600);
  EXPECT_EQ(SKIP_NOT_ZERO_HOP, feed(sync, adv, NOW, clock));
}

TEST(TimeSyncRecv, SharedAdvertIsIgnored) {
  TimeSync sync;
  Advert adv;
  adv.pkt.header = ROUTE_TYPE_TRANSPORT_DIRECT | (PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT);   // codes { 0, 0 }
  FakeClock clock(NOW - 3600);
  EXPECT_EQ(SKIP_NOT_ZERO_HOP, feed(sync, adv, NOW, clock));
}

TEST(TimeSyncRecv, ScopedZeroHopIsAccepted) {
  TimeSync sync;
  Advert adv;
  adv.pkt.header = ROUTE_TYPE_TRANSPORT_DIRECT | (PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT);
  adv.pkt.transport_codes[0] = 0x1234;
  FakeClock clock(NOW - 3600);
  EXPECT_EQ(APPLIED, feed(sync, adv, NOW, clock));
}

TEST(TimeSyncRecv, NoFlagIsIgnored) {
  TimeSync sync;
  Advert adv(0xA1, ADV_TYPE_REPEATER, 0);
  FakeClock clock(NOW - 3600);
  EXPECT_EQ(SKIP_NOT_SOURCE, feed(sync, adv, NOW, clock));
}

TEST(TimeSyncRecv, OtherFeat1BitsAreNotTheFlag) {
  TimeSync sync;
  Advert adv(0xA1, ADV_TYPE_REPEATER, 0x0002);
  FakeClock clock(NOW - 3600);
  EXPECT_EQ(SKIP_NOT_SOURCE, feed(sync, adv, NOW, clock));
}

TEST(TimeSyncRecv, CompanionWithTheFlagIsIgnored) {
  TimeSync sync;
  Advert adv(0xA1, ADV_TYPE_CHAT, FEAT1_AUTH);
  FakeClock clock(NOW - 3600);
  EXPECT_EQ(SKIP_NOT_SOURCE, feed(sync, adv, NOW, clock));
}

TEST(TimeSyncRecv, TimeOutsideSaneRangeIsIgnored) {
  TimeSync sync;
  Advert adv;
  FakeClock clock(NOW);
  EXPECT_EQ(SKIP_BAD_TIME, feed(sync, adv, MIN_EPOCH - 1, clock));
  EXPECT_EQ(SKIP_BAD_TIME, feed(sync, adv, MAX_EPOCH, clock));
  EXPECT_EQ(0, clock.sets);
}

TEST(TimeSyncRecv, SmallDifferenceLeavesClockAlone) {
  TimeSync sync;
  Advert adv;
  FakeClock clock(NOW - MIN_STEP_SECS);
  EXPECT_EQ(SKIP_CLOSE, feed(sync, adv, NOW, clock));
  EXPECT_EQ(0, clock.sets);
  clock.t = NOW - MIN_STEP_SECS - 1;
  EXPECT_EQ(APPLIED, feed(sync, adv, NOW + 1, clock));
}

TEST(TimeSyncRecv, OffIgnoresEverything) {
  TimeSync sync;
  sync.getPrefs().enabled = 0;
  Advert adv;
  FakeClock clock(NOW - 3600);
  EXPECT_EQ(SKIP_OFF, feed(sync, adv, NOW, clock));
}

TEST(TimeSyncRecv, OwnNtpOrGpsWins) {
  TimeSync sync;
  Advert adv;
  FakeClock clock(NOW - 3600);
  EXPECT_EQ(SKIP_OWN_CLOCK, feed(sync, adv, NOW, clock, CLOCK_NTP));
  EXPECT_EQ(SKIP_OWN_CLOCK, feed(sync, adv, NOW, clock, CLOCK_GPS));
  EXPECT_EQ(0, clock.sets);
}

TEST(TimeSyncRecv, ReplayedAdvertIsIgnored) {
  TimeSync sync;
  Advert adv;
  FakeClock clock(NOW - 3600);
  EXPECT_EQ(APPLIED, feed(sync, adv, NOW, clock));
  clock.t = NOW + 3600;
  EXPECT_EQ(SKIP_REPLAY, feed(sync, adv, NOW, clock));         // same advert again
  EXPECT_EQ(SKIP_REPLAY, feed(sync, adv, NOW - 600, clock));   // an older one
  EXPECT_EQ(APPLIED, feed(sync, adv, NOW + 120, clock));       // the next real one
}

TEST(TimeSyncRecv, ReplayCheckIsPerSource) {
  TimeSync sync;
  Advert a(0xA1), b(0xB2);
  FakeClock clock(NOW - 3600);
  EXPECT_EQ(APPLIED, feed(sync, a, NOW, clock));
  clock.t = NOW - 3600;
  EXPECT_EQ(APPLIED, feed(sync, b, NOW - 60, clock));   // older than a's, but b's first
}

TEST(TimeSyncRecv, OldestSourceMakesRoom) {
  TimeSync sync;
  FakeClock clock(NOW);
  for (int i = 0; i <= MAX_SOURCES; i++) {   // one more than fits: source 0 is forgotten
    Advert adv(0x10 + i);
    feed(sync, adv, NOW + 100, clock, CLOCK_NONE, 1000 + i);
  }
  Advert first(0x10);
  clock.t = NOW + 3600;
  EXPECT_EQ(APPLIED, feed(sync, first, NOW + 100, clock, CLOCK_NONE, 5000));   // no longer a replay
  Advert last(0x10 + MAX_SOURCES);
  EXPECT_EQ(SKIP_REPLAY, feed(sync, last, NOW + 100, clock, CLOCK_NONE, 5001));
}

// ---------------------------------------------------------------- trust list

TEST(TimeSyncTrust, EmptyListTrustsAnySource) {
  TimeSync sync;
  uint8_t key[PUB_KEY_SIZE];
  memset(key, 0x77, sizeof(key));
  EXPECT_TRUE(sync.isTrusted(key));
}

TEST(TimeSyncTrust, ListedSourcePassesOthersDont) {
  TimeSync sync;
  ASSERT_TRUE(sync.setTrustList("A1A1A1A1A1A1A1A1,b2b2b2b2"));
  EXPECT_EQ(2, sync.countTrusted());
  Advert a(0xA1), b(0xB2), c(0xC3);
  FakeClock clock(NOW - 3600);
  EXPECT_EQ(SKIP_UNTRUSTED, feed(sync, c, NOW, clock));
  EXPECT_EQ(APPLIED, feed(sync, b, NOW, clock));
  clock.t = NOW - 3600;
  EXPECT_EQ(APPLIED, feed(sync, a, NOW + 1, clock));
}

TEST(TimeSyncTrust, WholeKeyKeepsFirstEightBytes) {
  TimeSync sync;
  char hex[PUB_KEY_SIZE * 2 + 1];
  for (int i = 0; i < PUB_KEY_SIZE * 2; i++) hex[i] = "0123456789ABCDEF"[i % 16];
  hex[PUB_KEY_SIZE * 2] = 0;
  ASSERT_TRUE(sync.setTrustList(hex));
  EXPECT_EQ(8, sync.getPrefs().trusted[0].len);
  char reply[160];
  sync.formatTrustList(reply);
  EXPECT_STREQ("> 0123456789ABCDEF", reply);
}

TEST(TimeSyncTrust, BadInputLeavesListUnchanged) {
  TimeSync sync;
  ASSERT_TRUE(sync.setTrustList("A1A1A1A1"));
  EXPECT_FALSE(sync.setTrustList("A1A1A1"));              // too short
  EXPECT_FALSE(sync.setTrustList("A1A1A1A1A"));           // odd
  EXPECT_FALSE(sync.setTrustList("A1A1A1A1A1A1A1A1A1"));  // 9 bytes, not a whole key
  EXPECT_FALSE(sync.setTrustList("ZZZZZZZZ"));            // not hex
  EXPECT_FALSE(sync.setTrustList("A1A1A1A1,"));           // empty entry
  EXPECT_FALSE(sync.setTrustList("11111111,22222222,33333333,44444444,55555555,66666666,77777777,88888888,99999999"));
  EXPECT_EQ(1, sync.countTrusted());
  EXPECT_TRUE(sync.setTrustList("none"));
  EXPECT_EQ(0, sync.countTrusted());
}

// ---------------------------------------------------------------- sending

TEST(TimeSyncSend, FlagOnlyWithOwnClockAndWhileOn) {
  TimeSync sync;
  EXPECT_EQ(0, sync.advertFeat1(CLOCK_NONE));
  EXPECT_EQ(FEAT1_AUTH, sync.advertFeat1(CLOCK_NTP));
  EXPECT_EQ(FEAT1_AUTH, sync.advertFeat1(CLOCK_GPS));
  sync.getPrefs().enabled = 0;
  EXPECT_EQ(0, sync.advertFeat1(CLOCK_NTP));
}

TEST(TimeSyncSend, FlaggedAdvertDataParsesBack) {
  TimeSync sync;
  AdvertDataBuilder builder(ADV_TYPE_REPEATER, "observer");
  builder.setFeat1(sync.advertFeat1(CLOCK_NTP));
  uint8_t data[MAX_ADVERT_DATA_SIZE];
  uint8_t len = builder.encodeTo(data);
  AdvertDataParser parser(data, len);
  ASSERT_TRUE(parser.isValid());
  EXPECT_EQ(FEAT1_AUTH, parser.getFeat1());
  EXPECT_STREQ("observer", parser.getName());
}

TEST(TimeSyncSend, DailyAdvertOnlyWithoutPeriodicAdverts) {
  TimeSync sync;
  EXPECT_FALSE(sync.dailyAdvertDue(0, CLOCK_NTP, true));    // advert.interval > 0
  EXPECT_FALSE(sync.dailyAdvertDue(0, CLOCK_NONE, false));  // own clock not synced
  EXPECT_TRUE(sync.dailyAdvertDue(1000, CLOCK_NTP, false)); // first one at once
  EXPECT_FALSE(sync.dailyAdvertDue(1000 + DAILY_ADVERT_MS - 1, CLOCK_NTP, false));
  EXPECT_TRUE(sync.dailyAdvertDue(1000 + DAILY_ADVERT_MS, CLOCK_NTP, false));
}

TEST(TimeSyncSend, DailyAdvertOnceADayWhenOwnClockFlaps) {
  TimeSync sync;
  EXPECT_TRUE(sync.dailyAdvertDue(1000, CLOCK_GPS, false));
  for (uint32_t t = 60000; t < DAILY_ADVERT_MS; t += 60000) {   // fix lost and back every minute
    EXPECT_FALSE(sync.dailyAdvertDue(t, CLOCK_NONE, false));
    EXPECT_FALSE(sync.dailyAdvertDue(t + 1, CLOCK_GPS, false));
  }
  EXPECT_TRUE(sync.dailyAdvertDue(1000 + DAILY_ADVERT_MS, CLOCK_GPS, false));
}

TEST(TimeSyncSend, DailyAdvertAtOnceAfterALongPause) {
  TimeSync sync;
  EXPECT_TRUE(sync.dailyAdvertDue(1000, CLOCK_NTP, false));
  // periodic adverts on for 60 days: millis() wraps meanwhile
  for (uint32_t day = 1; day <= 60; day++) {
    EXPECT_FALSE(sync.dailyAdvertDue(1000 + day * DAILY_ADVERT_MS, CLOCK_NTP, true));
  }
  EXPECT_TRUE(sync.dailyAdvertDue(1000 + 60 * DAILY_ADVERT_MS + 5, CLOCK_NTP, false));
}

TEST(TimeSyncSend, DailyAdvertSurvivesMillisWrap) {
  TimeSync sync;
  uint32_t start = 0xFFFFFFFFUL - 1000;
  EXPECT_TRUE(sync.dailyAdvertDue(start, CLOCK_GPS, false));
  EXPECT_FALSE(sync.dailyAdvertDue(start + 5000, CLOCK_GPS, false));
  EXPECT_TRUE(sync.dailyAdvertDue(start + DAILY_ADVERT_MS, CLOCK_GPS, false));
}

// ---------------------------------------------------------------- prefs from flash

TEST(TimeSyncPrefs, DefaultsAndListsAreValid) {
  TimeSync sync;
  EXPECT_TRUE(TimeSync::validPrefs(sync.getPrefs()));
  ASSERT_TRUE(sync.setTrustList("0102030405060708,a1b2c3d4"));
  EXPECT_TRUE(TimeSync::validPrefs(sync.getPrefs()));
}

TEST(TimeSyncPrefs, DamagedPrefsAreRefused) {
  TimeSync sync;
  Prefs p = sync.getPrefs();
  p.trusted[0].len = 200;                   // would overflow the CLI reply
  EXPECT_FALSE(TimeSync::validPrefs(p));
  p = sync.getPrefs();
  p.trusted[3].len = 2;
  EXPECT_FALSE(TimeSync::validPrefs(p));
  p = sync.getPrefs();
  p.enabled = 7;
  EXPECT_FALSE(TimeSync::validPrefs(p));
  p = sync.getPrefs();
  p.magic = 0;
  EXPECT_FALSE(TimeSync::validPrefs(p));
}

// ---------------------------------------------------------------- CLI

static bool cli(TimeSync& sync, const char* cmd, char* reply, ClockSource own = CLOCK_NONE, uint32_t now_ms = 0) {
  reply[0] = 0;
  return sync.handleCommand(cmd, reply, own, now_ms);
}

TEST(TimeSyncCli, OnOffSavesAndReads) {
  SavingSync sync;
  char reply[160];
  ASSERT_TRUE(cli(sync, "get timesync", reply));
  EXPECT_STREQ("> on", reply);
  ASSERT_TRUE(cli(sync, "set timesync off", reply));
  EXPECT_STREQ("OK", reply);
  EXPECT_EQ(0, sync.getPrefs().enabled);
  EXPECT_EQ(1, sync.saves);
  ASSERT_TRUE(cli(sync, "get timesync", reply));
  EXPECT_STREQ("> off", reply);
  ASSERT_TRUE(cli(sync, "set timesync maybe", reply));
  EXPECT_STREQ("Err - use on|off", reply);
  EXPECT_EQ(1, sync.saves);
}

TEST(TimeSyncCli, TrustListSetGetNone) {
  SavingSync sync;
  char reply[160];
  ASSERT_TRUE(cli(sync, "get timesync.trust", reply));
  EXPECT_STREQ("> none", reply);
  ASSERT_TRUE(cli(sync, "set timesync.trust a1a1a1a1a1a1a1a1,B2B2B2B2", reply));
  EXPECT_STREQ("OK", reply);
  ASSERT_TRUE(cli(sync, "get timesync.trust", reply));
  EXPECT_STREQ("> A1A1A1A1A1A1A1A1,B2B2B2B2", reply);
  ASSERT_TRUE(cli(sync, "set timesync.trust xyz", reply));
  EXPECT_EQ(0, strncmp(reply, "Err", 3));
  ASSERT_TRUE(cli(sync, "set timesync.trust none", reply));
  EXPECT_STREQ("OK", reply);
  EXPECT_EQ(2, sync.saves);
}

TEST(TimeSyncCli, StatusBeforeAndAfterAnAdjustment) {
  TimeSync sync;
  char reply[160];
  ASSERT_TRUE(cli(sync, "timesync", reply, CLOCK_NONE));
  EXPECT_STREQ("TimeSync: on, own clock: none, trust: any\nLast: -none-\nAdj: 0", reply);

  Advert adv(0xA1);
  FakeClock clock(NOW + 125);
  ASSERT_EQ(APPLIED, feed(sync, adv, NOW, clock, CLOCK_NONE, 10000));
  ASSERT_TRUE(cli(sync, "timesync", reply, CLOCK_NONE, 350000));
  EXPECT_STREQ("TimeSync: on, own clock: none, trust: any\nLast: A1A1A1A1 -125s, 340s ago\nAdj: 1", reply);
  EXPECT_LT(strlen(reply), 160u);

  sync.setTrustList("11111111,22222222");
  ASSERT_TRUE(cli(sync, "timesync", reply, CLOCK_NTP, 350000));
  EXPECT_EQ(0, strncmp(reply, "TimeSync: on, own clock: ntp, trust: 2\n", 39));
}

TEST(TimeSyncCli, OtherCommandsAreNotOurs) {
  TimeSync sync;
  char reply[160];
  EXPECT_FALSE(cli(sync, "get timesyncx", reply));
  EXPECT_FALSE(cli(sync, "clock", reply));
  EXPECT_FALSE(cli(sync, "timesync status", reply));
  EXPECT_STREQ("", reply);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
