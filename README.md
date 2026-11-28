# Infineon Challenge 1

A study room door display, acoustic noise monitor, and room-tidiness camera checker built for the **XIAO ESP32-S3 (Sense)** paired with the **Seeed Round Display 1.28"** (`GC9A01` 240x240 TFT + `CHSC6X` capacitive touch).

The project is organized around **3 main workflows**:
1. **Room Booking & Availability:** Syncs with `app.py` in Online Mode (or runs locally in Offline Mode) to display room availability (`sleepy`), check-in ("bomb") countdowns (`waiting`, `fuse`, `hurry`, `final`), no-show explosions (`boom`), and check-in/defuse actions via touchscreen, `BOOT` button, or Serial commands.
2. **Noise Monitoring:** When a room is in use (`in_use` or `defused`), samples 16 kHz mono PDM audio in 256-sample blocks, computes RMS levels in dBFS, displays a 5-second warning screen when smoothed audio exceeds `-20.0 dBFS` for at least `1500 ms` (with a `15000 ms` cooldown and `600 ms` quiet gap), and posts dBFS readings to the server.
3. **Camera Room Check (`inspect_room`):** Polls `/api/rooms/<room>/camera` every second, captures a `160x120` grayscale `"before"` photo when a booking starts, captures an `"after"` photo when the booking ends, compares them at `80x60` to detect new trash items (ignoring lighting shifts, thin/low-detail noise, and moved furniture), displays `"Clean - thank you! / Bye bye!"` or `"Left messy!"` (with red boxes around detected trash), and posts results to `/api/rooms/<room>/inspection` so the server can assign strikes for messy rooms.

---

## Features

* **Room Booking & Availability (`app.py` Online & Offline Modes)**
  * Polls `/api/rooms/<room>/screen` every ~750 ms in Online Mode for room state, user name, display lines, and countdown timer
  * Supports Offline Mode with Wi-Fi disabled, a local 30-second countdown (`fuse` -> `hurry` -> `boom` for 4 s -> `sleepy`), and manual step cycling
  * Handles short-tap check-in/defuse (`POST /api/rooms/<room>/checkin`) and 2-second long-press mode switching
* **PDM Noise Monitor**
  * Samples 16 kHz 16-bit mono PDM audio using `ESP_I2S` (`USE_REAL_MIC` toggleable between real mic and simulated audio)
  * Triggers a 5-second warning screen when smoothed noise exceeds `-20.0 dBFS` for `1500 ms`, respecting a `15000 ms` cooldown and `600 ms` quiet gap
  * Posts dBFS telemetry to `/api/rooms/<room>/noise`
* **Camera Clean vs. Messy Room Check**
  * Shrinks `"before"` and `"after"` `160x120` (`FRAMESIZE_QQVGA`, `PIXFORMAT_GRAYSCALE`) frames to `80x60`
  * Matches `"after"` brightness to `"before"` mean brightness so lighting changes do not count as changes
  * Thresholds pixel differences (`DIFF_THRESHOLD = 28`) and groups changed pixels into blobs (up to `MAX_BLOBS = 40`)
  * Marks blobs with area `>= 30` (`FURNITURE_MIN_AREA`) as moved furniture (ignored), considers blobs with area `>= 4` (`TRASH_MIN_AREA`) as candidate trash, filters out thin blobs or blobs within `3` pixels (`NEAR_FURNITURE`) of moved furniture, and checks for increased edge energy (`EDGE_RATIO = 1.25f`)
  * Flags the room as **messy** when `trash_items >= 2` (`MESSY_MIN_ITEMS`), posts to `/api/rooms/<room>/inspection`, and displays strikes returned by the server (`user`, `strikes`, `max_strikes`)
* **Serial & Touch/Button Controls**
  * Supports interactive testing and mode/status control over Serial and physical inputs

---

## Hardware & Pinout

| Component / Signal | Pin / Address | Notes |
| :--- | :--- | :--- |
| **MCU** | Seeed XIAO ESP32-S3 (Sense) | |
| **Display** | Seeed Round Display 1.28" (`GC9A01`) | 240x240, SPI2 (`SCLK=7`, `MOSI=9`, `MISO=8`, `DC=4`, `CS=2`, `RST=-1`), `GPIO43` set `HIGH` in `setup()` |
| **Touch Controller** | `CHSC6X` over I2C (`0x2E`) | `SDA=GPIO5`, `SCL=GPIO6`, `INT=GPIO1` (polled at 50 Hz) |
| **BOOT Button** | `GPIO0` | Active-low (`INPUT_PULLUP`) |
| **PDM Microphone** | `CLK=GPIO42`, `DATA=GPIO41` | `16000 Hz`, 16-bit mono (`ESP_I2S`); toggleable via `USE_REAL_MIC` (`1` = real mic, `0` = simulated) |
| **Camera Module** | XIAO ESP32-S3 Sense DVP bus | `D0=15`, `D1=17`, `D2=18`, `D3=16`, `D4=14`, `D5=12`, `D6=11`, `D7=48`, `XCLK=10`, `PCLK=13`, `VSYNC=38`, `HREF=47`, `SDA=40`, `SCL=39`, `20 MHz` XCLK |

---

## Setup & Configuration

### 1. Libraries Required
Install these in the Arduino IDE Library Manager:
* `ArduinoJson`
* `M5GFX` (which provides `lgfx::LGFX_Device`, `lgfx::Panel_GC9A01`, and FreeSans fonts)
* `HTTPClient`, `WiFi`, `WiFiClientSecure`, and `Wire` (included with the ESP32 Arduino core)
* `ESP_I2S` (included with the ESP32 Arduino core when `USE_REAL_MIC` is `1`)
* `esp_camera` (included with the ESP32 Arduino core for clean/messy room camera checks)

### 2. Bitmap Arrays
Before compiling the display/noise sketch, populate the `happy_face[9400]` (`94x100` RGB565) and `sad_face[8170]` (`95x86` RGB565) arrays in the `Bitmaps` section—they are currently empty placeholders (`{ }`).

### 3. Server & Room Settings
Update your server URL and room identifiers in the sketch (Wi-Fi credentials are omitted here and should be configured locally):

```cpp
const char* SERVER_URL   = "[http://straw-street-unbraided.ngrok-free.dev](http://straw-street-unbraided.ngrok-free.dev)"; // IP or URL running app.py
const char* ROOM_NAME    = "Study Room 3";                                // e.g., "HS 1", "HS 2", "Study Room 1", or "Study Room 3"
bool        startOffline = false;                                         // true to boot directly into offline mode
