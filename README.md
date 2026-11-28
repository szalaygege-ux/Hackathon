# 💣 Room Bomb – Smart Campus Room Assistant

Challenge 01 · Infineon · Smart Campus Room Assistant. Campus rooms frequently sit booked yet empty when reservations go unused, blocking other students from studying or meeting. **Room Bomb** ensures a reservation stays active only when someone actually shows up—combining a Flask booking and availability backend with an interactive door display, real-time noise monitoring, and automated post-session room checks.

---

## Features

* **Room Availability, Booking & Pre-Check-In ("Are you coming?")**
  * Log in once with your university username (`<username>@edu.aau.at`) to receive notifications.
  * Check live room availability and book up to **4 hours per day**, split freely; cancelled hours are immediately refunded.
  * Receive a check-in prompt **30 minutes before** a booking starts—replying **No** frees the room right away with zero penalty.
* **Fuse Countdown & Defusing Check-In**
  * When a booking begins, the door screen starts a **15-minute fuse** (sped up to **45 seconds** in demo mode).
  * Tapping **"I'm here"** before time runs out defuses the bomb with feedback based on arrival timing:
    * **On time:** 🎉 confetti, `"Defused!"`
    * **Late but in time:** 😤 `"You're late!"`
    * **Last second:** 😅 `"Phew!"`
* **No-Show Penalty & Strike System**
  * If nobody checks in before the fuse runs out, 💥 **BOOM**—the room turns green and opens up for anyone, and the booker receives a **strike**.
  * Reaching **3 strikes** blocks further bookings until the end of the semester.
* **Real-Time Noise Monitoring**
  * Continuously monitors ambient room noise levels and triggers visual warnings and backend alerts when sustained loud noise exceeds the configured threshold.
  * Supports simulated audio input for testing without physical microphone hardware.
* **Automated Camera Cleanliness & Furniture Check**
  * Captures a baseline reference frame before a session and compares a post-session frame after the room becomes idle.
  * Compensates for lighting shifts and analyzes detected changes to flag leftover trash or displaced furniture so the room isn't left messy for the next user.
* **Interactive Door Display & Sensing Hardware**
  * Displays live room status, availability, countdown timers, animations, and noise warnings directly at the room door (via the Infineon PSOC™ Edge E84 + LVGL display and/or ESP32-S3 display, microphone, and camera node).

---

## Door Screen States & Alerts

| State / Event | Screen & Behavior |
| :--- | :--- |
| **Free / Available** | 😴 Green screen, `"Free now until 14:00"`, tap to book |
| **Booking started** | 💣 Yellow screen, burning fuse + countdown |
| **5 min left** | 🔥 Orange screen, bomb shakes, faster beeps |
| **Last minute** | 🚨 Red flashing screen, beep every second |
| **No-show** | 💥 BOOM, then 👻 `"Ghost booking!"` (room freed, strike issued) |
| **Checked in on time** | 🎉 Confetti, `"Defused!"` (with late / last-second reactions when applicable) |
| **Noise / Room Check Alert** | Warns on sustained high noise levels or flags leftover trash / moved furniture after a session |

---

## Project Architecture

* **`app.py` (Python + Flask):** Enforces booking rules, availability, simulated university logins, email notifications, noise/room-check events, and strike tracking while serving:
  * `http://localhost:5000` — Student booking and room availability web interface
  * `http://localhost:5000/screen/HS 1` — Animated browser preview of the door screen
  * `GET /api/rooms/<room>/screen` — Returns current display state, text, and remaining seconds for the board
  * `POST /api/rooms/<room>/checkin` — Records an `"I'm here"` check-in to defuse the countdown
* **Door Display & Sensing Firmware:** Drives the room screen, processes `"I'm here"` check-ins, monitors ambient noise, and runs before/after camera inspection for trash and furniture displacement.

---

## Quick Start

Install Flask and launch the server (with sped-up demo timings enabled):

```bash
py -m pip install flask
$env:DEMO=1; py app.py        # demo timings: the 15-minute fuse becomes 45 seconds
Open http://localhost:5000 in your browser to view room availability and make bookings.

Log in using any sample user (anna, ben, chiara, or david) with any password.

Optional: preview a door screen directly at http://localhost:5000/screen/HS 1.

Optional Email Configuration
To send real emails instead of relying on simulated notifications, set the SMTP environment variables before starting app.py:

SMTP_HOST

SMTP_PORT

SMTP_USER

SMTP_PASS (for example, a Gmail app password)

Demo & Prototype Notes
Setting DEMO=1 speeds up timers (such as shortening the 15-minute fuse to 45 seconds) for quick testing.

University authentication, email delivery, audio/noise input, and camera/challenge signals can run in simulated mode.

All booking records, strikes, and states are stored in memory and reset whenever app.py restarts.
