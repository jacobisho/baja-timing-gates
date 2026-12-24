# Baja Timing Gates

Wireless laser timing gates for Baja acceleration runs. Each gate is a laser pointed across the track at a receiver. When the car breaks the start beam the timer starts, and when it breaks the finish beam the timer stops. The time shows up live on your phone.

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

## Clock sync and resends
Each gate pings the base every 200 ms. The gate notes when it sent the ping (`t0`), the base notes when it got it (`t1`) and when it replied (`t2`), and the gate notes when the reply arrived (`t3`). Then:

- round trip = `(t3 - t0) - (t2 - t1)`
- offset (base clock minus gate clock) = `((t1 - t0) + (t2 - t3)) / 2`

Replies with a round trip over 30 ms are thrown out. The gate keeps the last 16 samples and uses the offset from the one with the shortest round trip.

When a beam breaks, the gate saves the time on its own clock and gives the break a sequence number. Once synced, it adds the offset and sends the result, repeating every 25 ms until the base sends back an ACK with that number. The base ACKs every copy it receives but only counts a number the first time, so a lost ACK doesn't count a break twice. A gate gives up on a break after 10 s.

## If something's off
- **LED is off while the laser is lined up:** flip `BEAM_PRESENT_LEVEL` in `gate.ino`. It's set to `LOW` for our receivers.
- **Gate shows OFFLINE on the phone:** check it has power and move it closer to the base.
- **Always reads BEAM OK, even when blocked:** sunlight is getting in. Put a short black tube over the receiver.
