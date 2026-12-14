# X3 zh-TW releases

Run `python3 scripts/release_x3_zh_tw.py` from a clean checkout. The only
untracked exception is `test/build_host/`; tracked changes there still block.
Use `--cold` to recover the private SDK cache. No push or publication occurs.

The script keeps only mutable Arduino framework sources and ESP32-C3 SDK
outputs in `.release-sdk/.platformio/packages/`. On macOS, other installed
packages (including the toolchain and ESP-IDF source) are shared through
symlinks. The native `sandbox-exec` kernel policy denies writes to
`~/.platformio` and the submodule, including writes through those symlinks.
Other hosts use physical package copies. A separate private Python tool
environment is retained across cold builds; no full tools mirror is needed.

Copied SDK files are **untrusted seed inputs**. Removing only the private
custom-output stamp selects pioarduino's fresh-SDK compilation branch, avoiding
reinstallation/download of its entire multi-target package. A minimal Arduino
driver must successfully compile and copy the configured ESP-IDF archives
before a manifest can be recorded. Normal warm PlatformIO builds write the
Arduino build recipe even when they restore it afterward; using the global
mutable framework directly would violate the no-third-party-writes contract.
The app project uses symlinks to owned sources and the existing submodule;
generated scaffold, libraries, build output and logs remain under
`.release-sdk/`. Do not run another build against that private project.
SCons uses its normal build-directory signature database; no second object
cache is configured.

The SDK key covers effective SDK/board/compiler options (excluding only the
product version and app link wrapper flags), partition contents, root
`sdkconfig*` inputs, the SDK recipe, PlatformIO core version, and content hashes
of the installed platform and packages, including frameworks and toolchain.
Root `sdkconfig*` files are monitored/invalidation inputs; the controlled SDK
driver generates its effective sdkconfig from `custom_sdkconfig`, as the
pioarduino builder does on a fresh project. Its resulting defaults/sdkconfig,
private platform and complete package file inventory are sealed and rehashed
before reuse. A missing/incomplete manifest or changed key/artifact forces a
cold build. The manifest is a local integrity/provenance record, not a signed
attestation against an attacker who can replace both manifest and artifacts.
The digest cache also has an integrity checksum. Inventories enumerate files
and symlink targets on every check, reusing SHA-256 only when path, device,
inode, size, nanosecond mtime and nanosecond ctime agree. New or changed files
are rehashed. This models accidental stale/corrupt build state, not an attacker
who can preserve all filesystem metadata. Cache implementation changes are
separate from the fingerprint of the actual SDK build recipe.

`project_app_descriptor.py` compiles one project C object against the installed
ESP-IDF header. ABI static assertions, the strong ELF symbol, image offset 32,
unique descriptor magic, full Git HEAD marker, exact Git describe, runtime
version and ELF SHA256 are independent release checks. No bytes of the ELF or
firmware image are patched. IDF 5.5.2's archive symbol is weak; linker garbage
collection must remove its superseded descriptor section. The final image
guard refuses a future toolchain/SDK that does not do so.

HEAD or tags changing rewrites only the generated descriptor C source. Product
source/version changes follow ordinary SCons dependencies. SDK identity does
not contain HEAD, Git describe or product version. A watcher plus final checks
reject root HEAD/config/cleanliness/submodule changes during the build. The
submodule's recorded pointer and actual checkout must agree. Exact tags and
detached HEAD are supported; descriptions over the ABI's 31-byte limit fail.

Tar/gzip timestamps, modes, owners and member order are fixed. The project
firmware-update log uses the product version instead of compilation time, and
generated web gzip data uses mtime zero. SDK compilation uses a fixed
`SOURCE_DATE_EPOCH=0`. Repeated warm releases should be byte-identical. This
does not promise reproducible ELF debug paths across different checkout paths,
host/Python/tool versions, or separately downloaded upstream packages.
The wolfSSL patcher, HTML generator and i18n generator compare output bytes
before writing; JPEGDEC checks whether each patch is already applied. Repeated
pre-build runs preserve generated-file mtimes as well as contents.

Validation:

```sh
python3 -m unittest discover -s scripts -p 'test_release*.py'
cmake --build test/build_host -j 8
ctest --test-dir test/build_host --output-on-failure
python3 scripts/release_x3_zh_tw.py --cold
python3 scripts/release_x3_zh_tw.py
```

`.release-sdk/last-release.json` records identity, firmware/tar hashes,
RAM/Flash and elapsed times. `cold.log` and `app.log` retain compiler evidence.
The release artifact is under `dist/`; Ruby owns hardware acceptance and any
subsequent push/merge/publication.

## X3 battery diagnostic builds

The application-owned X3 HAL samples SOC on the main task at most once per
1,500 ms while awake. Rendering reads an atomic percentage cache. A raw SOC
above 100 or failed/short I2C transfer retains the last accepted percentage;
valid 0 through 100 is accepted immediately, including a 90 to 4 jump. Before
any valid reading, the numeric UI API still returns 0; the trace identifies
this as `accepted=-1`, not a proven empty battery. The last accepted SOC is
kept in `RTC_DATA_ATTR` across deep sleep and reinitialized on other resets.
Apart from the capacity load below, no gauge reset, configuration,
calibration, unseal or MAC commands are used. The pinned SDK is unchanged;
X3 bypasses its percentage-clamping API.

### X3 gauge capacity load

The X3's cell is 650 mAh, but its BQ27220 can report TI's 3000 mAh defaults
for Design Capacity and FullChargeCapacity, which makes SOC drop fast late in
discharge (for example 81 to 3 percent with EDV flags). The HAL adapts the loader from
Free-Ink/freeink-sdk #132 (c664d9d), as used by CrossPoint #3730. It writes
650 mAh into RAM Data Memory only (Learned FCC 0x929D and Design Capacity
0x929F), using the upstream key timing, big-endian words, checksum delta and
block reselection. Then it exits CONFIG UPDATE with reinit and seals. It does
not change chemistry, voltage/EDV thresholds, the charger or OTP, and it does
not program anything permanently.

The load runs when Design Capacity reads 3000, or when it reads 650 and
FullChargeCapacity reads above 812. Any other Design Capacity, or 650 with a
learned FCC between 1 and 812, is left alone, sealed or not. The load runs
once per boot from the awake main loop, one short step per call under a
nonblocking render lock, and takes about 8 seconds. Keys start at the step the
security state needs: full sequence when SEALED, full-access keys when
UNSEALED (the shipped state). Exit and seal are status-driven and retried
within a bound. The loader never seals while CFGUPDATE is set, and after
ENTER_CFG_UPDATE it only trusts a clear CFGUPDATE reading once the flag has
been seen set, or after 2 seconds (TRM 2.2.21).

Sleep during a load closes it before the sleep sample, bounded to about 7
seconds plus up to about 3 seconds of sealed readbacks. At boot, timer wakes
included, a gauge left in CONFIG UPDATE or FULL
ACCESS with Design Capacity 3000 or 650 is only exited and sealed, never
reprogrammed. UNSEALED alone is never touched at boot. Any further load waits
for the awake main loop. A load that still fails after its in-boot retries
retries on the next boot.

Every Loaded, whether from the awake loader, a sleep-time close or a boot
recovery, needs two agreeing readbacks of design 650 and a sane FCC, each
sealed and out of CONFIG UPDATE, polled for up to about 3 seconds because FCC
can lag the reinit. A load that leaves design 650 with FCC still above 812 (the
650/3000 partial seen after cold boots) is retried in the same boot, 5 seconds
later; such a load always exits with reinit, because Learned FCC may already
hold 650 with FCC not yet reinitialized from it. An FCC that reads sane in the
retry gap is re-verified the same way, never trusted from one read. Loads and
re-verifications together are at most 3 per boot. A
learned FCC such as 522 is never touched. No load starts, and one not yet
writing Data Memory closes, unless the low-battery guard's last complete
reading was Normal (see [X3 low-battery guard](../x3-low-battery-guard.md)).

Outcomes are logged as `BAT X3 gauge capacity loaded|unchanged|failed` or
`... recovery loaded|closed|failed`, including a recovery the low-battery
guard's boot check ran before SD was up. A normal sleep while the sealed
readback runs or waits to retry logs `... verification interrupted by sleep`;
it is not Loaded, is not finished or retried then, and the next boot checks
again (critical sleeps log nothing). Any outcome except unchanged requests a
`battery.log` record with event 128. That record's `design_mah`, `fcc_mah` and `op` are the
readback: after a successful load, `design_mah=650` and `op` has bit 10 clear
and bits 2:1 set (sealed).

Read-only BQ27220 registers were checked against TI's BQ27220 TRM,
SLUUBD4A (November 2022), sections 2.6–2.10, 2.21, 2.27–2.28:
https://www.ti.com/document-viewer/lit/html/SLUUBD4

| Field | Address | Meaning |
| --- | --- | --- |
| Voltage | 0x08 | unsigned mV |
| BatteryStatus | 0x0A | raw status word |
| Current | 0x0C | signed instantaneous mA, positive into battery |
| RemainingCapacity | 0x10 | unsigned mAh |
| FullChargeCapacity | 0x12 | unsigned compensated mAh |
| StateOfCharge | 0x2C | unsigned percent, valid 0–100 |
| OperationStatus | 0x3A | raw operational flags |
| DesignCapacity | 0x3C | unsigned mAh |

`/.crosspoint/battery.log` and `/.crosspoint/battery.1.log` on SD are bounded
to 32 KiB each during normal operation. Retrieve **both** files, including
the hidden `.crosspoint` directory. They contain firmware identity, a random
boot correlation ID, reset/wake causes, deep-sleep cycle, 64-bit uptime,
fresh RTC timestamp validity, raw/accepted/previous SOC and each field's
read error. `ma=0 ma_err!=0` means unknown current, not a measured zero.
`usb_known=0 usb=-1` is intentional: X3's existing USB indication is only a
positive-current proxy, which cannot prove cable presence at full charge.
`charge_inferred` records that proxy from the diagnostic current sample.

Events are bit flags: boot=1, periodic=2, jump of at least 20 percentage
points=4, SOC error transition=8, SOC recovery=16, existing USB proxy
change=32, sleep preparation=64, capacity load outcome=128. Error codes: 0=valid, 1–5=Wire transmit
error, 6=short/failed read (including a read timeout), 7=SOC above 100,
8=bus unavailable/not sampled. Raw SOC is retained for error 7; transfer
failures serialize raw as -1. Other register values are raw readbacks;
transport success does not establish a physically correct gauge estimate.

Detailed snapshots occur on events and every 30 seconds awake. Pending USB
events coalesce until the next SOC poll. Routine SD attempts are separated by
5 seconds, or 30 seconds after failure. One fixed pending snapshot gives
priority to Jump, then SOC error, then recovery/USB/capacity, then boot/sleep, then
periodic. Equal priority retains the first snapshot. `lost` and `lost_events`
count omitted snapshots and their combined event bits; a sleep cannot replace
a pending jump. Sleep preparation may flush a pending record and one fresh
sleep sample, unless a failed SD write is still in its retry cooldown.

Sampling takes a nonblocking existing render lock to exclude the renderer's
RTC/USB Wire access, including reading the Wire receive buffer after its
internal transaction lock releases. A busy renderer defers polling; a busy
sleep render may prevent the final sample. SD operations occur on main after
releasing the render lock and use the existing serialized HalStorage/HalFile.
There are no new wake timers, background tasks or reads while asleep.
An existing headless timer wake may record boot/sleep while already awake.
An unavailable SD keeps one bounded pending snapshot and never blocks boot
for a retry loop. Failed rotation preserves the active file. Each record
starts with a newline to separate a previous torn append; readers should
ignore incomplete lines. Sudden power loss can still lose the final record
or damage FAT metadata, so files are evidence, not a transactional journal.

The guarded release remains parent-only (see `x3-ota.md`). Firmware installation
and real battery behavior require physical acceptance; a successful build
does not establish the cause of the reported 90% to 4% reading.
