# Desk Clock – Changelog

Firmware for the Waveshare ESP32-S3-Touch-LCD-1.54.
Versions before 1.3.0 had no version number inside the firmware; they are numbered here after the fact.

---

## v1.14.4 – 2026-12-06

### Fixed
- **Rock Radio didn't play.** Its stream was set to one fixed StreamTheWorld server (27823…), which no longer carries it (the station is now on 22733…). The clock now uses StreamTheWorld's redirect service, which always points to a working server. Saved stations are switched over automatically, and any StreamTheWorld address you add in the dashboard is treated the same way.
- Long redirect addresses with tokens were cut short. The radio now accepts them.

## v1.14.3 – 2026-12-04

### Fixed
- **Crackling volume beeps:**
  - Each volume step saved the settings to flash just before the beep. A flash write pauses the processor, so the sound buffer ran dry in the middle of the beep. The setting is now saved 1 s after the last step.
  - Each beep switched the amplifier off and on again, often right after a tap click had switched it on. That popped and crackled. The amplifier now stays on between beeps and clicks and switches off 1.5 s later.
  - The volume buttons no longer also play a tap click on top of their beep.
- A rare freeze when the hourly announcement fell within 1.5 s of a tap click.

## v1.14.2 – 2026-12-04

### Added
- **Screen rotation on the clock:** Advanced settings → Rotation (0° / 90° / 180° / 270° / Auto), **Calibrate upright**, Reverse auto-rotate and Reverse face-down. They're the same settings as in the dashboard.
- **Click sound: On / Off** button in Advanced settings.

### Fixed
- Tap clicks lagged when you tapped quickly: each one started and stopped the amplifier, and they queued up. The amplifier now stays on for 1.5 s after a click, only one click can wait at a time, and a click no longer blocks the next one.

## v1.14.1 – 2026-12-04

### Changed
- **Advanced settings:** Test announcement, Test alarm, Check for updates, Touch calibration and Factory reset moved into a new **Advanced settings** page, opened from the bottom of quick settings. Quick settings keeps Tutorial, Wi-Fi setup, Restart and Shut down.
- **Smoother screen:** the firmware is now built for speed instead of debugging, the system timer runs at 1000 Hz (was 100), the screen refreshes up to ~50 times a second (was ~30), the draw buffers are bigger, and the screen task has its own processor core. Swiping between pages should no longer stutter.

### Added
- **"Updating" screen:** while a firmware update installs (from quick settings, the dashboard check or a .bin upload), a full-screen progress bar covers the clock. Touch and buttons are locked, and the radio and announcements stop. Holding the middle button 6 s still shuts the clock down. A ringing alarm still shows. If the update fails, the error shows for 5 s and the clock carries on with its current version.

## v1.14.0 – 2026-12-04

### Added
- **On-screen tutorial:** 8 short steps in a card at the bottom of the screen: pages, the home button, volume, quick settings, screen & power, the dashboard (with a QR code to open it) and how to replay it. Three steps ask you to try it (swipe, press the middle button, hold LEFT / RIGHT) and move on by themselves when you do. **Skip** is always there.
- It shows once after this update and after a factory reset, and any time from **Quick settings → Tutorial**. It hides while an alarm rings.

### Fixed
- The seconds ring was cut off at the top under the status bar. It's smaller now and fits between the status bar and the page dots.
- Timer page: tighter spacing, so the Start / Reset row is fully visible without scrolling.

## v1.13.0 – 2026-12-03

### Added
- **Volume from the side buttons:** hold LEFT (MINUS) for quieter and RIGHT (PLUS) for louder, one step every 0.4 s. While the radio or a sleep sound plays it changes the radio volume. The level shows big in the middle of the screen. Short presses still change pages.

### Changed
- **Factory reset is now MINUS + PLUS held together for 10 s.** Holding PLUS alone now raises the volume.

### Fixed
- The three "maximum" beeps didn't play while the radio was on. They now play over the music, also when you raise the radio volume in small steps.

## v1.12.1 – 2026-12-03

### Changed
- Speaker output is capped at 80 %: 100 % on the clock now means 80 % at the speaker, so it no longer crackles at maximum. All levels scale with it, so everything is about 20 % quieter.
- Raising the volume or the radio volume to the top step gives three quick beeps. On the radio they play over the music.

## v1.12.0 – 2026-12-02

### Added
- Running timers show on the clock face: the soonest countdown (timer page or kitchen timer) replaces the rotating info line, in larger text, with a "+" when more than one is running.
- A short click sound on button taps, so you know a touch registered. It stays silent at night and while anything else plays. You can turn it off in the dashboard under Clock & display.

### Changed
- Timer page: bigger −1m / +1m / +5m, Start and Reset buttons (48 px tall, larger text).

## v1.11.0 – 2026-12-01

### Added
- Smooth sweeping second hand on the analog face. It is on by default; turn it off in the dashboard under Clock & display.
- Optional seconds ring around the digital and big faces. It is off by default and can be turned on in the dashboard.
- Quick settings: an always-visible "Check for updates" button. When a new release is found it turns into "Install update vX.Y.Z".

## v1.10.3 – 2026-12-01

### Fixed
- **Battery time left rarely appeared:**
  - The 20 minutes of measurements started over after every restart, and every update restarts the clock. They're now kept across restarts; only a power-off starts over.
  - The first estimate comes after 15 min instead of 20.
  - The dashboard counts down ("time left in ~8 min") instead of a fixed "after ~20 min".
  - If the battery hardly drains, it says so.
- **No "full in ~1 h" while charging any more:** the charger raises the battery voltage, so the clock can't tell the real charge level from it (the board has no current measurement). It shows "charging", and "almost full" near the end.

---

## v1.10.2 – 2026-12-01

### Fixed
- After a firmware update, the browser could keep showing the old dashboard from its cache (for example with the old gaps between cards). The dashboard page is now always checked for a newer version.

---

## v1.10.1 – 2026-12-01

### Fixed
- **Voice packs with long names didn't appear** after downloading, for example `en_GB-northern_english_male` (27 letters). The voice list and the voice setting only allowed about 23 letters. Now up to 39. If you had chosen a voice before, check the choice once after updating.
- No more `favicon.ico not found` lines in the device log: the dashboard now has a small clock icon for the browser tab.

---

## v1.10.0 – 2026-12-01

### New
- **More voices, and Czech and Indonesian:** "Get voices from GitHub" now offers up to 13 packs:
  - **English (US):** Kristin, John, Norman, Amy, Ryan, Joe
  - **English (UK):** Cori, Northern English male, Alan, Alba (Scottish)
  - **Czech:** Jirka (male), Kasandra (female)
  - **Indonesian:** News (female)
- Voices whose training recordings are licensed for non-commercial use only are left out automatically (the repository is public). The release notes say which were left out.
- **Czech and Indonesian voices speak in their own language**, with their own sentence rules. The screen stays in English.
  - Time, 24-hour: "Je sedm hodin třicet minut", "Jsou tři hodiny", "Sekarang pukul tujuh lewat tiga puluh menit", "… pukul tujuh tepat".
  - Weather: "Minus tři stupně, zataženo, brzy začne pršet", "Suhu tiga derajat, berawan".
  - Morning briefing: "Dobré ráno … Hezký den", "Selamat pagi … Semoga hari Anda menyenangkan".
- There's no Australian English voice in Piper yet, so no AU pack.

---

## v1.9.4 – 2026-12-01

### Fixed
- Dashboard on a computer: no more empty gaps between cards. Each card now sits directly under the one above it, in two columns.

---

## v1.9.3 – 2026-12-01

### Changed
- **Tidier dashboard:** the cards are grouped into 7 sections (Overview, Clock & display, Sound & radio, Alarms & timers, Weather, World & events, Device), and only one section is shown at a time.
  - On a computer: a menu on the left.
  - On a phone: tabs along the top.
  - The address remembers the section (for example `…/#/alarms`), and **Save** still saves everything.

### Fixed
- The Device card still had the old backup buttons, which shared their names with the new Backup card. The old ones won, so the backup file included the Wi-Fi password. Only the new Backup card is left, and it leaves Wi-Fi and the password out.

---

## v1.9.2 – 2026-12-01

### Fixed
- **"Check now" said "GitHub answered 302"** and voice downloads failed the same way. GitHub forwards downloads to a very long address (about 1 KB), and the clock's request buffer was too small to follow it. It's bigger now.

---

## v1.9.1 – 2026-12-01

### New
- **The clock downloads voice packs itself:** dashboard → Time announcement → **Get voices from GitHub**. It lists the packs from the "Voice packs" release, and **Download** (or **Download all**) saves them straight into `voices/` on the microSD card, with progress. No PC or card reader needed. Already-downloaded voices show "✓ on the card".

---

## v1.9.0 – 2026-12-01

### New
- **Updates from GitHub with one tap:**
  - The clock checks the "Latest build" release once a day, 2 minutes after starting, or when you press **Check now** in the dashboard.
  - When a newer version is there, the dashboard shows **Install vX.Y.Z** and quick settings shows **Install update vX.Y.Z**. It downloads and installs by itself, with a progress %, and restarts. Settings are kept, and the update trial / rollback still protects it.
- **Settings backup & restore** (dashboard → Backup):
  - Download all settings as a file, and restore them later (after a USB flash, a factory reset or on a second clock).
  - Wi-Fi and the dashboard password are left out and aren't changed by a restore.
- **Morning briefing** after you **stop** an alarm (not snooze), on by default (dashboard → Alarms). For example: "Good morning. 3 degrees, cloudy, rain expected soon. Today's high is 6 degrees. Your next event is in 24 days. Have a nice day."
  - The new words come with a regenerated built-in voice. Voice packs on the card get them too, so download them again from "Voice packs". Older packs still work and use the built-in voice for the new words.

---

## v1.8.2 – 2026-11-30

### Changed
- Quick settings: the volume bars are titled **"Radio volume"** while the radio or a sleep sound plays, and **"Volume"** otherwise, so it's clear which one you're changing.

---

## v1.8.1 – 2026-11-30

### Fixed
- The Volume control in quick settings now changes the radio (and sleep sounds) while they play. When nothing plays it sets the announcement volume as before.

---

## v1.8.0 – 2026-11-30

### New
- **Choose the voice** (dashboard → Time announcement → Voice, with a Test button):
  - The built-in voice, or a voice pack from the microSD card (`voices/<name>.pcm`).
  - Four packs are made automatically on GitHub (Releases → "Voice packs"): US female (Kristin), US male (John), British female (Cori), British male (Northern English).
  - The licence of each voice is listed in the release notes.

### Changed
- **"Knock wake" is now "Wake on noise":** one sudden sound (a clap, your voice, a knock) or moving the clock wakes a dark screen for 10 s. Before, it needed two knocks. Still off by default, with the same sensitivity setting.

---

## v1.7.2 – 2026-11-30

### Fixed
- The Timer page can be scrolled again, so the kitchen timers are reachable.

---

## v1.7.1 – 2026-11-30

### Fixed
- Switching between sleep sounds (Rain / Sea / White noise) while one plays now changes the sound.
- The song title of the previous station no longer stays on screen after switching stations.

---

## v1.7.0 – 2026-11-30

### New
- **Song titles on the radio:** what's playing (when the station sends it) shows on the Radio page, in the clock's bottom line and in the dashboard. Accented letters are shown without accents (the screen font has none).
- **Sleep sounds: Rain, Sea, White noise.**
  - They're generated on the clock, so no internet is needed.
  - Pick them with ◀ ▶ on the Radio page (after your stations) or in the dashboard's Radio card.
  - Same volume and sleep timer as the radio.
- **Air quality & pollen** (Open-Meteo, hourly):
  - "Air: Good (18) / Pollen: grass, moderate" on the weather page and in the dashboard.
  - Poor air or high pollen also appears as a warning.
- **Smarter alarms:**
  - **Skip next alarm:** quick settings button ("Skip Mon 07:00", tap again to undo), or "Skip next" per alarm in the dashboard.
  - **Not on holidays** per alarm: repeating alarms stay quiet on Hungarian public holidays, including Easter Monday, Good Friday and Whit Monday.
  - **Shake to stop** (dashboard → Alarms): the alarm stops only when you pick up the clock and shake it. PWR or STOP shows "Shake to stop!"; snooze still works. The dashboard's Stop button always works.
- **Sun & moon** on the World & events page: moon phase picture, % lit, days to the next full moon, sunrise, sunset and day length.
- **Kitchen timers:**
  - 4 named presets (Pasta, Eggs, Tea, Pizza) that can run at the same time.
  - On the clock: Timer page → scroll down, tap to start or stop.
  - When one finishes, "Pasta is ready!" appears and it beeps every 15 s until OK.
  - Names, times and Start/Stop in the dashboard.

---

## v1.6.1 – 2026-11-30

### New
- **Device log** (dashboard → Device log):
  - Shows each start and its reason (restart, crash, update, shut-down), Wi-Fi, time sync, updates, and every warning or error.
  - Kept across restarts and crashes (cleared by a power-off).
  - Refresh, Download (to send it) and Clear buttons.
- **Crash report:** after a crash the log shows the task and code address (backtrace). This needs the new `coredump` partition, which arrives only with a USB flash. Over-the-air updates keep the old partition table.
- **Rolled-back updates are explained:** if an update fails, the dashboard says which version failed, and the log says why.
- **Touch calibration** (quick settings → Touch calibration):
  - Tap 5 targets; the average miss is saved as a correction.
  - Afterwards, tap anywhere to see where taps land.
  - Again / Reset / Done buttons. It works in any rotation.

### Fixed
- **Updates were rolled back too easily.** The trial now ends as soon as the dashboard runs (about 20 s instead of 90 s). A Restart, Shut down or factory reset you start yourself no longer counts as a failure; only crashes do.

---

## v1.6.0 – 2026-11-30

### New
- **Middle button (PWR):**
  - **Short press:** goes to the home page (the start page from the dashboard, Clock by default). On a dark screen it only wakes it. It still stops a ringing alarm and silences announcements.
  - **Hold 3 s:** screen off.
  - **Hold 6 s:** shut down.
  - While you hold it, a box shows what releasing will do, with a countdown to shutdown.
- **Shutdown also works on USB power:** the clock goes into deep sleep (screen, sound, Wi-Fi off) and PWR starts it again. On battery it's a real power-off as before. Unplugging USB while it's asleep switches it fully off.
- **Quick settings: new Shut down and Factory reset buttons** under Restart.
  - Shut down needs **2 taps**; Factory reset needs **3 taps** (each within 5 s).
  - Factory reset erases all settings and keeps the firmware.
- **Wi-Fi setup with a QR code:** quick settings → **Wi-Fi setup**.
  - Scan the code with the phone camera to join the clock's hotspot. The phone then opens the setup page by itself (captive portal), so there's no need to type 192.168.4.1.
  - Your current Wi-Fi stays connected. The hotspot closes when you press Close, or after 10 minutes.
  - On a first start without Wi-Fi the QR screen opens by itself.

### Changed
- Holding PWR for 2 s no longer powers off (now 6 s, with the countdown).

### Build note
- New options in `sdkconfig.defaults` (QR code, PSRAM buffers). **Delete your `sdkconfig` file once** before building, so they are picked up.

---

## v1.5.1 – 2026-11-29

### Fixed
- **Buttons did nothing while the radio played** (touch still worked). MINUS/PLUS change pages again, and PWR turns the screen off/on while the radio keeps playing. Buttons and taps still silence announcements and test sounds.

### Changed
- **Calmer clock page:** the bottom shows **one line at a time**. Important notes (no Wi-Fi, time not synced, low battery, snoozed) replace the rotating line while they apply.
- "Battery full" is no longer shown on the clock page; the green battery icon in the status bar already says it.
- The next event only appears when it's **a week away or less** (adjustable: the day before, 3 days, a week, 2 weeks, a month, or always).
- Dashboard → Display: choose what the bottom line may show (rain, warnings, radio, next event).

---

## v1.5.0 – 2026-11-29

### New
- **The clock remembers the time.**
  - After a restart (update, crash, Restart button) the time is exact immediately, even without Wi-Fi.
  - After a power-off it shows the last saved time plus an estimate, with the digits in **amber** and "Time not synced yet" underneath. It turns normal as soon as the internet time arrives.
  - Alarms and announcements wait until the time is trusted, so nothing rings at a guessed time.
- **Internet radio** – new **Radio** page:
  - ◀ ▶ to choose a station, big Play/Stop, its own volume (10 % steps) and a **sleep timer** (15 / 30 / 60 min).
  - Presets: **Rock Radio** and **Radio Blanik**. Up to 4 stations can be edited in the dashboard (MP3 streams only).
  - The dashboard has Play/Stop, station, volume and sleep too.
  - An alarm can use a station as its sound. If the station doesn't play within 8 s, the chime rings instead.
  - Buttons and taps don't stop the radio (only Stop, the sleep timer, an alarm or the countdown timer do).
- **World & events page:** clocks for **Jakarta, Tokyo and London** (editable, any of the dashboard's time zones) with the difference from your time, and up to 6 **countdowns** (one-time or yearly; presets Christmas and New Year). The nearest event shows on the clock page.
- **Weather warnings** for today and tomorrow: frost, wind gusts, storms, heavy rain, snow and heat. The limits are set in the dashboard (Weather). Shown on the clock page and in the dashboard status.
- **Ticker line on the clock page:** rain, warnings, the radio station and the next event take turns every 5 s.
- **Gentle alarm** (per alarm, on by default): the volume rises from quiet to full over 30 s.
- **Spoken weather** after announcements and/or alarms, e.g. "…3 degrees, cloudy, rain expected soon" (dashboard → Time announcement).
- **Screen timeout on battery:** 1 / 2 / 5 / 10 min or never (dashboard → Display). The first touch or button press only wakes the screen; alarms and the timer wake it too.
- **Battery time estimate:** "~7 h left" on battery, "full in ~1 h" while charging. It needs about 20 minutes of measurements first. Shown on the Network and Sensors pages and in the dashboard.
- **Pages can be rearranged** in the dashboard: order (▲ ▼), show/hide, and the start page after power-on. The clock page can't be hidden.

### Changed
- Touching a dark screen (screen off, timeout or night brightness 0) now only wakes it, instead of also pressing whatever was under your finger.
- Weather downloads also start with a remembered exact time (before NTP), so the certificate check works sooner after a restart.
- Under the hood: large buffers moved from internal RAM to PSRAM. This build uses less internal RAM than v1.4.8, even with the radio (141 KB vs 151 KB static).

### Notes
- Settings from older versions load as before; the new options start with their defaults.
- No PowerPoint guide update in this release.

---

## v1.4.8 – 2026-11-29

### Changed
- **Web dashboard adapts to the screen:** phones keep the single column. On a PC (window 980 px or wider) the cards are arranged in columns, with a side menu that jumps to each section and highlights where you are.
- **Clock:** the ▼ arrows are gone from the Sensors and Quick-settings titles (they looked like a dropdown). Pages that scroll now show a thin scroll bar on the right edge instead. The weather page has a "Next hours" heading above the hourly list.

---

## v1.4.7 – 2026-11-29

Found by rendering every screen of the real UI code on a PC (see the user guide).

### Fixed
- **The rain warning never appeared on the clock page.** The bottom text area was only one line tall, so "Rain in ~20 min" was cut off.
- On the big-digit face, the rain line no longer overlaps the date. It also stays hidden while setup instructions or the IP address are shown.
- "Knock wake" no longer runs into its switch on the quick-settings page.
- Network page: long values are cut with "…" instead of wrapping (microSD size is now in GB).
- The bell icon no longer overlaps "setup" in the status bar.
- Page dots no longer cover the last line of content, and the weather page's "hourly" hint sits in the corner and hides once you scroll.

---

## v1.4.6 – 2026-11-29

### Changed
- **Knock to wake is now opt-in:** off by default, with an on/off switch on the quick-settings page ("Knock to wake") and in the dashboard (Display). Settings saved earlier keep their value, so switch it off once if it's on.
- **Alarm screen:** SNOOZE | STOP | SNOOZE moved to the **top edge**, right under the MINUS / PWR / PLUS buttons. The alarm name and time are below.

---

## v1.4.5 – 2026-11-29

### Fixed
- **PWR didn't turn the screen off.** The button's press and release were felt by the motion sensor, and their clicks heard by the microphone, as a "double knock", which woke the screen again straight away. Knocks and taps are now ignored:
  - while the screen is on (a double knock only wakes a dark screen), and
  - while a button or the screen is being used, and for 1.5 s afterwards.
- **Brightness jumped back on battery.** Changing brightness on battery briefly showed the new level, then fell back to 35 %. Battery saving now **halves** the chosen brightness instead of capping it at 35 %, so adjusting always works and never jumps. While it's active, the quick-settings page shows the actual level under the bars.

---

## v1.4.4 – 2026-11-29

### New
- **Knock twice to wake.** Two knocks within about half a second, e.g. on the table next to the clock, turn a dark screen on for 10 s: after the PWR button, or at night with night brightness 0.
  - Detected by the **microphone** and the **motion sensor** together. Sensitivity is Low / Medium / High in the dashboard, and the feature can be switched off.
  - Sound is only measured on the clock (loudness every 10 ms), never recorded or sent anywhere. The clock's own speaker is ignored.
- **Sensors page** (after Network, scrolls down):
  - Motion: pose and rotation, X/Y/Z bars.
  - Chip temperature.
  - Live sound level and the time of the last double knock/tap.
  - Battery voltage with a graph of the last hour.
- **Alarm screen:** **SNOOZE | STOP | SNOOZE** along the bottom, lined up with the MINUS / PWR / PLUS buttons.

### Changed
- **Buttons interrupt sound immediately.** Stop/Snooze silence an alarm at once, voice included, with a 0.1 s fade. Any button or screen tap silences a time announcement.
- **Face-down detection** direction is corrected in firmware: leave "Reverse face-down detection" **unticked**.
- The microphone and speaker now share the audio bus the way Waveshare's demo does, and the amplifier is switched only while sound plays.

---

## v1.4.3 – 2026-11-29

### Changed
- **Brightness and volume on the quick-settings page:** the sliders are replaced by **5 rising bars** plus two big **− / +** buttons underneath.
  - Each step is 20 %. You can also tap a bar to jump straight to that level.
  - Brightness goes from 1 to 5 bars, so the screen never turns fully dark. Volume goes from 0 bars ("Off") to 5 and beeps at every step so you can hear the level.

---

## v1.4.2 – 2026-11-29

> **Flash once over USB** (`_merged.bin`): this version brings a new bootloader for automatic rollback. Afterwards, Wi-Fi updates work as before.

### Fixed
- **Web dashboard didn't load (v1.4.1).** The clock ran out of internal RAM, and the web server, started last, couldn't get memory.

### Protection against this kind of problem
- **Automatic rollback:** a new firmware is "on trial" for 90 s. If it crashes or the dashboard doesn't come up, the clock returns to the previous working version by itself.
- **Safe mode:** after 3 crashes in a row, only the display, Wi-Fi and the dashboard start, so a fixed firmware can always be installed. A warning is shown on the clock and in the dashboard.
- **Dashboard first:** at boot, Wi-Fi and the web server now start before sound, alarms, sensors, SD card and weather. Those extras switch themselves off if they can't get memory.
- **Web server retries** every 5 s if it can't start.
- **Much less internal RAM used:** the display library heap and three background tasks moved to PSRAM, and the display/audio buffers were trimmed. Static internal RAM use dropped from 211 KB to 149 KB.
- **RAM monitoring:** free and lowest-ever internal RAM appear on the Network page and in the dashboard, with a "Low memory" warning.
- **Release check:** the build script now refuses to package a build that uses too much internal RAM.

### New
- Quick-settings page: **Test alarm** and **Restart** buttons (tap twice to restart), and the **version number** at the bottom.
- Dashboard: firmware status ("testing" / "confirmed").

---

## v1.4.1 – 2026-11-29

### Fixed
- **MP3 playback crackled and restarted the clock.** The MP3 decoder kept a 16 KB work buffer on the task stack, but the sound tasks only had 4 KB. It overwrote memory on every frame, which caused the crackling and then a crash. The buffer is now allocated once in PSRAM; the decoder's stack use dropped from 16.6 KB to 0.4 KB.

### Changed
- Larger audio output buffer (~240 ms), so reading the SD card or decoding never leaves gaps.
- The audio and alarm tasks have more stack and run at a higher priority than the display, which prevents dropouts while the screen is busy.

---

## v1.4.0 – 2026-11-29

### New
- **Bigger quick-settings page.** Full-width sliders with large knobs and % values, big switches, a larger clock-face picker and a "Test announcement" button. The page scrolls vertically; swiping left/right still changes pages.
- **Red night face.** During night mode the clock switches to dim red big digits, and the status bar and page dots fade. It's toggled on the quick-settings page ("Red at night") or in the dashboard.
- **Sunrise light before alarms.** The screen glows deep red → orange → warm white while the brightness ramps from 3 % to 100 %. It starts 10/15/20/30 min before the alarm (default 15), or can be turned off. Lying face down cancels it.
- **Hourly forecast.** Scroll down on the weather page for the next 12 hours: time, icon, chance of rain and temperature.
- **MP3 support on microSD** (minimp3 decoder):
  - `chime.mp3` replaces the announcement chime (max 15 s).
  - `alarm.mp3` is the default alarm sound (max 60 s).
  - Files in a `sounds/` folder can be picked **per alarm** in the dashboard.
  - WAV still works. Long file names are supported.
- **Settings backup/restore** in the dashboard (Device section). The file includes your passwords.
- **Optional dashboard password.** HTTP login with user `admin`; off by default. Holding PLUS for 10 s (factory reset) removes it.

### Changed
- Stopping or snoozing an alarm now cuts the sound off immediately.
- The Network page and dashboard show which chime/alarm files were found on the card.

---

## v1.3.1 – 2026-11-29

### Fixed
- **Weather stuck on "Loading…".** HTTPS ran out of internal RAM. TLS and Wi-Fi/LwIP buffers now use PSRAM, and the weather task has a larger stack.

### Changed
- When weather can't load, the reason is shown on the weather page and in the dashboard.
- Retries every 30 s while no weather has loaded yet.
- The dashboard shows free internal RAM.

---

## v1.3.0 – 2026-11-29

> First install of this version must be over USB, because the flash layout changed for OTA.

### New
- **Firmware update over Wi-Fi (OTA)** from the dashboard. Settings are kept, and wrong or merged images are rejected.
- **Alarms:** 4 alarms with weekdays or one-time. Sound is chime + voice or `alarm.wav`. 9-min snooze; ringing stops by itself after 10 min.
  - On the clock: PWR = stop, MINUS/PLUS = snooze, plus on-screen buttons.
- **Quick-settings page** left of the clock: brightness, volume, announcements mute, night mode, clock face.
- **Clock faces:** Digital, Analog and Big digits.
- **Timer / stopwatch page.**
- **Rain warning** ("Rain in ~20 min") on the clock and weather pages.
- **Night mode from sunset to sunrise** (optional).
- **Face down = screen off** (motion sensor).
- **Battery care:** low-battery warning, "Battery full" note, optional dimming to 35 % on battery.
- **Built-in default Wi-Fi** (`main/wifi_secrets.h`), so the clock connects right after flashing.

### Changed
- The clock always starts on the clock page. Page order: Settings ← Clock → Weather → Timer → Network.
- Default date format is day.month.year.
- The auto-rotate direction is corrected in firmware ("Reverse direction" unticked by default).
- The Wi-Fi status icon is now the classic fan shape instead of bars.

---

## v1.2.0 – 2026-11-29

### New
- **Auto-rotate** with the QMI8658 motion sensor, with calibration in the dashboard. Fixed 0/90/180/270° is also available.
- **Network / device info page:** SSID, signal, IP, web address, time sync, battery, microSD, uptime.
- **Wi-Fi signal strength** in the status bar.
- **Custom chime** from microSD (`chime.wav`).

---

## v1.1.0 – 2026-11-29

### New
- **Weather page** (Open-Meteo, no API key): icon, temperature, condition, high/low, humidity, wind, 3-day forecast, and city search in the dashboard.
- **Status bar** (top/bottom/hidden) with Wi-Fi, battery % and a charging icon.
- **Spoken time announcements** (English voice and/or chime): every 5/10/15/30 min, at :45, or hourly. Volume and quiet hours are adjustable.
- **Swipe between pages**, plus MINUS/PLUS buttons.

---

## v1.0.0 – 2026-11-29

### New
- NTP-synced digital clock with timezone and DST.
- Web dashboard (Wi-Fi, timezone, NTP server, 12/24 h, seconds, date format, brightness, colour, night dimming, hostname).
- Setup hotspot `DeskClock-XXXX` when no Wi-Fi is configured; mDNS address `deskclock.local`.
- PWR button: screen off / power off. PLUS hold: factory reset.
