#include "TimeSync.h"
#include <Utils.h>
#include <helpers/AdvertDataHelpers.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace timesync {

const char* clockSourceName(ClockSource src) {
  switch (src) {
    case CLOCK_NTP: return "ntp";
    case CLOCK_GPS: return "gps";
    default:        return "none";
  }
}

TimeSync::TimeSync() {
  reset();
}

void TimeSync::reset() {
  memset(&_prefs, 0, sizeof(_prefs));
  _prefs.magic = TIMESYNC_PREFS_MAGIC;
  _prefs.enabled = 1;
  memset(_sources, 0, sizeof(_sources));
  applied_count = 0;
  memset(last_source, 0, sizeof(last_source));
  last_delta = 0;
  last_applied_ms = 0;
  _last_daily_advert = 0;
  _daily_advert_sent = false;
}

bool TimeSync::validPrefs(const Prefs& prefs) {
  if (prefs.magic != TIMESYNC_PREFS_MAGIC || prefs.enabled > 1) return false;
  for (int i = 0; i < MAX_TRUSTED; i++) {
    uint8_t len = prefs.trusted[i].len;
    if (len != 0 && (len < TRUST_PREFIX_MIN || len > TRUST_PREFIX_MAX)) return false;
  }
  return true;
}

uint16_t TimeSync::advertFeat1(ClockSource own) const {
  return (_prefs.enabled && own != CLOCK_NONE) ? FEAT1_AUTH : 0;
}

int TimeSync::countTrusted() const {
  int n = 0;
  for (int i = 0; i < MAX_TRUSTED; i++) {
    if (_prefs.trusted[i].len > 0) n++;
  }
  return n;
}

bool TimeSync::isTrusted(const uint8_t* pub_key) const {
  if (countTrusted() == 0) return true;   // empty list: any repeater with the flag
  for (int i = 0; i < MAX_TRUSTED; i++) {
    const TrustEntry& e = _prefs.trusted[i];
    if (e.len > 0 && memcmp(pub_key, e.prefix, e.len) == 0) return true;
  }
  return false;
}

// A source's adverts carry increasing timestamps: an older or repeated one is a replay (an old advert
// sent again, which the signature doesn't stop). Remembered in RAM only, the oldest source makes room.
// Known limit, left as is (rare): a source whose own clock ran ahead and was then corrected back looks
// like a replay and is ignored until its time passes the remembered one; a reboot of this node clears it.
bool TimeSync::checkNotReplayed(const uint8_t* pub_key, uint32_t timestamp, uint32_t now_ms) {
  Source* slot = NULL;
  for (int i = 0; i < MAX_SOURCES; i++) {
    if (_sources[i].last_ts != 0 && memcmp(_sources[i].key, pub_key, TRUST_PREFIX_MAX) == 0) {
      slot = &_sources[i];
      break;
    }
  }
  if (slot) {
    if (timestamp <= slot->last_ts) return false;
  } else {
    slot = &_sources[0];
    for (int i = 0; i < MAX_SOURCES; i++) {
      if (_sources[i].last_ts == 0) { slot = &_sources[i]; break; }
      if ((int32_t)(_sources[i].heard_ms - slot->heard_ms) < 0) slot = &_sources[i];
    }
    memcpy(slot->key, pub_key, TRUST_PREFIX_MAX);
  }
  slot->last_ts = timestamp;
  slot->heard_ms = now_ms;
  return true;
}

Verdict TimeSync::onAdvert(const mesh::Packet* packet, const uint8_t* pub_key, uint32_t timestamp,
                           const uint8_t* app_data, size_t app_data_len, mesh::RTCClock& rtc,
                           ClockSource own, uint32_t now_ms) {
  if (!_prefs.enabled) return SKIP_OFF;
  if (own != CLOCK_NONE) return SKIP_OWN_CLOCK;   // NTP/GPS beats any neighbour

  // zero-hop only: the timestamp is then one airtime old. 'Share' in the app sends a stored advert
  // zero-hop with transport codes { 0, 0 }.
  bool shared = packet->hasTransportCodes() && packet->transport_codes[0] == 0 && packet->transport_codes[1] == 0;
  if (packet->isRouteFlood() || packet->getPathHashCount() != 0 || shared) return SKIP_NOT_ZERO_HOP;

  AdvertDataParser parser(app_data, app_data_len);
  if (!parser.isValid() || parser.getType() != ADV_TYPE_REPEATER || (parser.getFeat1() & FEAT1_AUTH) == 0) {
    return SKIP_NOT_SOURCE;
  }
  if (!isTrusted(pub_key)) return SKIP_UNTRUSTED;
  if (timestamp < MIN_EPOCH || timestamp >= MAX_EPOCH) return SKIP_BAD_TIME;
  if (!checkNotReplayed(pub_key, timestamp, now_ms)) return SKIP_REPLAY;

  uint32_t local = rtc.getCurrentTime();
  uint32_t diff = timestamp > local ? timestamp - local : local - timestamp;
  if (diff <= MIN_STEP_SECS) return SKIP_CLOSE;

  rtc.setCurrentTime(timestamp);   // backwards too: a clock in the future must come back
  int32_t moved = diff > (uint32_t)INT32_MAX ? INT32_MAX : (int32_t)diff;
  last_delta = timestamp > local ? moved : -moved;
  memcpy(last_source, pub_key, sizeof(last_source));
  last_applied_ms = now_ms;
  applied_count++;
  return APPLIED;
}

// At most one a day, however often the conditions drop out and come back (a GPS fix that comes and
// goes): the first one goes out at once only if a day has passed since the last.
bool TimeSync::dailyAdvertDue(uint32_t now_ms, ClockSource own, bool periodic_adverts) {
  bool day_passed = !_daily_advert_sent || now_ms - _last_daily_advert >= DAILY_ADVERT_MS;
  if (!_prefs.enabled || own == CLOCK_NONE || periodic_adverts) {
    if (day_passed) _daily_advert_sent = false;   // forget it before millis() wraps past it
    return false;
  }
  if (!day_passed) return false;
  _daily_advert_sent = true;
  _last_daily_advert = now_ms;
  return true;
}

bool TimeSync::setTrustList(const char* text) {
  TrustEntry list[MAX_TRUSTED];
  memset(list, 0, sizeof(list));
  if (strcmp(text, "none") != 0) {
    int n = 0;
    const char* sp = text;
    while (true) {
      const char* end = strchr(sp, ',');
      int len = end ? (int)(end - sp) : (int)strlen(sp);
      // 8-16 hex chars, or a whole public key (64), of which the first 8 bytes are kept
      if (n >= MAX_TRUSTED || len % 2 != 0 || len < TRUST_PREFIX_MIN * 2
          || (len > TRUST_PREFIX_MAX * 2 && len != PUB_KEY_SIZE * 2)) {
        return false;
      }
      for (int i = 0; i < len; i++) {
        char c = sp[i];
        bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!hex) return false;
      }
      int bytes = len / 2 > TRUST_PREFIX_MAX ? TRUST_PREFIX_MAX : len / 2;
      char part[TRUST_PREFIX_MAX * 2 + 1];
      memcpy(part, sp, bytes * 2);
      part[bytes * 2] = 0;
      mesh::Utils::fromHex(list[n].prefix, bytes, part);
      list[n].len = bytes;
      n++;
      if (!end) break;
      sp = end + 1;
    }
  }
  memcpy(_prefs.trusted, list, sizeof(list));
  return true;
}

void TimeSync::formatTrustList(char* reply) const {
  char* dp = reply;
  dp += sprintf(dp, "> ");
  int shown = 0;
  for (int i = 0; i < MAX_TRUSTED; i++) {
    const TrustEntry& e = _prefs.trusted[i];
    if (e.len == 0) continue;
    if (shown++ > 0) *dp++ = ',';
    mesh::Utils::toHex(dp, e.prefix, e.len);
    dp += e.len * 2;
  }
  if (shown == 0) strcpy(dp, "none");
}

// TimeSync: on, own clock: none, trust: any
// Last: 1A2B3C4D -125s, 340s ago
// Adj: 3
void TimeSync::formatStatus(char* reply, ClockSource own, uint32_t now_ms) const {
  int n = countTrusted();
  char trust[8];
  if (n == 0) strcpy(trust, "any"); else sprintf(trust, "%d", n);
  int len = sprintf(reply, "TimeSync: %s, own clock: %s, trust: %s\n", _prefs.enabled ? "on" : "off",
                    clockSourceName(own), trust);
  if (applied_count == 0) {
    len += sprintf(&reply[len], "Last: -none-\n");
  } else {
    char hex[9];
    mesh::Utils::toHex(hex, last_source, sizeof(last_source));
    len += sprintf(&reply[len], "Last: %s %+lds, %lus ago\n", hex, (long)last_delta,
                   (unsigned long)((now_ms - last_applied_ms) / 1000));
  }
  sprintf(&reply[len], "Adj: %lu", (unsigned long)applied_count);
}

bool TimeSync::handleCommand(const char* command, char* reply, ClockSource own, uint32_t now_ms) {
  if (strcmp(command, "timesync") == 0) {
    formatStatus(reply, own, now_ms);
  } else if (strcmp(command, "get timesync") == 0) {
    sprintf(reply, "> %s", _prefs.enabled ? "on" : "off");
  } else if (strcmp(command, "set timesync on") == 0 || strcmp(command, "set timesync off") == 0) {
    _prefs.enabled = command[14] == 'n' ? 1 : 0;
    savePrefs();
    strcpy(reply, "OK");
  } else if (memcmp(command, "set timesync ", 13) == 0) {
    strcpy(reply, "Err - use on|off");
  } else if (strcmp(command, "get timesync.trust") == 0) {
    formatTrustList(reply);
  } else if (memcmp(command, "set timesync.trust ", 19) == 0) {
    if (setTrustList(&command[19])) {
      savePrefs();
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Err - use none or <hex>[,<hex>...]: up to 8 key prefixes of 8-16 hex chars");
    }
  } else {
    return false;
  }
  return true;
}

}
