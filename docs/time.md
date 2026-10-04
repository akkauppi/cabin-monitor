# Clock provenance and RTC

The firmware keeps acquisition intervals, sensor ages, retry delays and window boundaries in boot-relative monotonic milliseconds. Calendar time is UTC. A timestamp is never filled from upload or receipt time. A new random boot identifier scopes monotonic offsets; observation identifiers remain independent of the wall clock.

## Sources and hardware assumptions

Reviewed 2 October 2026 against [NXP PCF85063A Rev. 7.3, 14 July 2026](https://www.nxp.com/docs/en/data-sheet/PCF85063A.pdf), sections 7.2–7.4 and 8, and the [Waveshare peripheral pin table](https://docs.waveshare.com/ESP32-ESPHome-Tutorials/Example-RLCD-Voice). The board ledger and pinned schematic are in [hardware.md](hardware.md). No NXP source code is copied; the driver and codec are original MIT code.

The PCF85063A uses seven-bit address `0x51` (wire addresses `0xa2`/`0xa3`) on SDA GPIO13 / SCL GPIO14. Registers `0x04..0x0a` hold seconds through year; time fields use BCD. Read all seven in one burst to prevent rollover inconsistencies. The seconds register's OS bit reports lost clock integrity; Control_1 STOP halts the clock, and its 12_24 bit selects hour mode. The firmware requires 24-hour mode. NXP specifies two-digit years and leap compensation; the application restricts dates to 2024–2099. The optional weekday uses Sunday = 0. These are documentation findings, not a board test.

I²C calls use the actual ESP-IDF v5.5.2 `esp_driver_i2c` master interface, 100 kHz bus speed and 100 ms transaction/mutex timeouts. `cabin_board_rtc_init()` creates the bus/device without changing the RTC. `read()` rejects OS, STOP, test/12-hour mode, invalid BCD, invalid calendar dates and unsupported years. Reserved time bits must be zero. It reports transport errors separately from an invalid clock. Audio devices on the shared bus are not initialized.

A plausible RTC date alone does not prove a previous application set UTC correctly. The application trusts boot RTC time only after this installation has recorded its own successful network-to-RTC initialization in NVS. Resetting configuration removes that provenance. An oscillator-stop indication still invalidates a previously initialized RTC. RTC health and backup behavior need physical validation.

Only an accepted network anchor can call `cabin_board_rtc_write_network()`. The write preserves the existing crystal load-capacitance selection, sets STOP, writes the whole UTC calendar, restarts, and validates readback including OS. A failed partial calendar write leaves STOP set where possible. Boot never sets a demonstration date or clears OS to make an invalid reading appear valid. Network and RTC writes run outside BLE callbacks; the application schedules RTC/NVS work outside the SNTP notification callback.

## Record creation

`cabin_time` is a platform-independent C module. The application serializes access to its clock and copies a snapshot when opening a window. Its journal encoding preserves these quality values:

| Value | Name            | Meaning                                                                                                                                      |
| ----- | --------------- | -------------------------------------------------------------------------------------------------------------------------------------------- |
| 0     | `unknown`       | No defensible UTC mapping for this entire window; retain boot ID and monotonic offsets.                                                      |
| 1     | `synchronized`  | A network anchor establishes this window's UTC mapping. This label does not promise ongoing network availability or measured accuracy.       |
| 2     | `rtc`           | A validated, installation-initialized RTC establishes UTC at boot. Drift and backup endurance remain unmeasured.                             |
| 3     | `reconstructed` | A first network anchor within this same boot permits mapping an unfinished, previously unknown window before it becomes an immutable record. |

An anchor contains UTC milliseconds, monotonic milliseconds, boot identifier, source, generation and caller-supplied uncertainty. An ordinary SNTP update within one second of the existing mapping keeps the original anchor and generation. A larger cumulative correction or source change creates a new generation. A window straddling that change becomes time-unknown; the application closes it promptly and opens the next window with the new anchor. Firmware 0.4.3 also requires acknowledgement of a dated measurement from the current boot before accepting a pending OTA image. Backward and forward corrections therefore cannot reverse a window duration or change its identifier. The one-second tolerance is a continuity policy, not a claim of network accuracy.

Reconstruction is deliberately narrow: only the first synchronized anchor, the same boot, a window no longer than ten minutes, an anchor within that window, and caller-accepted uncertainty no larger than five seconds. These are policy limits, not measured hardware error bounds. `UINT32_MAX` uncertainty disables reconstruction when the caller has no defensible bound. SNTP's receipt of a date alone is not an uncertainty measurement. The current application uses that conservative unknown-uncertainty setting. RTC-based anchors cannot reconstruct earlier unknown windows.

Already-finalized records remain byte-for-byte immutable, including unknown timestamps, across retries and reboot. The helper never edits records. Unknown history stays available with boot-relative offsets; it cannot be drawn at fabricated wall times or used as fresh live alert evidence. A future separately versioned reconstruction annotation would need its own provenance and database semantics; it is not implemented.

Do not bypass TLS certificate validation when time is unknown. Network-time bootstrap and valid installation-initialized RTC time can establish a clock for normal certificate verification. SNTP currently uses the platform's ordinary network-time service; authenticated time and resistance to a hostile local network are not claimed.

## Validation

The backend stores hourly buckets by UTC and daily summaries by the site's
`Europe/Helsinki` calendar boundaries. On 25 October 2026, `03:30 UTC+3` and
`03:30 UTC+2` are different instants and different hourly buckets; both contribute
to the same 25-hour daily summary. Spring days can contain 23 hours. Minima,
maxima, counts and sums include the actual observations in those boundaries.
The graph is positioned by UTC timestamps, and detailed timestamps and short
chart-axis labels include the UTC offset to distinguish the repeated hour.
The dashboard's age calculations use server UTC, not local clock labels.
The scheduled Finnish change is 04:00 back to 03:00 on 25 October; see the
[2026 Traficom notice](https://www.traficom.fi/files/media/file/TM_2026_8_FI_0.pdf).

The Node tests cover both day lengths, repeated-hour ingestion/retries,
separate hourly extrema, the combined daily summary, latest-reading ordering
and freshness across the autumn transition. Browser tests exercise repeated-hour
inspection in both owner and family views at phone width. The firmware tests
below check UTC continuity at both 2026 transitions. These are automated
transition tests; the unattended device has not yet crossed the autumn change.

Run:

```sh
sh firmware/tests/time.sh
```

On the host, both binaries pass with AddressSanitizer, UndefinedBehaviorSanitizer and compiler warnings treated as errors:

- Known calendar vectors, every supported UTC date (27,759 dates, three times each), leap-day/month/year bounds, malformed BCD, unavailable oscillator, stopped/test/12-hour clock and unsupported dates.
- Unknown clocks, mismatched boot IDs, range/overflow boundaries, accepted/refused reconstruction, correction generations and continuous routine synchronization.
- UTC ticks spanning the Europe/Helsinki spring/autumn DST changes. The module has no local-time conversion; these tests do not validate browser timezone rendering.
- A modeled I²C transport verifies read-only initialization, coherent calendar reads, timeout propagation, mutex release, failure at every network-write step and interrupted writes after each calendar byte. A partial calendar cannot be accepted while STOP remains asserted.

The I²C test uses an explicitly limited host fixture, not the ESP-IDF driver or a physical RTC. Firmware compilation is recorded by the main validation ledger. The application has operated on the target board, including a battery-disconnected restart, but dedicated RTC transport/readback, crystal configuration, drift and backup-cell tests remain unmeasured. That cold-start result does not isolate RTC behavior from subsequent network synchronization. No battery or clock-accuracy measurement is inferred from passing these tests.
