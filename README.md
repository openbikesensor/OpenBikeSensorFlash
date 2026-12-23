# OpenBikeSensor Flash

[![CI](https://github.com/openbikesensor/OpenBikeSensorFlash/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/openbikesensor/OpenBikeSensorFlash/actions/workflows/ci.yml)
[![CodeQL](https://github.com/openbikesensor/OpenBikeSensorFlash/actions/workflows/codeql-analysis.yml/badge.svg?branch=main)](https://github.com/openbikesensor/OpenBikeSensorFlash/actions/workflows/codeql-analysis.yml)
[![Latest release](https://img.shields.io/github/v/release/openbikesensor/OpenBikeSensorFlash)](https://github.com/openbikesensor/OpenBikeSensorFlash/releases/latest)
[![License LGPL v3 or later](https://img.shields.io/badge/license-LGPL--3.0--or--later-blue)](LICENSE)

The flash app installs firmware updates on the **OBS Classic** and **OBS Pro**.
It runs automatically when your sensor restarts after downloading an update.
If you see **FAILED**, [check the bottom line of the display](#if-the-update-fails) first.

## Updating your sensor

1. Insert a working SD card and connect the sensor to a reliable power source.
2. Open **Update Firmware** in the OBS web interface. Choose the release for
   your model. For a manual upload, use `firmware.bin` for Classic or
   `firmware-obspro.bin` for Pro from the [OBS firmware releases](https://github.com/openbikesensor/OpenBikeSensorFirmware/releases).
3. Start the update. The sensor saves the firmware on the card and restarts.
   **Leave the power connected and the card in place** until the sensor
   finishes restarting.
4. Once the sensor starts normally, check the installed version on the
   **About** page.

If the web interface says the flash app is missing or invalid, use
**Update Flash App** with `flash.bin` from the
[flash app releases](https://github.com/openbikesensor/OpenBikeSensorFlash/releases).
Then return to **Update Firmware** to install the sensor firmware.

### What the display shows

These are simulated screenshots of the 128 × 64 SSD1306 OLED, enlarged for
readability. They use the updater's own drawing code. Each bar shows progress
for the current step. Some steps pass quickly and others have no bar.

| 1. Checking the SD card | 2. Checking the firmware |
| --- | --- |
| ![Checking SD card](docs/oled/card.png) | ![Checking SD firmware with progress bar](docs/oled/check.png) |
| The updater opens the card and looks for the update file. | It checks the file before erasing the installed firmware. |
| **3. Erasing flash** | **4. Writing firmware** |
| ![Installing, erasing flash](docs/oled/erase.png) | ![Installing, writing firmware with progress bar](docs/oled/write.png) |
| Wait even if the screen stays still during this step. | The bar starts over as the updater copies the firmware from the card. |
| **5. Verifying the installation** | **6. Restarting** |
| ![Verifying installed firmware](docs/oled/verify.png) | ![Complete, firmware installed, restarting](docs/oled/complete.png) |
| A full write bar means copying has finished. The updater still needs to check the copy. | This screen stays up for two seconds. The sensor restarts automatically. |

**Older devices** may show these extra screens before installation. The sensor
can restart several times and repeat the SD check as it rearranges storage.
Keep power connected throughout.

| Moving the updater | Changing the storage layout |
| --- | --- |
| ![Moving flash app with progress bar](docs/oled/move.png) | ![Updating partition layout](docs/oled/layout.png) |

**Blank or frozen display?** The update can continue even if the OLED stops
responding. Keep power connected. If available, check the serial log at
115200 baud to see which step is running.

### If the update fails

The middle line tells you what went wrong. **Follow the bottom line on your
own screen.** The same error can have different recovery instructions.

| Bottom line | What to do |
| --- | --- |
| **BOOTING PREVIOUS APP** | Wait five seconds. The sensor will restart with the previous firmware. Correct the problem before starting another update from the web interface. |
| **FIX AND RESTART** | The updater has stopped and will wait. For card or file problems, switch off the sensor, correct the problem, reinsert the card and restart. If the web interface is unavailable, use a computer to put the correct sensor firmware on the card as `/sdflash/app.bin`. |
| **DO NOT POWER OFF** with **FAILED** | Keep the sensor powered and seek help with serial recovery. The sensor may be unable to start again. |

#### Common errors

| Display | What to check |
| --- | --- |
| ![Failed, check SD card, booting previous app](docs/oled/sd-error.png) | **CHECK SD CARD** means the sensor could not access the card. Once the sensor is off, reseat the card and check that a computer can read it. |
| ![Failed, firmware not found, fix and restart](docs/oled/missing.png) | **FIRMWARE NOT FOUND** means the updater could not find `app.bin` inside the `sdflash` folder at the root of the card. Check the filename, including the extension. |
| ![Failed, firmware corrupt, booting previous app](docs/oled/corrupt.png) | **FIRMWARE CORRUPT** means the file failed an integrity check. Download a fresh copy. If this happens again, try another card. |
| ![Failed, wrong firmware, booting previous app](docs/oled/wrong.png) | **WRONG FIRMWARE**, **INVALID FIRMWARE** or **FIRMWARE TOO LARGE** means the updater rejected the file. Check the model and release. Use the sensor firmware for this step. Reserve `flash.bin` for **Update Flash App**. |
| ![Failed, SD read error, fix and restart](docs/oled/read-error.png) | **SD READ ERROR**, **SD OPEN ERROR** or **SD SEEK ERROR** means the updater had trouble reading the file. Check the card and copy a fresh download onto it. |
| ![Failed, flash write error, fix and restart](docs/oled/write-error.png) | **FLASH WRITE ERROR**, **FLASH ERASE ERROR** or **FLASH READ ERROR** points to the sensor's internal memory. Check the power supply before retrying. If the error repeats, seek help. |
| ![Failed, verify failed, fix and restart](docs/oled/verify-error.png) | **VERIFY FAILED** means the updater could not confirm the installed copy. Retry with a fresh download on a known working card. |
| ![Failed, layout restore failed, do not power off](docs/oled/restore-error.png) | **LAYOUT RESTORE FAILED** means the updater could not confirm that the original storage layout was restored. **Keep power connected. Do not restart.** Seek help with serial recovery. |

For other errors or repeated failures, record the sensor model, firmware
version you tried to install and all three display lines. Include the serial
log if available when [reporting the issue](https://github.com/openbikesensor/OpenBikeSensorFlash/issues).

## How the flash app works

The OBS Classic and OBS Pro use the same flash app. The main firmware stages
the update on the SD card at `/sdflash/app.bin` and boots the flash app. The flash
app checks the ESP32 image header, chip revision, segment sizes, application
descriptor, XOR checksum and appended SHA-256 digest before erasing firmware.
It rejects a copy of the updater itself. These checks cannot identify every
incompatible application or authenticate its publisher. Use firmware intended
for the device. ESP-IDF verifies the installed image before boot selection.

The ESP32 normally alternates between two equally sized firmware partitions.
Here the larger partition holds the main application and the smaller one holds
only the updater. Staging the file on the SD card leaves more internal flash
available for the main application.

### Partition migration

On the older layout with `ota_1` at `0x1F0000`, the flash app moves through
`ota_0`, replaces the partition table and moves itself to the new `ota_1`.
It saves the original table in RAM, verifies the written sector and attempts
to restore the backup on failure. **Keep power connected throughout migration.**
Power loss during the table rewrite can still require serial recovery.
Migration requires `CONFIG_SPI_FLASH_DANGEROUS_WRITE_ALLOWED` in `sdkconfig.defaults`.
The resulting layout is recorded in `src/sd-partition-table.csv`.

    # Name,   Type, SubType, Offset,  Size, Flags
    nvs,      data, nvs,     0x009000, 0x005000,
    otadata,  data, ota,     0x00e000, 0x002000,
    app,      app,  ota_0,   0x010000, 0x380000,
    flashApp, app,  ota_1,   0x390000, 0x040000,
    spiffs,   data, spiffs,  0x3D0000, 0x030000,

The SPIFFS partition keeps its original location and size.

## Compile

Build with PlatformIO Core 6.2.0.

```sh
platformio run
```

The release `flash.bin` is `.pio/build/esp32dev/firmware.bin`. It must fit in the
256 KiB `flashApp` partition. To replace the flash app on an existing OBS,
upload this binary through **Update Flash App** in the OBS web interface.

## Hardware smoke test

Use a test OBS with a known working application, a backup and serial logging.
Run each failure case separately with the updater selected for boot.

1. Test a missing SD card, a missing file and a corrupted image. Check the
   reason on the OLED and confirm the previous app boots when available.
2. Stage a valid OBS image. Check the heading orientation, progress during
   checking and writing, verification, completion and the installed version.
3. Repeat with the display disconnected and confirm progress over serial.
4. On a recovery fixture with no previous app, confirm a missing image leaves
   the reason visible without automatic resets. Restore the image and restart.
5. Test legacy migration separately on a recoverable device. Verify both OTA
   addresses, the application boot and preserved SPIFFS data.
