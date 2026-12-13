<p align="right">
  <a href="README.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# Pocket Password Card

Pocket Password Card turns FoloToy AI Passport into an offline derived-password
card. The device keeps one fixed 8 × 10 character grid derived from a 128-bit
seed, and every site is just a position on that grid: no password is ever
stored, nothing goes online, and the same seed rebuilds the identical card on
any unit. Version 1.3 adds a computer link (manage sites from a browser or a
command-line tool over the USB cable or Bluetooth), a print-ready wallet card,
and the night-blue palette.

## How it works

1. On first boot the device generates a 128-bit seed with `esp_fill_random` and
   expands it into a fixed 8 × 10 character grid over a 55-character
   unambiguous alphabet (no `0/O/o`, `1/l/I/i`). The seed is kept in one NVS
   blob on the device.
2. A site stores only row + column + length + mode. Its password is the run of
   that many cells starting at that position on the 80-cell stream, wrapping
   past the end; passwords run 4-16 characters.
3. PIN mode derives 4-6 pure digits from a stream keyed by the same seed, the
   site position and a `PIN1` domain tag, so a PIN is rebuildable on any unit
   but never printed on the card.
4. Passwords stay masked by default. OK reveals for 8 seconds with a shrinking
   countdown bar, then re-masks itself; any other key masks instantly.

## Computer link

Settings has a computer link page. While the page is open, both channels work
at the same time and the device stays awake; press any key to leave.

- Companion web page:
  <https://arthas276.github.io/ai-passport/pwcard_ble.html> - open it in Chrome
  or Edge (on phones, Android Chrome only). The page source is
  [`tools/pwcard_ble.html`](tools/pwcard_ble.html) in this branch. The page and
  the command-line tool below can list, add, edit and delete sites, export and
  restore backups, and generate a print-ready, business-card size wallet card:
  a title, the 8 × 10 grid with column headers and row numbers, and an
  optional checksum footer.
- Cable (Web Serial): plug in the USB data cable, click connect, and pick the
  device's serial port in the browser dialog. No pairing needed.
- Bluetooth (Web Bluetooth): the link is encrypted and pairings are saved - up
  to 3 devices, the oldest replaced when full. Windows cannot start pairing
  from a web page: pair `PWCARD-LINK` in the Windows Bluetooth settings first,
  then connect from the page; do not click "already paired, continue" before
  pairing - it will not connect, and it can leave the system's Bluetooth
  pairing out of order for a while. On a computer, the USB cable is the
  simpler route. On Android the page waits for the pairing,
  up to 20 seconds (not yet verified on a real Android device).
- Command line: [`tools/pwcard_tool.py`](tools/pwcard_tool.py) needs Python 3
  and pyserial. Run it from the repository's `tools/` directory, for example
  `python pwcard_tool.py --port COM3 list`, with the computer link page open on
  the device.

Product requirements and behavior details: [`docs/PRD_PWCARD.md`](docs/PRD_PWCARD.md)
(Simplified Chinese: [`docs/PRD_PWCARD.zh_CN.md`](docs/PRD_PWCARD.zh_CN.md)).

## Privacy and safety

- Passwords are derived on the device from the seed and the site parameters.
  The card works fully offline; nothing is uploaded.
- The seed stays on the device; it leaves only as plaintext when you
  explicitly export a backup, so keep backup files safe.
- Bluetooth replies are sent only on an encrypted link, so an unpaired device
  cannot listen in.
- The printable wallet card carries a title, the grid and an optional
  checksum footer: it never prints PIN values, never prints a site list, and
  never prints the seed.

This is protection against shoulder-surfing and casual flipping through the
device, not a password manager replacement and not coercion-resistant.

## Compatibility

- FoloToy AI Passport standard devices (ESP32-C3, 8 MB Flash).
- Data saved by v1.0/v1.2 migrates automatically and every old password derives
  bit-identically.
- Upgrade with care: only a segmented flash (bootloader, partition table and
  application written at their own addresses, for example `idf.py flash`)
  preserves stored data. A merged image written whole from `0x0` overwrites
  the NVS partition: the seed, the sites and the Bluetooth pairing records are
  all cleared. Export a backup over the computer link before upgrading.
- After a full-image flash, the device treats the empty store as a normal
  first boot. When existing data cannot be read, the device stops at a
  storage-unavailable page and rebuilds only after you confirm; it never wipes
  data automatically.
- When the device has lost its pairing records, remove `PWCARD-LINK` from the
  system's Bluetooth list and pair again.

## Build and install

Use ESP-IDF 5.5.3 and follow the repository's
[build and test guide](docs/development/engineering/build-and-test.md)
(Simplified Chinese:
[`build-and-test.zh_CN.md`](docs/development/engineering/build-and-test.zh_CN.md)):

```bash
source /path/to/esp-idf/export.sh
./tools/validate.sh --firmware   # build and verify the merged 0x0 image (isolated temp build dir, clean sdkconfig)
idf.py set-target esp32c3        # optional: fresh checkout, only when you will use idf.py directly
```

Flash the verified merged image `build/FoloToy-AI-Passport-full.bin` from
`0x0` (see the
[environment setup guide](docs/development/engineering/environment-setup.md),
Simplified Chinese:
[`environment-setup.zh_CN.md`](docs/development/engineering/environment-setup.zh_CN.md)):

```bash
python -m esptool --chip esp32c3 -p <port> -b 460800 \
    write-flash 0x0 build/FoloToy-AI-Passport-full.bin
```

Publish and install only the merged `build/FoloToy-AI-Passport-full.bin`; the
application-only `build/FoloToy-AI-Passport.bin` does not contain the
bootloader and partition table. Writing the merged image can reset NVS - on a
device with existing data, export a backup first or use a segmented
`idf.py flash`; do not run `erase-flash` as a routine step.

## Release

- Current release: v1.3 (community revision 8290).
- Community listing: <https://ai-passport.folotoy.cn/plays/?slug=community-008b1882>
- Source: `arthas276/ai-passport`, branch `feature/pwcard`
  (<https://github.com/arthas276/ai-passport/tree/feature/pwcard>).
