# Internals

## Hardware

- Radio and MCU: Silicon Labs module MGM210L022JNF2, an EFR32MG21 (Cortex-M33, Series 2), 1024 KiB flash at `0x0` in 8 KiB pages, 96 KiB RAM.
- Sensor: Sensirion SEN54 on I²C0, SDA = PC00, SCL = PC01, address `0x69`. The firmware applies its case-heat correction and calibration offsets to the SEN54 readings.
- LCD: a VK1621-family driver on PC3 (clock), PC2 (data) and PC5 (chip select). The backlight is on PC4, dimmed by hardware PWM from TIMER3.
- Buttons: PA4 is the top button, PA3 the pairing button (both active low, internal pull-up).

## Why custom firmware

IKEA's firmware rounds temperature and humidity to whole units before publishing them. IKEA's OTA images are signed GBL files, and its bootloader rejects a modified image, so patching the stock firmware over the air does not work. The only route is to erase the chip over SWD and install a new bootloader and application, which removes IKEA's firmware for good.

## Flash layout

| Range | Contents |
| --- | --- |
| `0x00000`–`0x04000` | Gecko bootloader (`bootloader/vindstille-bootloader.slcp`), accepts unsigned images |
| `0x04000`–`0x84000` | Application |
| `0x84000`–`0xF4000` | OTA download slot 0 (448 KiB) |
| `0xF4000`–`0xFE000` | NVM3 (network keys, pairing, settings) |

## Build notes

- Build with `PART=MGM210L022JNF` (the module OPN without the reel digit). The bare chip part or the wrong module OPN trips a RAIL module-CRC assert and the device reboot-loops.
- `build_in_container.sh` copies the custom cluster XML into the SDK's ZCL set, sets the binding table size to 8, the OTA image type to 1, the OTA firmware version to `FW_VERSION`, and OTA storage to `USE_FIRST_SLOT`. With `DO_NOT_USE_SLOTS` an SDK assert fires at start-up (reset loop) and a download would overwrite the bootloader.
- Always delete `gen/` before a build (`make firmware` does this). Stale generated code hides new clusters.

## OTA images

`tools/make_ota.py` wraps the application HEX in an unsigned GBL, then packages it as Zigbee OTA image type 1 under manufacturer code `0x1002`. The bootloader uses `BOOTLOADER_ENFORCE_SIGNED_UPGRADE 0`.

### The application tag

The Gecko bootloader requires the GBL application-info tag (`0xF40A0AF4`) to install an application. `make_ota.py` fills this tag from `sl_app_properties`, located through vector table entry 13. An image without this tag can pass download verification but leave the existing firmware running.

### After the last block

What the SDK OTA client (Simplicity SDK 2025.6.3, `protocol/zigbee/app/framework/plugin/ota-client/ota-client.c`) does once the last block arrives:

1. The block handler writes the data, and when the offset reaches the image size it marks the download complete in the slot (`ota-storage-eeprom.c`, `sl_zigbee_af_ota_storage_driver_download_finish_cb`, which also flushes any half-written flash word) and starts the check.
2. The check asks the bootloader to parse the GBL in the slot (`ota-client-policy.c`, `sl_zigbee_af_ota_client_custom_verify_cb`), a slice every 10 ms. A bad image is deleted and reported to Z2M.
3. It then sends the upgrade end request. Without an answer it repeats it every 3 seconds, and after 10 tries it installs anyway.
4. Z2M's answer starts a 3 second countdown, then the device restarts into the bootloader.

The download position is saved in the slot once per 8 KiB flash page. After a restart the client resumes from the last saved page. While downloading, it re-requests a lost block after a few seconds and abandons the download (and erases the slot) after 10 failures in a row.

The screen shows the OTA client state after a download (see the README). The firmware restarts if the client stays in the download or verification state without progress for 10 minutes.

### Verify the running firmware

Read `firmware_build` (`0xFC10/0x000D`) to confirm which build is running. Zigbee2MQTT sets its displayed installed version when the OTA handshake ends, before confirming that the bootloader installed the image. A router reboot can also time out while Zigbee2MQTT waits for a device announce.

### Stale image in the OTA slot

The OTA client resumes from whatever sits in slot 0 (`0x84000`–`0xF4000`). After an OTA update the completed image stays there. If you then flash the app over SWD, the client still sees that old, complete image and keeps calling `bootloader_rebootAndInstall` (via `askServerToRunUpgrade` and `sl_zigbee_af_ota_client_bootload_cb`) every few minutes: the device resets in pairs 1–2 s apart (`RSTCAUSE` = SYSREQ) and the backlight lights each time. With an old-format image (no application tag) the bootloader never installs it, so the same loop also follows a failed OTA update. With a valid image it would install the old image over the SWD-flashed app.

After any SWD flash of the app, erase the slot (`make flash` and `make flash-app` do this):

```
flash erase_address 0x84000 0x70000
```

Leave NVM3 (`0xF4000`–`0xFE000`) alone if the device should stay paired.

## SWD and debugging

### Reset wire

Do not connect a reset wire. It disrupts SWD, and while the Pi is powered it holds the chip in reset, so the display stays dark. SWCLK, SWDIO and ground are enough. Power the sensor from its own USB-C supply.

### OpenOCD version

The Raspberry Pi OS OpenOCD package (`rpt20250909`) cannot program Series 2 flash (`Unknown MCU family 128`). Build OpenOCD from the current source and use `target/silabs/xg21.cfg`.

### Do not read secure-alias peripherals

Peripheral registers on the EFR32MG21 appear at two aliases: secure (`0x4xxxxxxx`, for example EMU at `0x40004000`) and non-secure (`0x5xxxxxxx`, for example GPIO at `0x5003C000` and EMU at `0x50004000`). A debugger read of a secure alias raises an SMU security fault. The SDK bootloader interface installs an SMU handler that parks the CPU in `while (true)` (PC `0x5008`), so the device hangs with the backlight stuck on until the watchdog resets it. Use the `0x5xxxxxxx` aliases with OpenOCD, and `reset run` to recover. This is not a firmware bug: reading `0x40004094` reproduces it, `0x50004094` is harmless.

### Useful breakpoints

- To catch a reset cause, set a hardware breakpoint on the bootloader reset entry `0x138` and read `RSTCAUSE` at `0x50004094` there (the firmware clears it later).
- Breakpoints on `bootloader_rebootAndInstall`, `halInternalSysReset`, `halInternalAssertFailed` and the app's reset handlers name the caller.
- For RTT, find `_SEGGER_RTT` in the build's `.map` and run `rtt setup <address> 0x30 {SEGGER RTT}` after the app has booted.

## Zigbee attributes

Custom attributes sit on manufacturer cluster `0xFC10` (manufacturer code `0x1002`):

| Attribute | Meaning |
| --- | --- |
| `0x0000` | Debug mode on/off (10 s sampling) |
| `0x0001` | Last firmware debug line, reportable string |
| `0x0002` | Last sensor read status: 0 OK, 1 I²C error, 2 CRC error |
| `0x0003` | Normal sample interval in seconds (default 30). |
| `0x0004` | PM2.5 in 0.1 µg/m³ |
| `0x0005` | VOC index ×10 |
| `0x0006` | Keep awake (holds the backlight on), saved in NVM3 |
| `0x0007` | LCD icon mask, saved in NVM3: bit 0 window, 1 living room, 2 floor, 3 air cleaner, 4 add air cleaner, 5 house, 6 trees |
| `0x0008` | Backlight brightness 1–100 %, saved in NVM3 |
| `0x0009` | LCD temperature unit, 0 Celsius, 1 Fahrenheit, saved in NVM3 |
| `0x000A` | Temperature calibration offset in 0.01 °C, saved in NVM3 |
| `0x000B` | Humidity calibration offset in 0.01 %RH, saved in NVM3 |
| `0x000C` | Automatic case-heat correction, 1 on (default), 0 off, saved in NVM3 |
| `0x000D` | Firmware build, read only: the `FW_VERSION` the image was built with (the same value the OTA client reports as its file version) |

The On/Off cluster (`0x0006`) is the real backlight state; turning it off also clears keep-awake. Temperature (`0x0402`) and humidity (`0x0405`) use the standard clusters at 0.01 resolution. The LCD shows whole units, and only the LCD converts to Fahrenheit; Zigbee values stay in Celsius.

Z2M must be restarted after a new custom-cluster attribute is added to the converter. Reloading the converter is not enough; writes fail with "Unknown attribute".
