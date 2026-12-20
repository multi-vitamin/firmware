# hwfly-nx Firmware (v0.7.2 Bug-Fix Fork)

An open-source stability and bug-fix fork of [hwfly-nx/firmware](https://github.com/hwfly-nx/firmware) (`v0.7.2`, originally based on Spacecraft-NX) for **GD32F350 + QFN FPGA** modchips (**SX Core / SX Lite / flashable HWFLY**).

This fork keeps the upstream `0.7.2` (`0x000702`) firmware version and full `hwfly-toolbox` ABI compatibility. All bug fixes, audits, and multi-round rechecks were developed and verified with **Gemini Neon** and **GPT-6.3 Astra**.

> **Hardware Compatibility**
> - **Supported:** Flashable HWFLY & SX Core / SX Lite boards using **GD32F350 MCU + QFN FPGA**.
> - **Not Supported:** Unflashable BGA FPGA chips, RP2040 / Picofly, or Instinct-NX boards.

---

## Key Fixes Over Stock v0.7.2

### Boot & Glitching Reliability
- Fixed inverted glitch confirmation check (`flag_reads < max_flag_reads`) so immediate successes are accepted and timeouts are not saved as false positives.
- Fixed infinite reset loop caused by a 1-bit reset counter (`was_the_device_reset : 1 < 5`), capping retries cleanly at 5.
- Restored heuristic `offset_adjust` (`total_count == 8`), fixed off-by-one search limit, and stopped masking failed payload flashes as `OK_FLASH_SUCCESS`.
- Added bounded timeouts for ADC calibration/EOC, SPI transfers, and FPGA glitch polling with proper error propagation (including preserving Core first-channel ADC errors).

### eMMC & BCT Safety
- Reverse-order Mariko BCT repair (commits sector `0` last) with 496-byte (`0x10..0x1FF`) header comparison and pending-repair tracking, while keeping intact newer-HOS official BCTs untouched (0 writes).
- Added MMC `R1` error checks, `CMD13` ready polling, and post-write readback verification (`memcmp`) across eMMC writes.
- Zero-padded the trailing non-512-aligned payload sector to eliminate 272-byte out-of-bounds comparison/writes, and fixed `erase_payload()` to erase all 59 sectors (`30,208 B`).

### Power-Safe Configuration Storage
- Upgraded flash config storage to a **dual-slot ping-pong layout** (`0x0801FC00` / `0x0801F800`) with monotonic sequence numbers, **CRC-32**, atomic commit marker, and flash readback verification.
- Automatically migrates valid legacy `v0.7.2` single-page configs while rejecting incomplete/corrupt legacy slots; `config_reset()` erases the inactive slot first to prevent stale-slot resurrection.

### Memory, Power & System Stability
- Moved `bct_mariko_1500` (`10 KiB`) from `.data` (SRAM) to Flash (`const`), reducing static `.data` from `10,372 B` to `76 B` and restoring `15.4 KiB` of stack headroom.
- Fixed `enter_sleep()` (`RCU_PMU` clock enable, `adc_disable()`, and LED pin cleanup in `leds_off()`).
- Fixed SysTick core exception setup (previously misconfigured as external IRQ 255) and resolved timer/LED ISR shared-state races.

### Bootloader, Updater & Diagnostics
- Fixed `bootloader` linking on modern GNU `ld` (added `.thumb_func` on `jump_to_app`).
- Removed redundant `ob_erase()` before `ob_security_protection_config()`, fixed `bootloader_updater` `SET_OB` byte index (`[2]`) and flash bounds, and replaced unaligned pointer casts with `memcpy`.
- Accurate save-status tracking (`OK` / `SKIPPED` / exact flash erase vs. write error) and bounded USB debug logging (`vsnprintf` + 63-byte chunking).

---

## Usage

1. Place your payload (e.g., [Hekate](https://github.com/CTCaer/hekate/releases)) as `payload.bin` on the SD card root.
2. Hold **`VOL+`** during cold boot to keep the modchip awake for `hwfly-toolbox`.
3. Hold **`VOL+` + `VOL-`** during power-on to bypass payloads and boot OFW.

---

## Updating

### Option A — Via `hwfly-toolbox` (No Disassembly, Firmware Only)
> Updates `firmware.bin` only (does not flash `bootloader.bin`). Requires a flashable chip already running v0.6.0+ and **hwfly-toolbox v1.1.1+**.

1. Place `hwfly_toolbox.bin` in `sdcard:/bootloader/payloads/`.
2. *(Only if upgrading from v0.6.x or older)* Put official `sdloader.enc` on the SD root, run `hwfly_toolbox` from Hekate → **Update SD loader**, then power off completely.
3. Copy `firmware.bin` to the SD card root (`sdcard:/firmware.bin`).
   - Because this build keeps version `0.7.2`, create an empty file named **`.force_update`** on the SD root if your chip is already on stock `v0.7.2`.
4. Power on while holding **`VOL+`** (green pulsing LED), launch `hwfly_toolbox` from Hekate, and select **Update firmware**.
5. **Fully power off** the console after updating, remove `firmware.bin` / `.force_update`, and power back on.

### Option B — Via USB Bootloader (Updates Bootloader + Firmware)
1. Completely power off the console and carefully connect the chip's USB adapter (incorrect insertion can damage USB).
2. Flash `bootloader.bin` and `firmware.bin` using the standard USB DFU workflow.
3. Disconnect USB and power on.

---

## Building from Source

Requires [devkitPro / devkitARM](https://devkitpro.org/).

```bash
make
```

Outputs:
- `bootloader/bootloader.bin`
- `bootloader_updater/bootloader_updater.bin`
- `firmware/firmware.bin`

---

## Verification & Disclaimer

- Audited and iteratively rechecked using **Gemini Neon** and **GPT-6.3 Astra** across 4 review rounds.
- Verified with clean devkitARM builds (zero warnings under strict flags), host-side simulation suites (power-loss fault injection on config/BCT writes, MMC/DFU/SDIO/ADC/training scenarios), and initial real-hardware SX Lite boot testing.
- **Use at your own risk.** Flashing modchip firmware always carries a risk of bricking if interrupted or flashed to incompatible hardware.

## License & Credits

Licensed under **GPLv2** (see [LICENSE](LICENSE)).  
Based on [hwfly-nx/firmware](https://github.com/hwfly-nx/firmware) (`v0.7.2`) and [Spacecraft-NX](https://github.com/Spacecraft-NX/firmware).




# Spacecraft-NX

## What is this?
A fully opensource SX Core / Lite compatible firmware for chainloading into your own payloads.


### Usage
* Place a compatible payload, i.e. [hekate](https://github.com/CTCaer/hekate/releases), in your sdcard root folder under name `payload.bin`.
* After initial training (up to 5 minutes), modchip is ready and should boot quickly.
* Holding VOL+ during boot prevents the modchip from going to sleep. This subsequently allows interactions with [hwfly-toolbox](https://github.com/hwfly-nx/hwfly-toolbox) for additional modchip operations and diagnostics.
* When glitching is successful but an sdcard issue prevent loading of payload.bin, diagnostics are provided on the screen. From this screen, OFW can be booted by pressing VOL+ & VOL- simultaneously.
* Holding VOL+ and VOL- during power-on bypasses any payloads and boots into OFW. Buttons must be held until glitching completes.


### LED Diagnostics
After installation, the firmware will train itself. This can be recognized by the yellow pulsing LED pattern and can take up to 5 minutes.
When completed, subsequent boots will be much faster. Refer to the diagram below for a full overview of possible LED patterns, which may aid in diagnosis in case of non-working installations.

[![LED patterns](https://i.imgur.com/nHYnBfu.gif)


### Debug console
A debug console is available when the device is powered on by inserting a USB cable into your computer. Note that this will not work if the firmware is already running when you insert power, in that case the console must be turned off completely, and the USB cable re-inserted.
The device will enumerate as a USB CDC device and listed as a Serial COM port in your device manager. You can then use a tty program such as PuTTY on Windows to open a connection to this COM port. Commands available in this debug console can be retrieved by pressing 'h' for help.


### Updating
Updating can be done using one of 3 methods:

**Method a) - Using USB bootloader (preferred)**
 1. Fully power off the console.
 2. Insert USB cable. Take extreme caution not to insert incorrectly, this fully kills USB functionality on the chip.
 3. Run flash.bat. This updates both bootloader and firmware.
 4. Remove USB cable.
 5. Power on console.

**Method b) - Using hwfly-toolbox**

This method does not require opening device, but it cannot flash the bootloader.
LED patterns in bootloader will not correspond with documented ones.

 1. Obtain hwfly toolbox from https://github.com/hwfly-nx/hwfly-toolbox/releases
 2. Place **hwfly_toolbox.bin** in `sdcard:/bootloader/payloads/`.
 3. Place **sdloader.enc** from hwfly firmware into sdcard root.
 4. Boot switch into hekate, then run **hwfly_toolbox.bin** payload.
 6. Update SD loader from toolbox menu.
 7. Power off console from menu.
 8. Place **firmware.bin** from hwfly firmware into sdcard root. Do not do so earlier.
    If you have previously flashed a beta firmware, also create empty file .force_update in sdcard root.
 8. Put SD in switch and power on while holding VOL+ (verify: modchip green light keep pulsing while hekate loads).
 7. Run **hwfly_toolbox** from hekate again.
 9. Update firmware from menu.
 10. Reboot & done.

**Method c) - External programmer (j-link, st-link, gd-link)**

See https://www.sthetix.info/flashing-updating-unbricking-the-chip/ for details.
Supplied bootloader.bin should be flashed at 0x08000000.
Supplied payload.bin should be flashed at 0x08003000.
 
Note: neither method will allow unflashable chips to become flashed. Unflashable ones have a BGA FPGA IC on the board. Flashable ones use a QFN FPGA.
