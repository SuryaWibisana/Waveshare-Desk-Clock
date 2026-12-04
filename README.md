# ESP32 Desk Clock: Waveshare ESP32-S3-Touch-LCD-1.54

An NTP-synced desk clock with a weather page, spoken time announcements, a battery status bar and a web dashboard.
Built for ESP-IDF 5.5.x with LVGL 9.

## Pages (swipe or MINUS/PLUS)
Default order: **Quick settings ← Clock → Weather → World & events → Radio → Timer → Network → Sensors.**
The order, which pages are shown and the start page can be changed in the dashboard (**Pages**). The clock page is always shown.

## What's new (v1.9 – v1.14)
- **Rotation on the clock (v1.14.2):** Quick settings → Advanced settings → Rotation and **Calibrate upright**, plus a Click sound on/off switch.
- **Smoother screen & update lock (v1.14.1):** faster firmware build, no more stutter when swiping. A full-screen progress bar locks the clock while an update installs. Tests, updates, calibration and factory reset now live in **Quick settings → Advanced settings**.
- **On-screen tutorial (v1.14):** 8 short steps that show the buttons, pages, volume and the dashboard, with "try it" steps. Shows once after the update; replay it from Quick settings → Tutorial.
- **Volume from the side buttons (v1.13):** hold LEFT for quieter, RIGHT for louder (the radio volume while the radio plays). The level shows big on screen. Three quick beeps mean you're at the maximum. The speaker is capped at 80 % so it doesn't crackle (v1.12.1).
- **Smooth seconds (v1.11):** a sweeping second hand on the analog face, and an optional seconds ring around the digital faces.
- **Updates from quick settings (v1.11):** Quick settings → Advanced settings → **Check for updates** → **Install update vX.Y.Z**. The dashboard can also check GitHub and install with one tap (v1.9).
- **Timers on the clock face (v1.12):** a running timer or kitchen timer shows its countdown on the clock page. The timer buttons are bigger, and taps give a short click (silent at night, can be turned off).
- **Voice packs straight to the microSD (v1.9.1):** dashboard → Time announcement → **Get voices from GitHub**. Up to 13 packs: US/UK English, Czech and Indonesian (v1.10).
- **Morning briefing** after you stop an alarm: weather, rain and your next event (v1.9).
- **Settings backup & restore** without Wi-Fi or dashboard passwords, and a tidier dashboard in 7 sections (v1.9.3).
- **Battery time left** on battery, with a countdown in the dashboard (v1.10.3).
- **Browser emulator:** try the screens without the hardware, on the project's GitHub Pages.

## Features
- **Clock page** with three faces: **Digital**, **Analog** and **Big digits**. Time comes from the internet (NTP) and handles timezones and DST. The date defaults to day.month.year.
- **Quick settings page** (left of the clock): brightness, volume (beeps when you let go), mute announcements, night mode on/off, and clock face.
- **Alarms:** 4 alarms, each with its own weekdays (or once only). Sound is chime + voice, or `alarm.wav` from microSD. Snooze is 9 min (MINUS/PLUS or the on-screen button). Stop with PWR or the on-screen button. Alarms stop by themselves after 10 min.
- **Timer / stopwatch page** with big ±1 min / +5 min buttons. The clock beeps and jumps to the timer when time's up.
- **Rain warning** on the clock page, e.g. "Rain in ~20 min" (Open-Meteo 15-minute forecast).
- **Night mode** works from fixed hours, or from **sunset to sunrise** at your weather location.
- **Battery care:** a low-battery warning, a "Battery full" note, and half brightness on battery (optional).
- **Face-down = screen off** (motion sensor). Pick the clock up and the screen comes back on.
- **Firmware update in the browser (OTA)** that keeps your settings.
- **Red night face:** during night mode the clock shows dim red big digits.
- **Sunrise light:** the screen glows from deep red through orange to warm white in the 10–30 min before an alarm.
- **Hourly forecast:** scroll down on the weather page for the next 12 hours.
- **MP3 sounds from microSD:** `chime.mp3`, `alarm.mp3`, or any file in a `sounds/` folder, chosen per alarm.
- **Settings backup/restore** and an **optional dashboard password** (user `admin`).
- **Weather page:** a large icon, the temperature, the condition, high/low, humidity and wind, plus a 3-day forecast. Data comes from Open-Meteo, which is free and needs no API key, and it updates every 15 minutes.
- **Swipe** left/right between pages, or use the **MINUS / PLUS** buttons.
- **Status bar** at the top, at the bottom, or hidden. It shows Wi-Fi state, battery % and a battery icon, plus a ⚡ charging indicator. On the weather page it also shows a small clock.
- **Time announcements:** a chime and/or an English voice saying, e.g., "It's three fifteen PM".
  - Intervals: off, every 5 / 10 / 15 / 30 min, at :45 past each hour, or hourly.
  - Also adjustable: volume, quiet hours, and a test button.
- **Network page** (third page): SSID, signal strength, IP, web address, last time sync, battery voltage, microSD and uptime. The status bar shows Wi-Fi signal as 1–4 bars.
- **Auto-rotate** with the built-in QMI8658 motion sensor. You can also pick a fixed 0/90/180/270° rotation.
- **Custom chime:** put `chime.wav` on a microSD card to replace the built-in chime.
- **Web dashboard** at `http://deskclock.local` or the device IP, for every setting.
- A **setup hotspot** opens when no Wi-Fi is configured. **Quick settings → Wi-Fi setup** shows a QR code: scan it with the phone camera to join the hotspot, and the phone opens the setup page by itself (captive portal).
- **Quick settings → Shut down** (tap twice) and **Factory reset** (tap 3 times).
- **Quick settings → Advanced settings → Touch calibration** if taps land beside buttons.
- **Voices (v1.8):** pick the voice in the dashboard. Voice packs (US/UK, female/male) are on the "Voice packs" release: copy them to `voices/` on the microSD card.
- **v1.7:** radio song titles, sleep sounds (rain / sea / white noise), air quality & pollen, skip next alarm, no alarms on Hungarian holidays, shake to stop, sun & moon, 4 kitchen timers.
- **Device log** in the dashboard: starts, crashes (with a crash report), rollbacks, Wi-Fi and every warning.
- **Remembers the time** (v1.5): after a restart the time is exact straight away. After a power-off it shows an estimate in amber ("Time not synced yet") until the internet time arrives. Alarms and announcements wait for a trusted time.
- **Internet radio** (v1.5): Radio page with station ◀ ▶, Play/Stop, volume and a 15/30/60 min sleep timer. 4 stations editable in the dashboard (MP3 streams). A station can also be an alarm sound (falls back to the chime).
- **World & events page** (v1.5): 3 world clocks and up to 6 countdowns (one-time or yearly). The nearest event shows on the clock page.
- **Weather warnings** (v1.5): frost, wind gusts, storms, heavy rain, snow and heat for today/tomorrow, with adjustable limits. They take turns with the rain note, the radio and the next event on the clock page.
- **Gentle alarms, spoken weather, battery screen timeout and battery time estimate** (v1.5).

## Hardware notes
- **Speaker:** connect a small speaker (about 1 W, 4–8 Ω) to the MX1.25 speaker connector.
- **Battery:** a 3.7 V Li-ion cell on the MX1.25 battery connector. GPIO2 keeps the board powered and is set high at boot.

## Download ready-made firmware (no build needed)
GitHub builds the firmware automatically on every change (see the **Actions** tab).
Open **Releases → "Latest build"** and download:
- `desk_clock_vX.Y.Z_ota.bin`: install it from the dashboard (**Firmware update**). Settings are kept.
- `desk_clock_vX.Y.Z_merged.bin`: USB flash at address 0x0, for a new board or to get the newest flash layout (for example the crash-report area). **Erases the settings.**
- `desk_clock_vX.Y.Z.elf`: only needed to read crash reports.

These builds contain no Wi-Fi password: after a USB flash, join the clock with **Quick settings → Wi-Fi setup** (QR code).

## Build & flash yourself (VS Code + ESP-IDF extension)
1. Open this folder in VS Code.
2. Run **ESP-IDF: Set Espressif Device Target** → `esp32s3` (the status bar must show esp32s3).
3. Run **ESP-IDF: Build, Flash and Monitor**.

The first build downloads LVGL, esp_lvgl_port, the CST816 touch driver, mDNS and esp_codec_dev from the component registry.

From the command line:
```
idf.py set-target esp32s3
idf.py build flash monitor
```
After pulling a version that changed `sdkconfig.defaults`, delete `sdkconfig` once so the new options are picked up.

If you get errors like `GPIO_NUM_45 undeclared`, the project is being built for the plain ESP32. Run `Remove-Item Env:IDF_TARGET` (PowerShell), then `idf.py fullclean` and `idf.py set-target esp32s3`.

## Built-in Wi-Fi
`main/wifi_secrets.h` holds the Wi-Fi used after a fresh flash or a factory reset (see `wifi_secrets.example.h`). It's in `.gitignore`, so don't commit it. Delete the file to go back to the setup hotspot.

## Updating firmware over Wi-Fi (OTA)
1. Download the `_ota.bin` from **Releases → Latest build**, or build it yourself (`build/desk_clock.bin`).
2. In the dashboard go to **Firmware update**, choose the file, then press **Upload & install**.
3. The clock restarts with the new firmware. Settings are kept.

The **first** install of this version must be over USB, because the flash layout changed to support OTA. The merged file is refused by OTA on purpose.

## Crash protection
- **Rollback:** new firmware installed over Wi-Fi is on trial until the dashboard runs (about 20 s). If it crashes first, the bootloader returns to the previous version, and the dashboard says which version failed. A restart or shut-down you start yourself doesn't count as a failure.
- **Device log:** dashboard → Device log shows starts and their reason, crashes, rollbacks, Wi-Fi and every warning. It survives restarts and crashes and can be downloaded.
- **Crash report:** after a crash, the log shows the task and code addresses (backtrace). Decode them with the matching `.elf` from the release: `xtensa-esp32s3-elf-addr2line -pfiaC -e desk_clock_vX.Y.Z.elf 0x...`. This needs the `coredump` partition (v1.6.1+), which comes with a USB flash of the merged file.
- **Safe mode:** after 3 crashes in a row, only the display, Wi-Fi and dashboard run. Upload a fixed firmware, or restart to try again.

## First-time setup
1. The screen shows a **QR code** (or open **Quick settings → Wi-Fi setup**). Scan it with the phone camera to join the clock's hotspot **DeskClock-XXXX** (password `deskclock`).
2. The phone opens the setup page by itself. If it doesn't, open **http://192.168.4.1**.
3. Pick your Wi-Fi and press **Save**. The clock restarts and connects.
4. Open **http://deskclock.local**, or the IP shown when you tap the screen. Then set your city in **Weather** and set up **Time announcement**.

## Auto-rotate setup
1. In the dashboard under **Display → Screen rotation**, choose **Auto**.
2. Stand the clock upright the way you normally use it, then press **Calibrate**.
3. Turn the clock. After about 0.7 s the screen follows, and touch follows too. When the clock lies flat, the screen keeps its last rotation.
4. If 90° and 270° come out swapped, tick **Reverse direction**.

## Sounds on the microSD card (FAT32)
```
/chime.mp3          announcement chime (or chime.wav), max 15 s
/alarm.mp3          default alarm sound (or alarm.wav), max 60 s
/sounds/*.mp3       extra alarm sounds, pick one per alarm in the dashboard
```
- **MP3:** any bitrate, mono or stereo, with or without ID3 tags (decoded with minimp3).
- **WAV:** 16-bit PCM.
- Everything is converted to 16 kHz mono for the speaker.
- File names up to 30 characters.
- The card is read at boot, so restart after changing it.

## Controls
| Input | Action |
|---|---|
| Swipe left/right | Change page |
| Tap screen | Show IP / dashboard address (wakes the screen if off) |
| MINUS (left) | Previous page, **snooze** while ringing |
| PLUS (right) | Next page, **snooze** while ringing |
| MINUS hold | Volume down (radio volume while the radio plays), one step every 0.4 s |
| PLUS hold | Volume up; three quick beeps at the maximum |
| MINUS + PLUS hold 10 s | Factory reset |
| PWR (middle) short | Home page (your start page); on a dark screen it only wakes it. **Stops a ringing alarm** |
| PWR hold 3 s | Screen off (a hint on screen shows what releasing will do) |
| PWR hold 6 s | Shut down (battery: power off; USB: deep sleep until PWR is pressed) |

The MINUS/PLUS page directions can be swapped in the dashboard (volume stays LEFT = down, RIGHT = up).

## Project layout
```
main/
  board.h          pin map (matches Waveshare's pinout)
  display.c        ST7789 LCD, CST816 touch, PWM backlight, LVGL port, shared I2C bus
  ui.c             pages (tileview), status bar, clock + weather screens
  weather.c        Open-Meteo fetch over HTTPS
  weather_icons.c  generated weather icons (tools/gen_icons.py)
  audio.c          ES8311 codec via esp_codec_dev, chime, voice, announcement scheduler
  voice_clips.h    index into assets/voice.pcm (tools/gen_voice.py, Piper TTS)
  power.c          battery voltage / charging status
  net.c            Wi-Fi STA + fallback AP, SNTP, mDNS
  web_server.c     REST API
  settings.c       settings in NVS (new fields are appended, so old settings still load)
  buttons.c        MINUS / PWR / PLUS
  imu.c            QMI8658 accelerometer -> auto-rotation
  storage.c        microSD (SDMMC 4-bit) mount
  alarm.c          alarms, snooze
  font_big_104.c   big digits for the "Big" face (Montserrat, lv_font_conv)
  minimp3.h        MP3 decoder (CC0, github.com/lieff/minimp3), built by mp3_impl.c
  clocksave.c      keeps the time over restarts (RTC memory) and power-offs (NVS)
  radio.c          internet radio: HTTP(S) MP3 stream into a PSRAM buffer
  worldtime.c      world clocks (POSIX TZ rules) and event countdowns
  eventlog.c       device log (PSRAM ring, kept across restarts) + crash report
  health.c         crash counter, safe mode, update trial / rollback
  web/index.html   dashboard, embedded into the firmware
```

## Notes
- **Battery %:** estimated from the battery voltage, so treat it as a rough guide.
- **Weather and HTTPS:** HTTPS needs the correct time, so weather loads only after the first NTP sync (or with a time kept over a restart).
- **Password:** an optional dashboard password can be turned on under Device (user `admin`). If you forget it, hold MINUS and PLUS together for 10 s to factory reset.
- **Merged firmware file:** flashing the `_merged.bin` at 0x0 also erases saved settings (Wi-Fi etc.). `idf.py flash` from VS Code keeps them.
- **Changes per version:** see `CHANGELOG.md`.

## License
The firmware source is MIT licensed (see `LICENSE`). Third-party parts keep their own licences:
LVGL (MIT), minimp3 (CC0), Montserrat font (SIL OFL).

The spoken clips in `main/assets/voice.pcm` were generated with the Piper TTS voice
`en_US-lessac-medium` (rhasspy/piper-voices). That voice was trained on the Blizzard
Challenge 2013 Lessac dataset, which is licensed for non-commercial use, so the clips
are **not** covered by the MIT licence. They are included for hobby / personal use;
use `tools/gen_voice.py` to regenerate them with another voice if you need to.
