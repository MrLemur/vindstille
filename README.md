# Vindstille: VINDSTYRKA custom firmware

Vindstille replaces the firmware on the IKEA VINDSTYRKA air quality sensor (E2112). It reports temperature and humidity over Zigbee at 0.01 °C and 0.01 %RH resolution, alongside PM2.5 and the VOC index. The sensor stays a Zigbee router. Zigbee2MQTT can control the display and install later firmware updates over the air.

Vindstille started from the Zigbee application skeleton in the MIT-licensed [Dormouse](https://github.com/temonuv/dormouse) project.

> [!WARNING]
> **First install permanently erases the IKEA firmware and bootloader. There is no supported way to restore the stock firmware.**
>
> Installation requires access to the SWD pads inside the case. A device erase unlocked the single E2112 used for development. The current install instructions have yet to be tested on another stock unit. Unplug the sensor before soldering.

## What you need

- A VINDSTYRKA and its USB-C power supply.
- An SWD probe with OpenOCD support. A Raspberry Pi works using its GPIO header. You need two signal wires, SWCLK and SWDIO, plus ground. Do not connect a reset wire: it stops SWD from working (see [docs/internals.md](docs/internals.md#reset-wire)).
- A recent OpenOCD built from source. The Raspberry Pi OS package cannot write this chip's flash.
- Docker with Linux amd64 container support, Python 3 and `make`.
- Zigbee2MQTT 2.x. This guide does not cover ZHA.
- A Torx T6 driver, small Phillips drivers, a soldering iron and thin wire.

## Opening the device

These teardowns show how the case comes apart and where the pads are:

- [oleksiikutuzov/IKEA-VINDSTYRKA teardown](https://github.com/oleksiikutuzov/IKEA-VINDSTYRKA/blob/main/teardown.md): step-by-step photos with the screw types (long T6 outside, Phillips inside). [This photo](https://github.com/oleksiikutuzov/IKEA-VINDSTYRKA/blob/main/images/10.jpeg) shows the main board with the radio module and the labelled test pads next to it.
- [Home Assistant community thread](https://community.home-assistant.io/t/ikea-vindstyrka-zigbee-air-quality-sensor/549747) with photos of the main board, sensor and display.

Neither marks SWDIO and SWCLK explicitly, so check the pads with a meter against the module pinout before you solder. The display cover is held by tape, and the LCD ribbon cable is easy to damage with the iron.

## Build

Silicon Labs' `slc` tool sits behind a free account login, so download `slc_cli_linux.zip` from [silabs.com](https://www.silabs.com/developers/simplicity-studio/configurator-command-line-interface) and put it in `dl/`. The Dockerfile fetches and checksums everything else (Simplicity SDK 2025.6.3, Arm GNU Toolchain 12.2.rel1, ZAP 2025.06.09).

```
make                      # list the targets
make image                # build the toolchain image once (about 4 GB)
make firmware bootloader FW_VERSION=1
```

This gives you `gen/build/debug/vindstille.hex` and `gen-btl/build/debug/vindstille-bootloader.hex`. For an OTA update, use a higher `FW_VERSION` than the one running on the device. Supported build numbers are 1 to 65535.

## Flash over SWD

Wire GND, SWCLK and SWDIO to your probe and power the sensor from its USB-C supply. On a Raspberry Pi 1 to 4 the Makefile defaults to SWCLK on GPIO26 (pin 37), SWDIO on GPIO19 (pin 35) and ground on pin 39.

For the first flash, I connected a Raspberry Pi to the board’s SWD pads with DuPont jumper wires. The sensor had its own USB-C power supply, and I left the reset pad disconnected. I used OpenOCD on the Pi to program and verify the bootloader and application. After removing the SWD connections and closing the case, I used Zigbee2MQTT for updates.

<img src="docs/pogo-connection.jpeg" alt="Open VINDSTYRKA with DuPont jumper wires connecting its SWD pads to a Raspberry Pi" width="480">

On a stock unit, use your debug tool’s Series 2 device erase procedure to unlock SWD. Device erase permanently removes the stock bootloader and firmware. Confirm you can halt the MCU over SWD after the erase.

Copy both HEX files to the machine connected to the probe. Keep the paths above so `make flash` can find them. The target writes both images and clears the OTA slot.

```
make flash                                         # bootloader + app, Raspberry Pi GPIO
make flash OPENOCD_IF="-f interface/cmsis-dap.cfg"  # CMSIS-DAP probe
```

## Join Zigbee2MQTT

1. Copy `project/integration/zigbee2mqtt/vindstille.js` into the `external_converters` directory next to Z2M's `configuration.yaml`.
2. On Zigbee2MQTT 2.11 or later, set `advanced.enable_external_js: true` in `configuration.yaml`. The converter matches the firmware’s `Vindstille` model ID.
3. Restart Z2M and permit joining. A freshly flashed device joins by itself. To pair again later, hold the pairing button for 5 seconds.
4. Open the device in Z2M and run **Reconfigure**. Reports do not flow until this has run after a join.

## Updating over the air

Once the custom bootloader is on the device, updates go through Z2M. The bootloader accepts unsigned images, so whoever can write the OTA directory controls the firmware. Keep the files in Z2M's own data directory.

1. Build and wrap the new version:
   ```
   make firmware ota index FW_VERSION=2
   ```
   This writes `ota/vindstille-v2.ota` and `ota/index.json`. The index lists only the newest `.ota` in `ota/`, so an older build is never offered (`python3 tools/make_index.py ota --keep N` lists more).
2. Copy `index.json` and the `.ota` into Z2M's data directory (for the Home Assistant add-on, `/config/zigbee2mqtt/`, next to `configuration.yaml`).
3. Add this to `configuration.yaml` once and restart Z2M:
   ```yaml
   ota:
     zigbee_ota_override_index_location: index.json
   ```
   If Zigbee2MQTT cannot find the index or image, check the paths from inside its container. The relative paths shown here have yet to be tested on the Home Assistant add-on.
4. In Z2M open the device, OTA tab, **Check for updates**, then **Update**. It takes about 20 minutes. While it runs the backlight stays on and the PM2.5 digits show the percentage. The device restarts into the new version by itself.
5. Check `firmware_build` (Firmware build, under diagnostics) to see which version is running. The device reads it from its own image, so it changes only when the new firmware has booted. Z2M's installed version does not prove this: Z2M sets it itself as soon as the transfer ends. Press refresh on the entity, or run Reconfigure, if the value looks old.

When the transfer reaches the end, or stops moving for 30 seconds, the PM2.5 digits show 900 plus the OTA client state for 5 minutes:

| Display | Meaning |
| --- | --- |
| 900 | idle (no download, or the download was abandoned) |
| 906 | still downloading |
| 907 | download complete, the image is being checked |
| 908 | waiting for Z2M to answer the upgrade end request |
| 909 | counting down to the restart into the new firmware |
| 910 | waiting to be told to upgrade by other means |

**If an update stalls at 100 %** (Z2M keeps logging "OTA update at 100%" and the device does not restart), note the code on the screen and power-cycle the device. The download resumes from the last saved 8 KiB page. If the device still reports 906 or 907 with no progress for 10 minutes, it restarts by itself for the same effect.

To withdraw a build, delete its `.ota` and run `make index` again. If you change the converter, restart Z2M before you update; reloading the converter is not enough.

See [OTA internals](docs/internals.md#ota-images) for details.

## Home Assistant entities

Through Z2M's discovery you get:

- `temperature`, `humidity`, `pm25`, `voc_index`.
- A switch (`state`) for the backlight. It shows the real state, and turning it off also ends keep-awake. The backlight also comes on with the top button and turns off after 10 seconds.
- `keep_awake`: holds the backlight on.
- `backlight_brightness`: 1 to 100 %, applied the next time the backlight comes on.
- `icon_window`, `icon_living_room`, `icon_floor`, `icon_air_cleaner`, `icon_air_cleaner_add`, `icon_house`, `icon_trees`: spare LCD icons.
- `display_temperature_unit`: `celsius` or `fahrenheit` on the screen. Zigbee values stay in Celsius.
- `temperature_offset`, `humidity_offset`: calibration offsets added to the readings on the screen and in Zigbee.
- `auto_compensation`: turns the automatic case-heat correction on or off. It is on by default.
- `firmware_build`: the version of the firmware that is running (read only, diagnostic). Z2M must be restarted after updating the converter before it can read this.
- `sensor_status`: `ok`, `i2c_error` or `crc_error` from the last sensor read.

The device saves the display and calibration settings. The measurement interval resets to 30 seconds after a reboot. Zigbee reporting has its own intervals in the converter.

### Calibrating temperature and humidity

The 0.01 °C and 0.01 %RH figures describe reporting resolution. Accuracy depends on the sensor and how well the case-heat correction matches the unit.

The firmware estimates case heating as 2.0 °C with the backlight off and up to 2.85 °C at full brightness. The correction ramps up after power-on with a ten-minute time constant. Relative humidity is recalculated at the corrected temperature before applying the calibration offsets.

Put a reference thermometer next to the sensor and wait 30 to 60 minutes. Then set each offset to the reference value minus the sensor reading. For example, if the reference shows 21.0 °C and the sensor shows 22.3 °C, set `temperature_offset` to -1.3. The new value is used from the next measurement, up to 30 seconds later.

## Troubleshooting

- **The device reboot-loops right after flashing.** The build used the wrong part. Keep `PART=MGM210L022JNF`.
- **The device restarts every few minutes, in pairs, with the backlight flashing.** An old image is sitting in the OTA slot. Erase it with `make flash-app`, or `flash erase_address 0x84000 0x70000` in OpenOCD.
- **OpenOCD says `Unknown MCU family 128`.** Your OpenOCD is too old. Build it from source.
- **The screen stays dark and SWD does not answer.** Disconnect any reset wire.
- **The device hangs with the backlight stuck on while debugging.** You read a secure-alias register (`0x4xxxxxxx`). Use `0x5xxxxxxx` and `reset run`.
- **Z2M shows the device but no custom entities.** Check that the converter file is in place, restart Z2M, then run Reconfigure. The converter matches the model ID `Vindstille`.
- **Writes fail with "Unknown attribute".** Restart Z2M after changing the converter.
- **Z2M says "waiting for device announce" after an update.** Normal for a router; it times out after 120 seconds. Check the version with a fresh update check.
- **Network reset.** Hold the pairing button for 5 seconds, or power-cycle the device five times quickly.

More detail on the flash layout, OTA format and debugging is in [docs/internals.md](docs/internals.md).

## License

MIT. See [LICENSE](LICENSE) for the copyright notices.
