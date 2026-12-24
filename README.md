# Baja Timing Gates

Wireless laser timing gates for Baja acceleration runs. Each gate is a laser pointed across the track at a receiver. When the car breaks the start beam the timer starts, and when it breaks the finish beam the timer stops. The time shows up live on your phone.

## What's in here
- `gate/`: code for the two gate ESP32s. It's the same code for both; set `GATE_ID` to 1 for start and 2 for finish.
- `base/`: code for the third ESP32. It makes the "BajaTimer" wifi hotspot and hosts the timer page.
- `make_secrets.py`: makes the random radio key and wifi password.
- `test/`: runs the real gate and base code against a fake attacker on a laptop.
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
1. Run `python3 make_secrets.py`. It writes `secrets.h` into `gate/` and `base/`. Git ignores both, so don't commit or share them.
2. Flash `gate.ino` with `GATE_ID 1` to the start gate and `GATE_ID 2` to the finish gate.
3. Flash `base.ino` to the third board.
4. Set up the gates at the start and finish lines, with lasers at the same height on both.
5. Turn everything on and aim each laser until that gate's blue LED stays solid on.
6. Join the **BajaTimer** wifi on your phone (password is `AP_PASS` in `base/secrets.h`) and open **192.168.4.1**.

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

## Security
Anyone nearby with an ESP32 could send radio messages that look like ours, so each one carries a signature made with a secret key (the first 8 bytes of an HMAC-SHA256). Boards ignore messages with a wrong signature.

A signature alone doesn't stop someone recording a real message and sending it again later. So the base picks a random session number each time it powers up, and only accepts a break that has the current number, a believable time, and is later than the last break from that gate. A gate only accepts the clock reply to the ping it just sent.

The web page's reset only works from the timer page itself, not from another site open on your phone.

Run `test/run.sh` to check this without boards. It needs a C++ compiler, plus the OpenSSL headers on Linux. The signed version compiles for the ESP32 but hasn't been tried on the real gates yet, so redo the accuracy check in the setup guide first.

What it doesn't cover:
- Messages are signed, not hidden. Someone listening can read the times.
- Nothing stops a jammer from blocking the radio, or a person from walking through the beam.
- Someone who can delay the clock replies could shift the sync by up to 15 ms.
- Anyone with the wifi password can reset the timer, and anyone holding a board can read the key off it.

## If something's off
- **Gate always shows OFFLINE after an update:** the keys don't match. Flash all three boards from the same `secrets.h` files.
- **LED is off while the laser is lined up:** flip `BEAM_PRESENT_LEVEL` in `gate.ino`. It's set to `LOW` for our receivers.
- **Gate shows OFFLINE on the phone:** check it has power and move it closer to the base.
- **Always reads BEAM OK, even when blocked:** sunlight is getting in. Put a short black tube over the receiver.
