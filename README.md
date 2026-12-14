# Baja Timing Gates

Wireless laser timing gates for Baja acceleration runs. Each gate is a laser pointed across the track at a receiver. When the car breaks the start beam the timer starts, and when it breaks the finish beam the timer stops. The time shows up live on your phone.

<!-- TODO: photo of a gate on the track + screenshot of the phone page -->

## How it works

```mermaid
flowchart LR
    subgraph Start["Start gate (ESP32)"]
        L1["KY-008 receiver"] -->|GPIO interrupt\ntimestamp µs| G1["clock offset\n(min-RTT filter)"]
    end
    subgraph Finish["Finish gate (ESP32)"]
        L2["KY-008 receiver"] -->|GPIO interrupt\ntimestamp µs| G2["clock offset\n(min-RTT filter)"]
    end
    G1 <-->|"ESP-NOW\nSYNC_REQ / SYNC_RESP"| B
    G2 <-->|"ESP-NOW\nSYNC_REQ / SYNC_RESP"| B
    G1 -->|"EVENT(seq, t_base)\nresent until ACK"| B
    G2 -->|"EVENT(seq, t_base)\nresent until ACK"| B
    B["Base ESP32\nreference clock\nrun logic"] -->|"Wi-Fi AP + web page\n192.168.4.1"| P["Phone"]
```

The tricky part is that the start and finish timestamps come from **two different boards with two different clocks**. The design choices:

- **Clock sync over ESP-NOW, NTP style.** Each gate keeps pinging the base, which records when the ping arrived and when it replied. From those four timestamps the gate works out `offset = ((t1 − t0) + (t2 − t3)) / 2`. It keeps the last few samples and trusts the one with the **shortest round trip**, because radio delay makes slow replies inaccurate. Replies over 30 ms are thrown out.
- **Timestamp in the interrupt, not the loop.** The beam break is stamped with `esp_timer_get_time()` inside the GPIO interrupt, then converted to base time. Radio latency doesn't affect the measured time.
- **Reliable delivery on a lossy radio.** Events carry a sequence number and are resent until the base sends an ACK. The base drops duplicates by sequence number.
- **Status on the phone.** Each gate reports whether its beam is aligned, whether it's synced, and its sync quality (RTT), so problems show up before a run.

## What I learned

<!-- Your words. Prompts: -->
- _How accurate is the sync in practice (RTT/offset jitter), and how did you measure it?_
- _Why ESP-NOW instead of Wi-Fi/UDP for the gate links?_
- _Field problems: sunlight on the receivers, laser alignment, power. And the fixes._
- _What you'd change: GPS PPS for sync? A sunlight-proof modulated beam?_

## What's in here
- `gate/`: code for the two gate ESP32s. It's the same code for both; set `GATE_ID` to 1 for start and 2 for finish.
- `base/`: code for the third ESP32. It makes the "BajaTimer" wifi hotspot and hosts the timer page.
- `SETUP_GUIDE.md`: the long version, with wiring tables, tips and troubleshooting.

## Parts
- 3× ESP32
- 2× KY-008 laser + receiver sets
- LM2596 buck converters, set to **5.0 V** with a multimeter *before* connecting anything
- Batteries (DeWalt 20V packs with an adapter work well) or USB power banks

## Wiring
- **Receiver → gate ESP32:** VCC → 3V3, GND → GND, signal → GPIO 27. Go by the labels printed on the board.
- **Laser:** S → 5 V, − → GND, middle pin unused. It only needs power and sits on the other side of the track.
- **Gate ESP32 power:** LM2596 5 V → VIN, GND → GND.
- **Base:** just USB power.

## Setup
1. Flash `gate.ino` with `GATE_ID 1` to the start gate and `GATE_ID 2` to the finish gate.
2. Flash `base.ino` to the third board.
3. Set up the gates at the start and finish lines, with lasers at the same height on both.
4. Turn everything on and aim each laser until that gate's blue LED stays solid on.
5. Join the **BajaTimer** wifi on your phone (password is `AP_PASS` in `base.ino`) and open **192.168.4.1**.

## Running it
- Hit **RESET / ARM**. The timer shows 0.000.
- Car breaks the start beam and the timer starts. Car breaks the finish beam and it stops.
- The time gets saved to the run list. Hit RESET / ARM again for the next run.
- Enter the gate distance on the page to get average speed, and use **Download CSV** to save your runs.

## If something's off
- **LED is off while the laser is lined up:** flip `BEAM_PRESENT_LEVEL` in `gate.ino`. It's set to `LOW` for our receivers.
- **Gate shows OFFLINE on the phone:** check it has power and move it closer to the base.
- **Always reads BEAM OK, even when blocked:** sunlight is getting in. Put a short black tube over the receiver.
