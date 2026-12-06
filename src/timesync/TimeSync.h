#pragma once

#include <Packet.h>
#include <MeshCore.h>

namespace timesync {

// feat1 bit in a repeater advert: "this node's clock comes from NTP or GPS"
constexpr uint16_t FEAT1_AUTH = 0x0001;

constexpr uint32_t MIN_EPOCH = 1735689600UL;   // 2025-01-01
constexpr uint32_t MAX_EPOCH = 2524608000UL;   // 2050-01-01
constexpr uint32_t MIN_STEP_SECS = 10;         // closer than this, the clock is left alone
constexpr uint32_t DAILY_ADVERT_MS = 24UL * 60 * 60 * 1000;

constexpr int MAX_TRUSTED = 8;
constexpr int TRUST_PREFIX_MIN = 4;            // bytes of a public key prefix in the trust list
constexpr int TRUST_PREFIX_MAX = 8;
constexpr int MAX_SOURCES = 8;                 // sources remembered against replayed adverts

#define TIMESYNC_PREFS_MAGIC  0x31595354   // "TSY1"

struct TrustEntry {
  uint8_t len;                       // 0 = empty slot
  uint8_t prefix[TRUST_PREFIX_MAX];
};

// persisted in /timesync_prefs
struct Prefs {
  uint32_t magic;
  uint8_t enabled;                   // receive the time, and flag our own adverts
  uint8_t reserved[3];
  TrustEntry trusted[MAX_TRUSTED];   // empty = any repeater with the flag
};

// where this node's own clock comes from
enum ClockSource : uint8_t { CLOCK_NONE, CLOCK_NTP, CLOCK_GPS };

enum Verdict : uint8_t {
  APPLIED,
  SKIP_OFF,          // timesync off
  SKIP_OWN_CLOCK,    // this node has NTP/GPS itself
  SKIP_NOT_ZERO_HOP, // flood, relayed or shared ('Share' in the app) advert
  SKIP_NOT_SOURCE,   // not a repeater, or no FEAT1_AUTH
  SKIP_UNTRUSTED,    // not on a non-empty trust list
  SKIP_BAD_TIME,     // outside 2025..2050
  SKIP_REPLAY,       // not newer than this source's last advert
  SKIP_CLOSE         // within MIN_STEP_SECS of our clock
};

/**
 * \brief  Repeater clock sync from zero-hop adverts of repeaters whose clock comes from NTP/GPS.
 *         The advert timestamp is signed by the sender, so a relay can't change it. No file system
 *         here: a subclass stores the settings (see FSTimeSync).
 */
class TimeSync {
public:
  TimeSync();
  virtual ~TimeSync() { }

  /** clears the settings (back to defaults: on, trust any) and the status */
  void reset();

  /** \returns  feat1 for our own advert: FEAT1_AUTH while on and our clock comes from NTP/GPS */
  uint16_t advertFeat1(ClockSource own) const;

  /**
   * \brief  Call from onAdvertRecv() with an advert whose signature Mesh has checked.
   *         Sets 'rtc' (forwards or backwards) when the advert qualifies.
   */
  Verdict onAdvert(const mesh::Packet* packet, const uint8_t* pub_key, uint32_t timestamp,
                   const uint8_t* app_data, size_t app_data_len, mesh::RTCClock& rtc,
                   ClockSource own, uint32_t now_ms);

  /**
   * \returns  true once a day while on, our clock is from NTP/GPS and the firmware sends no
   *           periodic zero-hop adverts (advert.interval 0): the caller then sends one.
   */
  bool dailyAdvertDue(uint32_t now_ms, ClockSource own, bool periodic_adverts);

  /**
   * \brief  The CLI: timesync, get/set timesync, get/set timesync.trust.
   * \returns  false if the command is not a timesync command (reply untouched)
   */
  bool handleCommand(const char* command, char* reply, ClockSource own, uint32_t now_ms);

  Prefs& getPrefs() { return _prefs; }
  /** \returns  true if 'prefs' (read from flash) is ours and sane: magic, enabled 0/1, prefix lengths */
  static bool validPrefs(const Prefs& prefs);
  int countTrusted() const;
  bool isTrusted(const uint8_t* pub_key) const;
  /** \brief  replaces the trust list from "none" or "<hex>[,<hex>...]"; false (list unchanged) on bad input */
  bool setTrustList(const char* text);
  void formatTrustList(char* reply) const;
  void formatStatus(char* reply, ClockSource own, uint32_t now_ms) const;

  // status since boot
  uint32_t applied_count;
  uint8_t last_source[4];
  int32_t last_delta;          // seconds the clock moved, + = forwards
  uint32_t last_applied_ms;    // valid when applied_count > 0

protected:
  virtual void savePrefs() { }

private:
  struct Source {
    uint8_t key[TRUST_PREFIX_MAX];
    uint32_t last_ts;
    uint32_t heard_ms;
  };
  bool checkNotReplayed(const uint8_t* pub_key, uint32_t timestamp, uint32_t now_ms);

  Prefs _prefs;
  Source _sources[MAX_SOURCES];
  uint32_t _last_daily_advert;
  bool _daily_advert_sent;
};

const char* clockSourceName(ClockSource src);

}
