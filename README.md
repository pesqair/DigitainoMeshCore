# Digitaino MeshCore Firmware

Custom firmware for the **Wio Tracker L1 Pro** based on [MeshCore](https://github.com/ripplebiz/MeshCore), adding on-device UI features for standalone messaging without needing the companion phone app.

## About This Fork

This is a customized version of MeshCore firmware specifically tailored for personal use on the Wio Tracker L1 Pro. It extends the companion radio example with an enhanced on-device interface.

**Upstream Project:** [MeshCore by ripplebiz](https://github.com/ripplebiz/MeshCore)

## UI Pages

The device starts on the Home page. All other pages are opened from there, either directly from one of its panels or through the menu.

- **Joystick**: move the selection, **ENTER** opens it
- **CANCEL**: up one level; on the Home page it opens the menu
- **Hold CANCEL** (1 s): back to Home from anywhere (except while the composer holds text, so a draft is never lost)
- **Hold ENTER** (1 s): quick actions from any page except the composer: mute, GPS, signal probe, send advert, power off

### Home

Four panels: **Messages** (unread count, the two conversations that last received something, with the age of that message), **Signals** (up to four repeaters, best first, with RX/TX bars and age), **Position** (GPS satellites, speed and heading, Bluetooth state or the pairing PIN) and **Weather** (current weather, or an alert covering your position; node name and date in builds without weather). Clock, mute and battery are in the top left corner. The joystick moves between the panels and ENTER opens the page behind the selected one.

### Menu

Messages (Chats, Quick messages), Mesh nodes (Contacts, Signals, Nearby scan, Recently heard, Send advert), Weather, Location (GPS, Navigation), Radio (Radio status, Packet log), Settings and Power off (asks first). The date is shown in its header.

### Messages

Scrollable message log with channel filtering (LEFT/RIGHT to cycle filters). Messages are displayed oldest-at-top / newest-at-bottom. In channel-specific views, the redundant channel name is omitted from each line to save space. Delivery status, repeat counts, and last-hop hash prefixes are shown. Prefix stays fixed while message text scrolls horizontally on selection. A dim `...` hint appears at the bottom when on the last message to indicate compose is below.

**Quick-Send Compose** (DOWN past last message, or UP dismisses back):
- In a filtered channel/DM tab: opens an overlay with `[Keyboard]` (full compose) and preset quick messages for one-tap sending
- In the "All" tab: opens a Channel/DM chooser, then proceeds to channel or contact selection and compose
- After sending, the message list scrolls to the latest message and returns to the matching filter tab

**Message Detail** (ENTER on a message):
- Full word-wrapped text (up to 160 characters), timestamp, sender/recipient, hop count
- Signal info (RSSI and SNR) for received messages
- Path chain with per-repeater selection (LEFT/RIGHT to highlight individual hops)
- Sent message tracking: repeat count, heard-by repeater list with per-repeater signal
- DM delivery receipts (Delivered / Pending)
- Reply options: Reply on channel, Reply DM, or Resend

### Quick Msg

Preset quick messages loaded from `/presets.txt` on the device filesystem (one per line). Includes options to compose custom messages, reply DM, send GPS coordinates, and send to channels. Presets can be added, edited, and deleted from the menu.

### Contacts

Contact list sorted by most recently heard, with favorites shown first (marked with `*`). Filter by type using LEFT/RIGHT: All, Contacts, or Repeaters.

Each contact shows hash prefix (`<XX>`), name, type suffix (`[D]`irect, `[N]` hops, `[R:D]` repeater direct, `[R:N]` repeater hops, `[Rm]` room, `[S]` sensor), and last-heard age.

**Contact Actions** (ENTER on a contact):
- **Chat nodes**: Send DM, Find Path, Telemetry, Send GPS, Request Location, Navigate
- **Repeaters**: Ping, Find Path, Telemetry, Status, Navigate (if GPS available)
- **Sensors**: Find Path, Telemetry, Navigate (if GPS available)
- Cached info displayed below actions: last heard, path/signal, battery, temperature, uptime

**Ping Repeater**: Sends a trace packet to a repeater and measures round-trip time, signal strength in both directions (how well the repeater heard you, and how well you heard the repeater). Available for repeater-type contacts in both Contacts and Nearby views.

All async operations (path discovery, telemetry, status, ping, location requests) show a waiting state with timeout.

### Recent

List of recently heard nodes with names and time since last heard.

### Signals

Dedicated view of all tracked repeater signal entries, sorted by most recently heard (youngest at top). Each row shows the repeater hex ID, RX signal bars (▼) and TX signal bars (▲) using the same visual style as the status bar, packet counts (rx/tx, matching bar order), and age. Columns are fixed-width so entries stay aligned regardless of missing data. TX column shows green bars when ping succeeded, red `X` when failed, or flashing `?` when a ping is in flight (steady `?` when idle/unknown).

**Actions** (ENTER on a signal entry):
- **Ping**: Queue an immediate ping to the repeater (clears previous TX data)
- **Delete**: Remove the signal entry from the list

Detail view shows repeater name (if in contacts), RX/TX SNR in dB, packet counts, RTT, and age. Scrollable with UP/DOWN to see all details.

Signal data is kept fresh by a priority-based refresh sweep every 60 seconds: the best repeater (bidirectional, strongest signal) is re-pinged first if stale (>60s), then remaining entries are refreshed if stale (>120s) or previously failed. The best repeater goes first in the ping queue so if it fails, the next-best is tried immediately. Ping responses update both TX and RX signal data. New signal entries are suppressed while a ping is in flight to prevent reply routing from creating spurious entries. Signal entries persist across message sends and probes — new data merges into existing entries rather than replacing them. Manual pings from the detail view show a visible alert with round-trip time or failure status.

### Packets

Raw packet log showing packet type, first hop, RSSI, SNR, and age. Press ENTER for detail view with full type name, route type, signal info, path chain, and payload size. UP/DOWN to scroll through packets and detail items.

### Radio

Displays current radio configuration: frequency, spreading factor, bandwidth, coding rate, TX power, and noise floor.

### Nearby

Active discovery of nearby repeaters and sensors. Press ENTER to scan; results appear within 8 seconds. Shows discovered nodes with hash prefix, name (or `<XX> ???` if unknown), and SNR.

ENTER on a result opens the action menu (same as Contacts) if the node is in the contact database. Press RIGHT to rescan at any time.

### GPS

GPS status display: on/off state, fix status, satellite count, position, and altitude. Press ENTER to toggle GPS on/off.

### Navigation

Full-screen compass rose with heading arrow and 16-point cardinal direction. Displays speed/max speed (mph), altitude (feet), satellite count, and odometer.

**Waypoint navigation**: When a waypoint is set (from a contact location request or the Navigate action), shows target name, distance, bearing arrow, and ETA based on velocity made good.

- UP: Toggle screen lock (keeps display on)
- DOWN: Clear waypoint / reset trip (max speed and odometer)

### Sensors

Live sensor data display (battery voltage, temperature, humidity, pressure, altitude, etc.) from connected sensors.

### Settings

Toggle options: GMT offset (LEFT/RIGHT to adjust -12 to +14, applies to clock and message timestamps), battery voltage display (text instead of icon), signal bars (with repeater ID), speed HUD, beep w/ BLE (play buzzer for incoming messages even when companion app is connected), Auto TX check, motion mode (GPS required), Bluetooth, and GPS.

**Motion Mode** (requires GPS): Adapts all signal timing constants for mobile use. Four settings cycled with ENTER:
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

- **Left zone**: HH:MM clock, GPS satellite icon (bold filled satellite with count when on, outlined/hollow satellite when off), envelope icon (closed with unread count, or open outline when no unread), speed/compass heading (auto-shown when moving)
- **Right zone**: vertical battery icon (or voltage text if enabled), mute icon (when buzzer is off), signal indicators (when enabled — fades after 5 minutes of inactivity; shows bar stubs with horizontal dash when no signal data):
  - **RX (▼)**: Shows how well you hear nearby repeaters. Builds up a picture over time as packets arrive — the reading smooths out rather than jumping on every packet. Always shows the most recently heard repeater.
  - **TX (▲)**: Shows how well repeaters hear you. The device automatically pings repeaters it hears to measure this. Shows `?` while waiting for a response, red `X` if the ping failed, green bars when successful.
  - **Arrow blink**: The ▼ and ▲ arrows blink green briefly when a packet is received or sent.
  - **Signal probe**: Choose "Signal probe" in the quick actions (hold ENTER), or press ENTER on an empty Signals page, to do a full scan for nearby repeaters and ping each one. Also runs automatically if no packets have been heard for 5 minutes (or sooner in motion mode).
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

Create `/presets.txt` on the device's internal filesystem (one message per line) to customize quick message presets.

## License

Inherits MIT License from upstream MeshCore project.

## Credits

Built on [MeshCore](https://github.com/ripplebiz/MeshCore) by ripplebiz and contributors.

UI enhancements developed with assistance from Claude (Anthropic).
