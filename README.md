# meshcore-timesync

Clock sync for MeshCore repeaters, shared by MeshCoreTel and MoeCore.

A repeater whose clock comes from NTP or GPS sets bit `0x0001` in feat1 of its own advert. The bit costs the sender 2 bytes of its advert name. Repeaters running this library that hear such an advert zero-hop set their clock from its timestamp. The timestamp is signed by the sender, so a relay can't change it. No new packet types, no extra airtime.

A neighbour's advert is taken when all of these hold:

- timesync is on, and this node has no NTP/GPS of its own (its own source always wins);
- the advert was heard zero-hop: not flood, not relayed, not shared from the app (`Share` sends a stored advert with transport codes `{0, 0}`);
- the sender is a repeater with the feat1 bit, and is on the trust list (an empty list trusts any such repeater);
- the timestamp is in 2025..2050 and newer than the last advert from that source (a replayed old advert is ignored);
- it differs from our clock by more than 10 s.

The clock then moves forwards or backwards. Unlike `clock sync`, it may go back, so a clock stuck in the future returns.

Known limit: if a source's own clock ran ahead (bad NTP answer, GPS date before a fix) and was then corrected back, its newer adverts look like replays, and this node ignores that source until the source's time passes the remembered one. Other sources still work; a reboot of this node forgets the remembered times. Left as is, since it is rare; a fix would be to forget a source after a day.

Known limit: with an empty trust list any device in range can make itself a source (a new key and an advert with the flag), so it can move the clock anywhere in 2025..2050. Fill the trust list where that matters.

Known limit: the replay check remembers the last 8 sources in RAM only. After a reboot, or when 8 other sources have pushed a source out, an old recorded advert of that source is taken once.

Known limit: MeshCore's `getCurrentTimeUnique()` (ACKs, CLI and login replies) never goes back by itself. After a backward step its timestamps stay ahead of the clock and count up from the old value until the node reboots.

A source with `advert.interval 0` sends no periodic zero-hop adverts, so `dailyAdvertDue()` asks the firmware for one a day, and no more often when the conditions come and go.

## Plugging it in

```ini
lib_deps =
  https://git.moe.engineer/meshcore-dev/meshcore-timesync.git#v1.0.1
```

The library includes MeshCore's core headers (`Packet.h`, `MeshCore.h`, `helpers/...`) from the firmware's `src` (`-I$PROJECT_SRC_DIR`).

```cpp
#include <timesync/FSTimeSync.h>

timesync::FSTimeSync time_sync;
// own: CLOCK_NTP / CLOCK_GPS while that source is synced, else CLOCK_NONE

// begin():             time_sync.begin(fs);
// createSelfAdvert():  builder.setFeat1(time_sync.advertFeat1(own));
// onAdvertRecv():      if (time_sync.onAdvert(pkt, id.pub_key, timestamp, app_data, app_data_len,
//                                             rtc, own, millis) == timesync::APPLIED) { log it }
// loop():              if (time_sync.dailyAdvertDue(millis, own, advert_interval > 0)) send a zero-hop advert
// CLI:                 else if (time_sync.handleCommand(command, reply, own, millis)) { }
```

## CLI

| command | |
|---|---|
| `timesync` | status: on/off, own clock source, trust list size, last adjustment (source prefix, seconds moved, how long ago), count |
| `get timesync` / `set timesync on\|off` | receive the time and flag own adverts; on by default |
| `get timesync.trust` | trusted sources, or `none` |
| `set timesync.trust <hex>[,<hex>...]` | up to 8 public key prefixes of 8–16 hex chars (a whole 64-char key keeps its first 16) |
| `set timesync.trust none` | trust any repeater with the flag |

## Files

`/timesync_prefs` holds the `Prefs` struct (magic `TSY1`). A missing or damaged file means the defaults: on, trust any.

## Tests

```sh
test/fetch-meshcore.sh          # MeshCore core sources into .meshcore (MESHCORE_REF, default repeater-v1.19.0)
pio test -e native
```
