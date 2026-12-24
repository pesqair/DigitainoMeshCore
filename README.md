# Digitaino MeshCore Firmware

Custom firmware for the **Wio Tracker L1 Pro** based on [MeshCore](https://github.com/ripplebiz/MeshCore), adding on-device UI features for standalone messaging without needing the companion phone app.

## About This Fork

This is a customized version of MeshCore firmware specifically tailored for personal use on the Wio Tracker L1 Pro. It extends the companion radio example with an enhanced on-device interface.

**Upstream Project:** [MeshCore by ripplebiz](https://github.com/ripplebiz/MeshCore)

## UI Pages

The device starts on the Home page. All other pages are opened from there, either directly from one of its panels or through the menu.

- **Joystick**: move the selection, **ENTER** opens it
- **CANCEL**: up one level; on the Home page it opens the menu
- **Hold CANCEL** (1 s): back to Home from anywhere (except while the keyboard holds text, so a draft is never lost)
- **Hold ENTER** (1 s): quick actions from any page except the keyboard: mute, GPS, signal probe, send advert, power off

### Home

Four panels: **Messages** (unread count, the two conversations that last received something, with the age of that message), **Signals** (up to four repeaters, best first, with RX/TX bars and age), **Position** (GPS satellites, speed and heading, Bluetooth state or the pairing PIN) and **Weather** (current weather, or an alert covering your position; node name and date in builds without weather). Clock, mute and battery are in the top left corner. The joystick moves between the panels and ENTER opens the page behind the selected one.

### Menu

Messages, Mesh nodes (Contacts, Signals, Nearby scan, Recently heard, Send advert), Weather, Location (GPS, Navigation), Radio (Radio status, Packet log), Settings and Power off (asks first). The date is shown in its header.

### Messages

The conversations found in the message log (the last 16 messages): one per channel and one per person, newest activity first, with unread count and age. ENTER opens one, `+ New message` picks a channel or a person first (LEFT/RIGHT switches between the two lists). If two contacts have the same name, the start of their public key is shown before it.

**Chat**: the messages, oldest first, word-wrapped. LEFT/RIGHT goes to the previous/next conversation. Marks: `<XX>` received via repeater XX, `(D)` delivered, `(N)` N repeats heard, `(-)` sent and nothing confirmed yet. ENTER on a message offers:
- **Reply**, or **Reply privately** to the sender of a channel message who is in the contacts
- **Details**: time, sender and recipient, each hop, signal, delivery and the repeaters heard. ENTER on a repeater searches the path to it
- **Resend**, for an own message that was neither delivered nor repeated

**Reply**: type a message, send a quick reply with one press, or send the GPS position (asks first).

**Keyboard**: holding a direction repeats it. CANCEL asks before it discards text.

**Quick replies**: up to seven, added, edited and deleted under `Manage quick replies` at the end of the reply list.

### Contacts

Favorites first (marked with `*`), then the most recently heard; with more than 64 contacts the first 64 in that order. LEFT/RIGHT changes the filter: All, People or Repeaters.

Each row shows the name (for anything but people after the first byte of the public key), the type and hops (`D` direct, `2` hops, `?` unknown, `RD`/`R2`/`R?` for a repeater, `Rm` room, `S` sensor) and the age, or `--` while the clock is not set or if it was never heard.

ENTER opens the contact's card, with its actions and below them what is known about it (last heard, path and signal, battery, temperature, uptime):
- **People**: Message, Find path, Telemetry, Send location (asks first), Ask location
- **Repeaters**: Ping, Find path, Telemetry, Status
- **Rooms and sensors**: Find path, Telemetry
- **Navigate**, if the position is known

**Ping** measures the round-trip time and the signal strength in both directions (how well the repeater heard you, and how well you heard the repeater).

Requests show a waiting page, then the answer. CANCEL goes back to the card, also while waiting; without an answer the page closes by itself. ENTER closes an answer too, except that on a received location it navigates there.

### Recently heard

The last 16 nodes that sent an advert, with the time since then. ENTER opens the card of the node; if it is not in the contacts, that only shows when it was heard.

### Signals

The repeaters heard, best first: links that work in both directions, then the strongest. Each row shows the first byte of the repeater's ID, RX (▼) and TX (▲) signal bars, packet counts (rx/tx) and age. In the TX column `X` means that the ping failed, a flashing `?` that one is in flight, and a steady `?` that nothing is known. A dot marks a watched repeater. The line at the bottom has the exact values of the selected repeater: SNR in both directions and round-trip time. While this page is open, the status bar shows the noise floor (`NF-118`, in dBm) instead of the best repeater.

ENTER on a repeater opens its card, with its name if exactly one contact matches:
- **Ping**: queue a ping to the repeater now (clears previous TX data)
- **Watch** / **Unwatch**: alert when the repeater goes silent or no longer hears you
- **Probe all**: start a signal probe (see Status Bar)
- **Delete**: remove the repeater from the list and stop watching it (asks first)

ENTER on the empty page starts a probe.

Signal data is kept fresh by a priority-based refresh sweep every 60 seconds: the best repeater (bidirectional, strongest signal) is re-pinged first if stale (>60s), then remaining entries are refreshed if stale (>120s) or previously failed. The best repeater goes first in the ping queue so if it fails, the next-best is tried immediately. Ping responses update both TX and RX signal data. New signal entries are suppressed while a ping is in flight to prevent reply routing from creating spurious entries. Signal entries persist across message sends and probes — new data merges into existing entries rather than replacing them. A repeater that is not in the contacts can't be pinged: the TX value from a probe is shown for five minutes. Manual pings from the card show a visible alert with round-trip time or failure status.

### Radio status

Frequency, spreading factor, bandwidth, coding rate, TX power and the live noise floor.

ENTER, or any direction of the joystick, opens the actions, with more information below them (RSSI and SNR of the last packet, packets received, damaged and sent, and the time spent receiving and sending, all since the start):
- **Radio settings**: the Radio group of the settings. CANCEL returns here
- **Packet log**: the page below

### Packet log

The last 32 packets that were heard, newest first: type, who it was heard from (`D` from the sender itself, `--` not known), RSSI/SNR and age. The list is live while the first row is selected. Moved down, the selection stays on its packet while others arrive; back on the first row the list is live again. ENTER opens the packet: type, route, RSSI, SNR, who it was heard from, path, payload size and age.

Only a flood packet tells which repeater it was heard from. The path of a directly routed packet lists the hops that are still ahead of it (`none left` after the last one). For the same reason only flood packets count for the repeaters in Signals.

### Nearby scan

Active discovery of repeaters and sensors in range. ENTER on the first row scans for 8 seconds, or scans again. The results show the first byte of the public key, the name (or `unknown`) and the SNR.

ENTER on a result opens its card: RX (how well we hear it), TX (how well it heard us), RSSI, hops and type, and for a node in the contacts also the actions of its contact card. Only one scan or signal probe can run at a time.

### GPS

Shows whether the GPS is on, whether it has a fix (or how old the last one is), the satellites, position and altitude (feet), and while moving also speed and heading. With a GPS period set, the header shows it and whether the GPS is active or asleep; `Switch off` means that the GPS is on but the hardware switch of the board is off.

The number of satellites, speed and heading are only shown with a current fix, one that is at most 3 seconds old.

ENTER, or any direction of the joystick, opens the actions:
- **Get one fix now** (after `set ui.gps_action once`, while the GPS is off or asleep): takes a single fix without changing whether the GPS is on. The header shows `One fix` while a GPS that is otherwise off does that
- **Turn GPS on** / **Turn GPS off**: saved
- **Navigation**: the page below

### Navigation

A compass, with an arrow in the direction we are moving (above 2 mph), next to speed (mph) and 16-point heading, maximum speed, trip distance and altitude (feet). Maximum speed and trip count while the GPS is awake and has a current fix (so not between the fixes when a GPS period is set), whichever page is open and also with the display off, until they are reset or the device restarts. They start above 2 mph, so that the drift of a GPS lying still is not counted. When the fix comes back after a gap, the straight line across it is added.

**Waypoint navigation**: "Navigate" on a contact's card, or ENTER on a location a contact has sent, sets a waypoint. Its name is shown in the header and a small ring on the compass marks its direction. The first line has the distance and the time to go at the speed we are getting closer, or the direction while we are not. Without a current fix, the page shows the distance and direction from the last position, and how old that is. CANCEL returns to the card, or to the location that was received.

ENTER, or any direction of the joystick, opens the actions:
- **Turn GPS on**, if it is off. After `set ui.gps_action once`, the same GPS actions as on the GPS page
- **Keep screen on** (On/Off): while this page is open. Off again after leaving it for anything but GPS details or the quick actions.
- **Clear waypoint**
- **Reset trip**: maximum speed and trip distance (asks first)
- **GPS details**: the page above

### Sensors

Live sensor data display (battery voltage, temperature, humidity, pressure, altitude, etc.) from connected sensors.

### Settings

A list of groups, and in each of them the settings with their values. ENTER on a setting:
- switches it **On** or **Off**
- or opens a list to pick from; the present value is marked `current`. CANCEL leaves it as it is
- or opens an editor: UP/DOWN change the number (hold to repeat), ENTER saves it, CANCEL discards it
- or, for what can't be changed here, says where it comes from

| Group | Settings |
|-------|----------|
| **Display** | Screen off (after 15 s to 5 min, or never), Time zone (in half hours, UTC-12 to UTC+14), and what the status bar shows: Voltage in bar (instead of the battery icon), Signal in bar (with repeater ID), Speed in bar |
| **Sound** | Mute (the same as in the quick actions), Beep with app (also beep for messages while the companion app is connected) |
| **Radio** | TX power (-9 to 22 dBm), Automatic pings (measure how well repeaters hear us, and look for them when none is heard), Motion mode, and for information Frequency, Spreading factor, Bandwidth, Coding rate |
| **GPS** | GPS, Advert position (send ours in our adverts, see below), Period (continuous, or a fix every so often with the GPS asleep in between) |
| **Bluetooth** | Bluetooth (on again after a restart), Pairing PIN. Not in the USB build |
| **System** | Name, Version, Built, Battery (voltage), Reboot (asks first) |

**Advert position** Off only keeps the position out of our adverts. It is still sent in telemetry answers to contacts that the app has permitted to see it, in weather requests while the weather follows the GPS, and with "Send location".

"Never" keeps the display on until the battery is empty, and an OLED that always shows the same wears out unevenly.

**Motion mode** (Auto requires GPS): adapts all signal timing constants for mobile use:
- **Off**: Normal stationary timings
- **Auto**: Selects tier based on GPS speed with hysteresis — upshifts to bike at 5 mph / drive at 25 mph, downshifts at 3 mph / 20 mph to prevent GPS jitter from toggling tiers
- **Bike**: Bike tier always active (timings /2)
- **Drive**: Drive tier always active (timings /4)

Affected timings: sweep interval, best/non-best repeater refresh, prune age, fail retry, and probe stale threshold. In drive mode, stale repeaters are pruned at 75s instead of 5 minutes, and new repeaters are discovered in 7.5s sweeps.

## Button Shortcuts

| Action | What it does |
|--------|-------------|
| Hold CANCEL | Home |
| Hold ENTER | Quick actions |
| Long-press the joystick, any direction or ENTER (first 8s after boot) | Enter CLI rescue mode |

## Status Bar

Top bar of the menu and of most pages other than Home:

- **Left zone**: HH:MM clock, GPS satellite icon (bold filled satellite with count when on, outlined/hollow satellite when off), envelope icon (closed with unread count, or open outline when no unread), speed/compass heading (auto-shown when moving). The GPS and Navigation pages show satellites and speed themselves, so there the bar leaves them out.
- **Right zone**: vertical battery icon (or voltage text if enabled), mute icon (when muted), signal indicators (when enabled — fades after 5 minutes of inactivity; shows bar stubs with horizontal dash when no signal data):
  - **RX (▼)**: Shows how well you hear nearby repeaters. Builds up a picture over time as packets arrive — the reading smooths out rather than jumping on every packet. Always shows the most recently heard repeater.
  - **TX (▲)**: Shows how well repeaters hear you. The device automatically pings repeaters it hears to measure this. Shows `?` while waiting for a response, red `X` if the ping failed, green bars when successful.
  - **Arrow blink**: The ▼ and ▲ arrows blink green briefly when a packet is received or sent.
  - **Signal probe**: Choose "Signal probe" in the quick actions (hold ENTER), or "Probe all" on a repeater's card, or press ENTER on an empty Signals page, to send one request that every repeater in range answers within a few seconds. Each one is listed with how well we hear it and how well it heard us, also if it is not in the contacts. No pings are needed. Repeaters limit how often they answer (by default four times in two minutes). Also runs automatically if no packets have been heard for 5 minutes (or sooner in motion mode).
  - **Periodic discovery**: In motion mode, a discovery sweep runs every 120s (normal) / 60s (bike) / 30s (drive) to find new repeaters entering range, even when existing signals are still fresh.

## Companion App Sync

This firmware is compatible with the official MeshCore companion apps (iOS/Android). The device UI and companion app share a single radio:

- Channel messages sent from the app appear in the device message log (with repeat tracking)
- DMs sent from the app appear in the device message log (retries collapse with updated TX count)
- All received messages appear on both simultaneously (device shows notification via envelope icon, no screen interruption)
- Channel messages sent from the device are queued to the app's offline queue
- DMs sent from the device do **not** sync to the app (no outgoing flag in the protocol)

## Building

Requires [PlatformIO](https://platformio.org/):

```bash
pio run -e WioTrackerL1_companion_radio_ble
```

Flash output: `.pio/build/WioTrackerL1_companion_radio_ble/firmware.zip`

## Hardware

- **Device**: Seeed Studio Wio Tracker L1 Pro (nRF52840 + SX1262)
- **Display**: 128x64 OLED
- **Input**: 5-way joystick (UP/DOWN/LEFT/RIGHT/ENTER) + CANCEL button

## Project Structure

- `examples/companion_radio/ui-digitaino/` -- Enhanced UI implementation (selected with `-D DIGITAINO_UI=1`)
- `examples/companion_radio/DigitainoUI.h` -- Base of the enhanced UI: signal table, ping engine, UI hooks
- `examples/companion_radio/MyMesh.cpp` -- Mesh networking + companion app sync
- `src/helpers/ui/companion-*/` -- Upstream's stock UIs, unmodified (used by the other boards)

## Configuration

The quick replies are stored in `/presets.txt` on the device's internal filesystem, one per line (seven lines, up to 47 bytes each; a blank line is an empty slot).

## License

Inherits MIT License from upstream MeshCore project.

## Credits

Built on [MeshCore](https://github.com/ripplebiz/MeshCore) by ripplebiz and contributors.

UI enhancements developed with assistance from Claude (Anthropic).
