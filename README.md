# meshcore-timesync

Clock sync for MeshCore repeaters, room servers and sensors. A fork of [meshcore-timesync](https://git.moe.engineer/meshcore-dev/meshcore-timesync) (MIT) that adds relaying, requires trust, and can take time from an NTP server or a serial clock.

A node whose clock can be followed sets bit `0x0001` in feat1 of its own advert, with its stratum (hops from the time source) in bits 8-11. Nodes running this library that hear such an advert zero-hop, from a key they trust, set their clock from its timestamp. The advert is signed by the sender. No new packet types.

| Role | Setup | Flags its adverts |
|---|---|---|
| **Source** | has GPS or NTP, or is fed with `set timesync.time` | yes, stratum 1 |
| **Relay** | `set timesync.relay on` and a trust list | while it has heard a trusted source in the last 3 hours, stratum + 1 |
| **Listener** | a trust list (the default role) | no |

A neighbour's advert is taken when all of these hold:

- timesync is on, and this node has no GPS, NTP or feed of its own (its own source always wins);
- the advert was heard zero-hop: not flood, not relayed, not shared from the app;
- the sender is a repeater, room server or sensor with the feat1 bit, and is on the trust list;
- while this node is synced, the sender's stratum is lower than its own, so two relays can't keep each other going;
- the sender's stratum is below 8;
- the timestamp is in 2025..2050 and newer than the last advert from that source.

The clock is moved, forwards or backwards, when it differs by more than 2 s. Accuracy is whole seconds: expect an error of a second or two per hop (not yet measured on radios).

## Setup

On the source (skip the second line if it has GPS):

```
set timesync on
set timesync.time 1767225600
```

On each relay, trusting the node one hop closer to the source:

```
set timesync.trust <that node's public key>
set timesync.relay on
```

On each listener, the same `set timesync.trust` without the relay line. A node that passes time on sends a zero-hop advert a few seconds after first hearing its source, then every `timesync.interval` minutes (default 60).

## Feeding a source from NTP or a serial clock

```sh
pip install pyserial
tools/timesync_feed.py --node /dev/cu.usbserial-0001 --ntp 192.168.1.5
tools/timesync_feed.py --node /dev/cu.usbserial-0001 --clock-port /dev/cu.usbserial-FTDI --clock-baud 9600
```

The tool sends the time every 15 minutes. If it stops, the node stops flagging after an hour.

Any clock or GPS receiver that sends NMEA over serial will do. The default sentence is RMC, which is used only while its status is `A` (receiver locked). ZDA (`--format zda`) has no lock flag, so prefer RMC. Set `--clock-baud` to match the device, and use a USB adapter for its signal level (RS-232 or TTL). To find how late in the second the line starts, run `--clock-port PORT --calibrate-ntp HOST` and pass the result as `--line-offset-ms`.

## Known limits

- A compromised relay can feed any time to the nodes that trust it. There is no second-source confirmation.
- A trust entry shorter than a whole key is matched on 4-8 bytes. Give the whole key where it matters; 8 bytes of it are kept.
- If a source's clock ran ahead and was corrected back, its newer adverts look like replays and are ignored until its time passes the remembered one, or this node reboots.
- The replay check remembers the last 8 sources in RAM only. After a reboot an old recorded advert of a source is taken once.
- MeshCore's `getCurrentTimeUnique()` (ACKs, CLI and login replies) never goes back by itself until the node reboots.
- Companion radios are not supported.

## Plugging it in

```ini
lib_deps =
  https://github.com/drmessano/meshcore-timesync.git#v1.1.0
```

The library includes MeshCore's core headers (`Packet.h`, `MeshCore.h`, `helpers/...`) from the firmware's `src` (`-I$PROJECT_SRC_DIR`).

```cpp
#include <timesync/FSTimeSync.h>

timesync::FSTimeSync time_sync;
// own: CLOCK_NTP / CLOCK_GPS while that source is synced, else CLOCK_NONE (the feed is tracked by the library)

// begin():             time_sync.begin(fs);
// createSelfAdvert():  builder.setFeat1(time_sync.advertFeat1(own, millis));
// onAdvertRecv():      if (time_sync.onAdvert(pkt, id.pub_key, timestamp, app_data, app_data_len,
//                                             rtc, own, millis) == timesync::APPLIED) { log it }
// loop():              if (time_sync.advertDue(millis, own, random_ms)) send a zero-hop advert
// CLI:                 else if (time_sync.handleCommand(command, reply, rtc, own, millis)) { }
```

## CLI

| command | |
|---|---|
| `timesync` | status: on/off, relay, own clock source, trust count, stratum, interval, last adjustment, count |
| `get timesync` / `set timesync on\|off` | receive the time and flag own adverts; on by default |
| `get timesync.relay` / `set timesync.relay on\|off` | pass a received time on; off by default |
| `get timesync.interval` / `set timesync.interval <10-120>` | minutes between adverts while passing time on; 60 by default |
| `get timesync.trust` | trusted keys, or `none` |
| `set timesync.trust <hex>[,<hex>...]` | up to 8 public key prefixes of 8-16 hex chars, or whole 64-char keys |
| `set timesync.trust none` | trust nobody (the default) |
| `set timesync.time <unix seconds>` | set the clock and act as a source for one hour; refused while GPS or NTP has the clock |

## Files

`/timesync_prefs` holds the `Prefs` struct (magic `TSY1`). A missing or damaged file means the defaults: on, no relay, trust nobody. A 1.0 file is read as is.

## Tests

```sh
test/fetch-meshcore.sh          # MeshCore core sources into .meshcore (MESHCORE_REF, default repeater-v1.19.0)
pio test -e native
```
