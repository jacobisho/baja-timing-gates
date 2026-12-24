# Baja Acceleration Timing Gates

Two wireless laser gates and a base station. The time shows up live on your phone.

```
        START GATE (1)                                   FINISH GATE (2)
  [Laser]  ─ ─ ─ ─ ─ ─►  [Receiver+ESP32]         [Laser] ─ ─ ─ ─ ─ ─► [Receiver+ESP32]
  (5V only)    track      gate.ino, ID=1           (5V only)   track    gate.ino, ID=2
                               │                                            │
                               └──────── ESP-NOW (2.4 GHz, ~1 ms) ──────────┘
                                                   │
                                         [BASE ESP32] base.ino
                                         WiFi hotspot "BajaTimer"
                                                   │
                                         Phone → http://192.168.4.1
                                         big timer, RESET/ARM button, run history
```

## How it works

1. Press **RESET / ARM** on the phone, or the **BOOT** button on the base. The timer reads `0.000`.
2. The car breaks the start beam. Gate 1 timestamps the break in a hardware interrupt (µs resolution) and sends it to the base. The timer starts.
3. The car breaks the finish beam. Gate 2 does the same and the timer stops. The result is saved in the run history (last 50 runs, downloadable as CSV).

**Why it's accurate even though it's wireless:** the gates don't just send "now!" when the beam breaks, because radio delay would add error. Each gate syncs its clock to the base 5 times a second, using NTP‑style ping/pong and keeping the fastest round trip. When the beam breaks, the gate turns its own interrupt timestamp into base‑clock time. So radio delay and retries don't affect the result. Expected error is well under 1 ms, and the page shows each gate's sync uncertainty (`sync ±x ms`).

Each gate also has two filters:
- **Noise filter:** the beam must stay blocked for ≥1 ms to count. The timestamp is still the original edge.
- **Lockout:** after a break, the gate won't fire again until the beam has been clear for 250 ms. This stops the gaps between the wheels from triggering it again.

## Parts (what you have)

| Qty | Part | Use |
|---|---|---|
| 3 | ESP32 DevKit | 2 gates + 1 base |
| 2 sets | KY‑008 laser + laser receiver module | one set per gate |
| 5 | LM2596 buck converter | battery → 5 V for gates and lasers |
| — | Batteries (any 7–30 V: 2S/3S LiPo, 12 V SLA, drill battery), or USB power banks | |

## Wiring

### ⚠️ Set every LM2596 to 5.0 V first
Connect the battery to IN+/IN−, measure OUT+/OUT− with a multimeter, and turn the brass screw until it reads **5.0 V**. Do this before connecting anything to the output. Most of them come set to a higher voltage, which will kill an ESP32 or a laser.

### Receiver side of each gate (ESP32 + receiver)
| Receiver module | ESP32 |
|---|---|
| VCC | **3V3** (not 5V: the ESP32 inputs are 3.3 V only) |
| GND | GND |
| OUT | **GPIO 27** |

| LM2596 (5.0 V) | ESP32 |
|---|---|
| OUT+ | VIN / 5V |
| OUT− | GND |

> If the receiver acts flaky on 3.3 V, power it from 5 V instead. Then put a divider on OUT (OUT → 10 kΩ → GPIO27 → 20 kΩ → GND) so the ESP32 never sees 5 V.

### Laser side of each gate (no ESP32 needed)
The KY‑008 only needs power, so it sits alone on the far side of the track.

| KY‑008 pin | Connect to |
|---|---|
| **S** | +5 V (LM2596 OUT+, or the red wire of a USB cable from a power bank) |
| **−** | GND |
| middle | not connected |

### Base
Power it with USB, from a power bank or a laptop. A laptop also lets you log results over Serial. Nothing else connects to it.

## Flashing (Arduino IDE or arduino-cli)

1. Install the **esp32 by Espressif** board package. Choose the board **ESP32 Dev Module**.
2. Run `python3 make_secrets.py` once. It makes the radio key and the wifi password.
3. Open `gate/gate.ino`, set `#define GATE_ID 1`, and upload to the start‑gate ESP32.
4. Change it to `#define GATE_ID 2` and upload to the finish‑gate ESP32.
5. Open `base/base.ino` and upload to the third ESP32.

With arduino-cli:
```bash
arduino-cli compile --upload -p /dev/cu.usbserial-XXXX --fqbn esp32:esp32:esp32 gate
```

`protocol.h` and `auth.h` are copied into both sketch folders. If you edit one, keep both copies identical.

## Using it at the track

1. Place the gates at the start and finish lines (e.g. 150 ft / 45.72 m apart). Laser on one side, receiver box on the other, **same height on both gates**, aimed at the same part of the car (e.g. bumper height, so the tires don't block first).
2. Power everything. Connect your phone to WiFi **BajaTimer** (password: `AP_PASS` in `base/secrets.h`) and open **http://192.168.4.1**. If the phone complains "no internet", tell it to stay connected. Turning off mobile data can help.
3. Align each laser until the gate's onboard blue LED is solid ON and the page shows **BEAM OK**.
4. Enter the gate distance on the page if you want average speed (it's remembered).
5. Press **RESET / ARM** → run → read the time → press **RESET / ARM** for the next run.

### Gate LED
- **Solid ON:** laser is hitting the receiver.
- **OFF:** beam blocked or misaligned.
- **Short flicker every second:** the gate can't reach the base.

### Base LED
- **Solid:** armed.
- **Fast blink:** running.
- **Slow blink:** finished.

## Outdoor tips (important)
- **Sunlight is the #1 problem.** The receiver is non‑modulated, so bright sun can make it "see" the laser all the time. Put a **black tube** (a 3–5 cm piece of black straw, heat‑shrink, or a painted pen barrel) over the receiver so only light straight from the laser reaches it. Face the receiver away from the sun if you can.
- Mount the lasers and receivers on something rigid (tripod or stake with a 3D‑printed or wooden bracket). Over 3–5 m of track width the beam is easy to hit, but vibration will knock it out of alignment.
- Raise the ESP32s at least 0.5 m off the ground for better radio range. Put the base near the middle of the course. Expect 50–100 m line of sight with the onboard antennas.

## Checking the accuracy
The bottom of the page shows **"Last breaks: finish − start = x ms"**. This is the time between the most recent break on each gate, and it updates even when the timer isn't armed. To check the clock sync, place both receiver boxes side by side with their beams stacked vertically. Sweep a flat board edge through both beams at once. The difference should be within about ±1 ms.

## Serial output
- **Base (115200 baud):** `ARMED`, `START`, `BREAK gate=… t=…`, and `RESULT,<run>,<seconds>` lines, ready to paste into a spreadsheet. Send `r` to reset/arm.
- **Gates:** status once per second: beam, ready, synced, RTT, queued events.

## Tunables
| Setting | File | Default | Notes |
|---|---|---|---|
| `GATE_ID` | gate.ino | 1 | 1 = start, 2 = finish |
| `RX_PIN` | gate.ino | 27 | receiver OUT pin |
| `BEAM_PRESENT_LEVEL` | gate.ino | LOW | our receivers read LOW when lit; swap to HIGH if the LED shows "blocked" when aligned |
| `CONFIRM_US` | gate.ino | 1000 | minimum block length to count |
| `CLEAR_MS` | gate.ino | 250 | lockout until the beam is clear again |
| `AP_SSID` | base.ino | BajaTimer | wifi name |
| `TG_KEY` / `AP_PASS` | secrets.h | random | made by `make_secrets.py`; the key must match on all three boards |
| `TG_CHANNEL` | protocol.h | 6 | WiFi channel; must match everywhere |
| `TG_MAGIC` | protocol.h | 0xBA1B | change it if another team nearby runs this same code |

## Troubleshooting
| Symptom | Fix |
|---|---|
| Gate shows OFFLINE | Check `TG_CHANNEL` matches on all boards, both sketches use the same `protocol.h` and `secrets.h`, and the gate has power. |
| BEAM OK/BLOCKED shows the opposite of reality | Flip `BEAM_PRESENT_LEVEL`. |
| Always BEAM OK, even when blocked | Sunlight is saturating the receiver. Add a shroud tube. |
| Timer never starts | Start gate must show BEAM OK while armed. It only fires after the beam has been clear for 250 ms. |
| Phone keeps disconnecting | Turn off "switch to mobile data" / auto‑join other networks while timing. |
