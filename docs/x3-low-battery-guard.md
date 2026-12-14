# X3 low-battery guard

X3 only (`lib/hal/X3BatteryGuard.*`, `src/util/LowBatteryGuard.*`); X4 and the
simulator are unchanged. It reads BQ27220 standard commands only and never
changes gauge protection, charging or OTP.

## Levels

| Level | Source (BatteryStatus 0x0A, Voltage 0x08) |
| --- | --- |
| Critical | SYSDWN (bit 1) or FD (bit 15), or voltage ≤ 3100 mV |
| Low | TDA (bit 2), or voltage ≤ 3450 mV |
| Normal | a complete reading with neither |
| Unknown | bus failure, OperationStatus INITCOMP (bit 5) clear, or a partial reading without an alarm |

A cold-booted gauge reports a 3700 mV placeholder with INITCOMP clear; nothing
in such a reading counts. Every register is read up to 3 times. An alarm in a
partial reading (flags or voltage missing) still raises the level, but only a
complete reading (INITCOMP set, CONFIG UPDATE clear, flags and voltage read)
can be Normal or lower the retained level. Leaving Low needs ≥ 3550 mV.
Charging current is never taken as a safe voltage. The level is kept in
RTC memory across deep sleep; a power-on starts from Unknown.

## Gates

- **Every boot path** (timer, button, cold, USB, flash, restart) checks right
  after `gpio`/`powerManager` begin, before the tilt sensor, clock, SD, display
  or WiFi. Boot waits at most 2 s for INITCOMP and first closes a gauge an
  interrupted capacity load left in CONFIG UPDATE (exit and seal only); that
  outcome is passed to diagnostics `begin()` in the same boot, which low or
  critical timer wakes never reach.
- **Critical** returns to deep sleep at once, charging or not (the charger
  works in sleep; the button boots once SYSDWN/FD clear), including the first
  boot of an OTA image, which then stays unconfirmed. Awake, the main loop
  checks every 15 s (3 s once Low, Critical or untrusted, and at once after an
  automatic sync used the radio) at the top of the loop, before diagnostics
  writes, never waiting for a render or reading during a capacity load. It
  closes an active capacity load and sleeps without sleep screen, sync, timer
  or any SD/state write, unless an OTA or SD firmware write is in progress.
- **After a sync** (interactive sleep and timer wake), once the radio is off,
  the battery is read again before the receipt, diagnostics write and timer:
  Critical sleeps with none of them; Low or an unreadable gauge arms no timer
  and the receipt records 0.
- **Unattended work** (timer wakes, automatic open/close/sleep BookOrbit sync)
  needs a trusted Normal reading. `ProgressSyncNetwork::connect()` refuses an
  automatic batch before the radio starts; manual sync is refused only at
  Critical. `HalPowerManager::startDeepSleep()` arms no timer otherwise, for
  every sleep path; an unreadable gauge after a healthy reading keeps the
  cadence for at most 2 wakes. Low timer wakes touch no SD.
- **Low** (TDA): once per episode, when no render is pending and no firmware
  is being written, every open reader's debounced position (EPUB, XTC, TXT,
  stacked included) and the boot routing are saved and a "Low battery -
  please charge" prompt is drawn; a failed save is logged as such. Sleep at Low draws the prompt over the sleep
  screen after the clean Quick Resume frame was saved, so resume restores the
  page and shows the prompt again.
- **Capacity load**: only on a trusted Normal reading.

## Host checks

`X3BatteryGuardTest` covers the policy, the reference discharge episode, the
cold-boot placeholder, fault injection and the timer gate. To replay a real
`battery.log` (kept outside Git) through the production policy:

```sh
X3_BATTERY_REPLAY=/path/to/battery.log \
  <build>/x3_battery_guard/X3BatteryGuardTest --gtest_filter='*Replay*'
```

It prints one line per boot (level, sync, sleep) and checks the invariants.
