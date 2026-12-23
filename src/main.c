/*
 * Copyright (C) 2019-2021 OpenBikeSensor Contributors
 * Contact: https://openbikesensor.org
 *
 * This file is part of the OpenBikeSensor firmware.
 *
 * The OpenBikeSensor firmware is free software: you can
 * redistribute it and/or modify it under the terms of the GNU
 * Lesser General Public License as published by the Free Software
 * Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * OpenBikeSensor firmware is distributed in the hope that
 * it will be useful, but WITHOUT ANY WARRANTY; without even the
 * implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR
 * PURPOSE.  See the GNU Lesser General Public License for more
 * details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with the OpenBikeSensor firmware.  If not,
 * see <http://www.gnu.org/licenses/>.
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "esp_app_format.h"
#include "esp_app_desc.h"
#include "bootloader_common.h"
#include <errno.h>
#include <mbedtls/md.h>
#include "esp_flash.h"
#include "esp_system.h"
#include "esp_ota_ops.h"
#include "esp_flash_partitions.h"
#include "esp_log.h"
#include "esp_vfs.h"
#include "esp_vfs_fat.h"
#include "flash_display.h"

// Version only change the "vN.M" part if needed.
const char *VERSION = "v0.5" BUILD_NUMBER;

// SD Card
// Selected the same values as for the OBS!
#define PIN_NUM_MISO 19
#define PIN_NUM_MOSI 23
#define PIN_NUM_CLK  18
#define PIN_NUM_CS   5

#define SPI_DMA_CHAN    1

#define MOUNT_POINT "/sd"
#define FLASH_APP_FILENAME "/sdflash/app.bin"
#define APP_PARTITION_SIZE 0x380000
#define HASH_LEN 32 // SHA-256 digest length

const uint8_t partition_table[] = {
// nvs,      data, nvs,     0x009000, 0x005000,
        0xAA, 0x50, 0x01, 0x02, 0x00, 0x90, 0x00, 0x00, 0x00, 0x50, 0x00, 0x00, 0x6E, 0x76, 0x73, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
// otadata,  data, ota,     0x00e000, 0x002000,
        0xAA, 0x50, 0x01, 0x00, 0x00, 0xE0, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x6F, 0x74, 0x61, 0x64,
        0x61, 0x74, 0x61, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
// app,      app,  ota_0,   0x010000, 0x380000,
        0xAA, 0x50, 0x00, 0x10, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x38, 0x00, 0x61, 0x70, 0x70, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
// flashApp, app,  ota_1,   0x390000, 0x040000,
        0xAA, 0x50, 0x00, 0x11, 0x00, 0x00, 0x39, 0x00, 0x00, 0x00, 0x04, 0x00, 0x66, 0x6C, 0x61, 0x73,
        0x68, 0x41, 0x70, 0x70, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
// spiffs,   data, spiffs,  0x3D0000, 0x030000,
        0xAA, 0x50, 0x01, 0x82, 0x00, 0x00, 0x3D, 0x00, 0x00, 0x00, 0x03, 0x00, 0x73, 0x70, 0x69, 0x66,
        0x66, 0x73, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
// END
        0xEB, 0xEB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0x3E, 0xEE, 0x65, 0x89, 0xB9, 0x86, 0xC0, 0xE7, 0x4E, 0xB4, 0x80, 0x82, 0x9A, 0xDA, 0xDF, 0x6D
};

static const char *TAG = "flash-sd";

#define FLASH_APP_SIZE 0x40000
#define APP_ADDRESS 0x10000
#define FLASH_ADDRESS 0x390000

static _Alignas(4) uint8_t buffer[8192];
static esp_app_desc_t description;
static const esp_partition_t *fallback;
static esp_ota_handle_t ota;
static bool writing;
static bool tableAtRisk;

static void stage(const char *title, const char *detail) {
    ESP_LOGI(TAG, "%s: %s", title, detail);
    flash_display_message(title, detail, "DO NOT POWER OFF");
}

static void __attribute__((noreturn)) fail(const char *reason, esp_err_t error) {
    ESP_LOGE(TAG, "%s (0x%x)", reason, (unsigned)error);
    if (writing) {
        esp_ota_abort(ota);
    }
    // set_boot_partition verifies the candidate before changing boot selection.
    if (fallback) {
        esp_err_t result = esp_ota_set_boot_partition(fallback);
        if (result == ESP_OK) {
            flash_display_message("FAILED", reason, "BOOTING PREVIOUS APP");
            ESP_LOGW(TAG, "Returning to previous application");
            sleep(5);
            esp_restart();
        }
        ESP_LOGE(TAG, "Previous app unavailable (0x%x)", (unsigned)result);
    }
    const char *hint = tableAtRisk ? "DO NOT POWER OFF" : "FIX AND RESTART";
    flash_display_message("FAILED", reason, hint);
    ESP_LOGE(TAG, "%s", hint);
    // Avoid a panic/reboot loop, including when there is no usable SD card.
    for (;;) {
        sleep(60);
    }
}

static void check(esp_err_t result, const char *reason) {
    if (result != ESP_OK) {
        fail(reason, result);
    }
}

static bool isFlashApp(const esp_app_desc_t *desc) {
    return strncmp(desc->project_name, esp_app_get_description()->project_name, sizeof(desc->project_name)) == 0;
}

static void logAppVersion(const esp_partition_t *partition) {
    if (esp_ota_get_partition_description(partition, &description) != ESP_OK) {
        ESP_LOGW(TAG, "Cannot read app description");
        return;
    }
    char hash_print[HASH_LEN * 2 + 1];
    hash_print[HASH_LEN * 2] = 0;
    for (int i = 0; i < HASH_LEN; ++i) {
        snprintf(&hash_print[i * 2], 3, "%02x", description.app_elf_sha256[i]);
    }
    ESP_LOGI(TAG, "App '%.32s', Version: '%.32s'", description.project_name, description.version);
    ESP_LOGI(TAG, "IDF-Version: '%.32s'", description.idf_ver);
    ESP_LOGI(TAG, "sha-256: %s", hash_print);
    ESP_LOGI(TAG, "date: '%.16s', time: '%.16s'", description.date, description.time);
}

static sdmmc_card_t *mountSdCard(void) {
    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
            .format_if_mount_failed = false,
            .max_files = 1,
            .allocation_unit_size = 16 * 1024
    };
    sdmmc_card_t *card;
    ESP_LOGI(TAG, "Initializing SD card");
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    spi_bus_config_t bus_cfg = {
            .mosi_io_num = PIN_NUM_MOSI,
            .miso_io_num = PIN_NUM_MISO,
            .sclk_io_num = PIN_NUM_CLK,
            .quadwp_io_num = -1,
            .quadhd_io_num = -1,
            .max_transfer_sz = 4000,
    };
    check(spi_bus_initialize(host.slot, &bus_cfg, SPI_DMA_CHAN), "SD BUS ERROR");
    sdspi_device_config_t slot_config = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_config.gpio_cs = PIN_NUM_CS;
    slot_config.host_id = host.slot;
    check(esp_vfs_fat_sdspi_mount(MOUNT_POINT, &host, &slot_config, &mount_config, &card), "CHECK SD CARD");
    ESP_LOGI(TAG, "SD card mounted");
    return card;
}

static void readExact(FILE *file, void *dest, size_t count) {
    if (fread(dest, 1, count, file) != count) {
        fail("SD READ ERROR", ESP_FAIL);
    }
}

static void progress(size_t done, size_t total) {
    static int lastPercent = -1;
    int percent = (done * 10 / total) * 10;
    if (percent != lastPercent) {
        ESP_LOGI(TAG, "%d%%", percent);
        lastPercent = percent;
    }
    flash_display_progress(done, total);
}

// Consume exactly the bytes covered by the appended digest. Only segment
// payloads count towards the ESP image's separate XOR checksum.
static mbedtls_md_context_t hash;
static size_t offset;
static size_t payloadSize;

static void readImage(FILE *file, void *dest, size_t count) {
    if (count > payloadSize - offset) {
        fail("INVALID FIRMWARE", ESP_FAIL);
    }
    readExact(file, dest, count);
    check(mbedtls_md_update(&hash, dest, count), "HASH ERROR");
    offset += count;
    progress(offset, payloadSize);
}

static size_t validateImage(FILE *file, uint8_t digest[HASH_LEN]) {
    if (fseek(file, 0, SEEK_END) != 0) {
        fail("SD SEEK ERROR", ESP_FAIL);
    }
    long size = ftell(file);
    if (size < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fail("SD SEEK ERROR", ESP_FAIL);
    }
    if (size > APP_PARTITION_SIZE) {
        fail("FIRMWARE TOO LARGE", ESP_FAIL);
    }
    if (size <= HASH_LEN) {
        fail("INVALID FIRMWARE", ESP_FAIL);
    }

    stage("CHECKING", "SD FIRMWARE");
    payloadSize = size - HASH_LEN;
    offset = 0;
    mbedtls_md_init(&hash);
    check(mbedtls_md_setup(&hash, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 0), "HASH ERROR");
    check(mbedtls_md_starts(&hash), "HASH ERROR");
    esp_image_header_t header;
    readImage(file, &header, sizeof(header));
    if (header.magic != ESP_IMAGE_HEADER_MAGIC || header.chip_id != ESP_CHIP_ID_ESP32 ||
        header.hash_appended != 1 || !header.segment_count || header.segment_count > ESP_IMAGE_MAX_SEGMENTS ||
        !bootloader_common_check_chip_revision_validity(&header, true)) {
        fail("INVALID FIRMWARE", ESP_FAIL);
    }

    uint8_t checksum = 0xef;
    for (unsigned i = 0; i < header.segment_count; ++i) {
        esp_image_segment_header_t segment;
        readImage(file, &segment, sizeof(segment));
        if (segment.data_len % 4 || segment.data_len > payloadSize - offset ||
            (!i && segment.data_len < sizeof(esp_app_desc_t))) {
            fail("INVALID FIRMWARE", ESP_FAIL);
        }
        for (size_t left = segment.data_len; left;) {
            size_t n = left < sizeof(buffer) ? left : sizeof(buffer);
            readImage(file, buffer, n);
            if (!i && left == segment.data_len) {
                memcpy(&description, buffer, sizeof(description));
                if (description.magic_word != ESP_APP_DESC_MAGIC_WORD ||
                    isFlashApp(&description)) {
                    fail("WRONG FIRMWARE", ESP_FAIL);
                }
            }
            for (size_t j = 0; j < n; ++j) {
                checksum ^= buffer[j];
            }
            left -= n;
        }
    }
    size_t tail = 16 - offset % 16;
    if (payloadSize - offset != tail) {
        fail("INVALID FIRMWARE", ESP_FAIL);
    }
    readImage(file, buffer, tail);
    if (buffer[tail - 1] != checksum) {
        fail("FIRMWARE CORRUPT", ESP_FAIL);
    }
    check(mbedtls_md_finish(&hash, digest), "HASH ERROR");
    mbedtls_md_free(&hash);
    readExact(file, buffer, HASH_LEN);
    if (memcmp(digest, buffer, HASH_LEN)) {
        fail("FIRMWARE CORRUPT", ESP_FAIL);
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        fail("SD SEEK ERROR", ESP_FAIL);
    }
    return size;
}

static void flashFromSd(FILE *file, const esp_partition_t *app, size_t size, const uint8_t *digest) {
    stage("INSTALLING", "ERASING FLASH");
    check(esp_ota_begin(app, size, &ota), "FLASH ERASE ERROR");
    writing = true;
    stage("INSTALLING", "WRITING FIRMWARE");
    progress(0, size);
    for (size_t done = 0; done < size;) {
        size_t n = size - done;
        if (n > sizeof(buffer)) {
            n = sizeof(buffer);
        }
        readExact(file, buffer, n);
        check(esp_ota_write(ota, buffer, n), "FLASH WRITE ERROR");
        done += n;
        progress(done, size);
    }
    fclose(file);
    stage("VERIFYING", "INSTALLED FIRMWARE");
    writing = false; // esp_ota_end releases the handle even on validation failure.
    check(esp_ota_end(ota), "VERIFY FAILED");
    check(esp_partition_read(app, size - HASH_LEN, buffer, HASH_LEN), "FLASH READ ERROR");
    if (memcmp(buffer, digest, HASH_LEN)) {
        fail("VERIFY FAILED", ESP_FAIL);
    }
    logAppVersion(app);
    check(esp_ota_set_boot_partition(app), "BOOT SELECT ERROR");
}

static esp_err_t replaceTable(const uint8_t *data, size_t length) {
    esp_err_t err = esp_flash_erase_region(NULL, CONFIG_PARTITION_TABLE_OFFSET, ESP_PARTITION_TABLE_SIZE);
    if (err == ESP_OK) {
        err = esp_flash_write(NULL, data, CONFIG_PARTITION_TABLE_OFFSET, length);
    }
    uint8_t *copy = buffer + ESP_PARTITION_TABLE_SIZE;
    if (err == ESP_OK) {
        err = esp_flash_read(NULL, copy, CONFIG_PARTITION_TABLE_OFFSET, ESP_PARTITION_TABLE_SIZE);
    }
    if (err == ESP_OK && memcmp(copy, data, length)) {
        return ESP_FAIL;
    }
    if (err == ESP_OK) {
        for (size_t i = length; i < ESP_PARTITION_TABLE_SIZE; ++i) {
            if (copy[i] != 0xff) {
                return ESP_FAIL;
            }
        }
    }
    return err;
}

static void writePartitionTable(void) {
    stage("UPDATING", "PARTITION LAYOUT");
    _Static_assert(sizeof(buffer) >= 2 * ESP_PARTITION_TABLE_SIZE, "Need backup and readback");
    check(esp_flash_read(NULL, buffer, CONFIG_PARTITION_TABLE_OFFSET, ESP_PARTITION_TABLE_SIZE),
          "LAYOUT READ ERROR");
    int entries;
    check(esp_partition_table_verify((const esp_partition_info_t *)buffer, true, &entries),
          "INVALID BACKUP TABLE");
    tableAtRisk = true;
    esp_err_t result = replaceTable(partition_table, sizeof(partition_table));
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "Layout update failed, restoring original table");
        check(replaceTable(buffer, ESP_PARTITION_TABLE_SIZE), "LAYOUT RESTORE FAILED");
        tableAtRisk = false;
        fail("LAYOUT UPDATE FAILED", result);
    }
    esp_restart();
}

static void moveFlashApp(const esp_partition_t *running, const esp_partition_t *target) {
    stage("MOVING", "FLASH APP");
    check(esp_partition_erase_range(target, 0, FLASH_APP_SIZE), "FLASH ERASE ERROR");
    for (size_t i = 0; i < FLASH_APP_SIZE; i += sizeof(buffer)) {
        check(esp_partition_read(running, i, buffer, sizeof(buffer)), "FLASH READ ERROR");
        check(esp_partition_write(target, i, buffer, sizeof(buffer)), "FLASH WRITE ERROR");
        progress(i + sizeof(buffer), FLASH_APP_SIZE);
    }
    // IDF checks the copied image before selecting it.
    check(esp_ota_set_boot_partition(target), "MOVE VERIFY FAILED");
    esp_restart();
}

void app_main(void) {
    ESP_LOGI(TAG, "OpenBikeSensorFlash %s, reset reason 0x%x", VERSION, esp_reset_reason());
    flash_display_init();
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *app = esp_partition_find_first(
            ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    const esp_partition_t *flash = esp_partition_find_first(
            ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, NULL);
    const esp_partition_t *metadata = esp_partition_find_first(
            ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
    if (!metadata || metadata->address != 0xe000 || metadata->size != 0x2000 ||
        !app || !flash || (running != app && running != flash) ||
        app->address != APP_ADDRESS || app->size < FLASH_APP_SIZE ||
        flash->address < app->address + app->size || flash->size < FLASH_APP_SIZE ||
        flash->address + flash->size > FLASH_ADDRESS + FLASH_APP_SIZE) {
        fail("LAYOUT ERROR", ESP_FAIL);
    }
    bool migrated = app->size == APP_PARTITION_SIZE && flash->address == FLASH_ADDRESS;
    if (!migrated && flash->address != 0x1f0000) {
        fail("UNKNOWN LAYOUT", ESP_FAIL);
    }
    logAppVersion(running);
    // During migration ota_0 may itself contain a copy of this updater.
    if (running == flash && esp_ota_get_partition_description(app, &description) == ESP_OK &&
        !isFlashApp(&description)) {
        fallback = app;
    }

    stage("CHECKING", "SD CARD");
    sdmmc_card_t *card = mountSdCard();
    FILE *file = fopen(MOUNT_POINT FLASH_APP_FILENAME, "rb");
    if (!file) {
        fail(errno == ENOENT ? "FIRMWARE NOT FOUND" : "SD OPEN ERROR", errno);
    }
    uint8_t digest[HASH_LEN];
    size_t size = validateImage(file, digest);
    // A freshly flashed ota_0 can boot with blank OTA metadata. Also handle
    // a bootloader fallback where the selected slot differs from this one.
    if (esp_ota_get_boot_partition() != running) {
        check(esp_ota_set_boot_partition(running), "BOOT SELECT ERROR");
    }
    esp_err_t state = esp_ota_mark_app_valid_cancel_rollback();
    if (state == ESP_FAIL && running == app) {
        state = esp_ota_set_boot_partition(running);
    }
    check(state, "BOOT STATE ERROR");

    // From here the previous image may be partially erased. Stay in the
    // updater on errors so a corrected SD card can be retried after reset.
    fallback = NULL;
    if (!migrated) {
        if (running == flash) {
            moveFlashApp(running, app);
        }
        writePartitionTable();
    }
    if (running == app) {
        moveFlashApp(running, flash);
    }
    flashFromSd(file, app, size, digest);
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_vfs_fat_sdcard_unmount(MOUNT_POINT, card));
    ESP_LOGI(TAG, "Update complete, restarting");
    flash_display_message("COMPLETE", "FIRMWARE INSTALLED", "RESTARTING");
    sleep(2);
    esp_restart();
}
