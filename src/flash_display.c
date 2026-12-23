#include "flash_display.h"

#include <string.h>
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_ssd1306.h"
#include "esp_log.h"

enum {
    OLED_WIDTH = 128,
    OLED_HEIGHT = 64,
    PAGE_HEIGHT = 8,
    TEXT_Y = 24,
    BAR_Y = 40,
    BAR_WIDTH = 112,
    BAR_STEPS = 16,
    OLED_ADDRESS = 0x3c,
    I2C_TIMEOUT_MS = 25,
};

// Uppercase 5x7 glyphs. Each byte describes one vertical column.
static const uint8_t glyphs[][5] = {
    {0x7e, 0x09, 0x09, 0x09, 0x7e}, // A
    {0x7f, 0x49, 0x49, 0x49, 0x36}, // B
    {0x3e, 0x41, 0x41, 0x41, 0x22}, // C
    {0x7f, 0x41, 0x41, 0x22, 0x1c}, // D
    {0x7f, 0x49, 0x49, 0x49, 0x41}, // E
    {0x7f, 0x09, 0x09, 0x09, 0x01}, // F
    {0x3e, 0x41, 0x49, 0x49, 0x7a}, // G
    {0x7f, 0x08, 0x08, 0x08, 0x7f}, // H
    {0x41, 0x41, 0x7f, 0x41, 0x41}, // I
    {0x20, 0x40, 0x41, 0x3f, 0x01}, // J
    {0x7f, 0x08, 0x14, 0x22, 0x41}, // K
    {0x7f, 0x40, 0x40, 0x40, 0x40}, // L
    {0x7f, 0x02, 0x0c, 0x02, 0x7f}, // M
    {0x7f, 0x04, 0x08, 0x10, 0x7f}, // N
    {0x3e, 0x41, 0x41, 0x41, 0x3e}, // O
    {0x7f, 0x09, 0x09, 0x09, 0x06}, // P
    {0x3e, 0x41, 0x51, 0x21, 0x5e}, // Q
    {0x7f, 0x09, 0x19, 0x29, 0x46}, // R
    {0x26, 0x49, 0x49, 0x49, 0x32}, // S
    {0x01, 0x01, 0x7f, 0x01, 0x01}, // T
    {0x3f, 0x40, 0x40, 0x40, 0x3f}, // U
    {0x0f, 0x30, 0x40, 0x30, 0x0f}, // V
    {0x7f, 0x20, 0x18, 0x20, 0x7f}, // W
    {0x63, 0x14, 0x08, 0x14, 0x63}, // X
    {0x03, 0x04, 0x78, 0x04, 0x03}, // Y
    {0x61, 0x51, 0x49, 0x45, 0x43}, // Z
};

static const char *TAG = "flash-display";
static esp_lcd_panel_handle_t display;
static int last_step = -1;

void flash_display_init(void) {
    const i2c_master_bus_config_t bus_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = GPIO_NUM_21,
        .scl_io_num = GPIO_NUM_22,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    if (i2c_new_master_bus(&bus_config, &bus) != ESP_OK) {
        return;
    }
    if (i2c_master_probe(bus, OLED_ADDRESS, I2C_TIMEOUT_MS) != ESP_OK) {
        goto free_bus;
    }

    const esp_lcd_panel_io_i2c_config_t io_config = {
        .dev_addr = OLED_ADDRESS,
        .scl_speed_hz = 100000,
        .transaction_timeout_ms = I2C_TIMEOUT_MS,
        .control_phase_bytes = 1,
        .dc_bit_offset = 6,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    esp_lcd_panel_io_handle_t io;
    if (esp_lcd_new_panel_io_i2c(bus, &io_config, &io) != ESP_OK) {
        goto free_bus;
    }

    esp_lcd_panel_ssd1306_config_t config = { .height = OLED_HEIGHT };
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = -1,
        .bits_per_pixel = 1,
        .vendor_config = &config,
    };
    esp_lcd_panel_handle_t panel;
    if (esp_lcd_new_panel_ssd1306(io, &panel_config, &panel) != ESP_OK) {
        goto free_io;
    }
    // The panel driver's A0/C0 defaults match the OBS firmware's flipped orientation.
    if (esp_lcd_panel_init(panel) != ESP_OK) {
        goto free_panel;
    }
    // The SSD1306 can retain the main firmware's inversion across a reboot.
    if (esp_lcd_panel_invert_color(panel, false) != ESP_OK) {
        goto free_panel;
    }

    uint8_t blank[OLED_WIDTH] = {0};
    for (int y = 0; y < OLED_HEIGHT; y += PAGE_HEIGHT) {
        if (esp_lcd_panel_draw_bitmap(panel, 0, y, OLED_WIDTH, y + PAGE_HEIGHT, blank) != ESP_OK) {
            goto free_panel;
        }
    }
    if (esp_lcd_panel_disp_on_off(panel, true) != ESP_OK) {
        goto free_panel;
    }
    display = panel;
    ESP_LOGI(TAG, "OLED ready");
    return;

free_panel:
    esp_lcd_panel_del(panel);
free_io:
    esp_lcd_panel_io_del(io);
free_bus:
    i2c_del_master_bus(bus);
    ESP_LOGW(TAG, "OLED unavailable");
}

static void draw_page(int y, const uint8_t *pixels) {
    if (display && esp_lcd_panel_draw_bitmap(display, 0, y, OLED_WIDTH, y + PAGE_HEIGHT, pixels) != ESP_OK) {
        ESP_LOGW(TAG, "OLED stopped responding");
        display = NULL;
    }
}

// Expand the same glyphs to 2x for headings (up to ten characters).
static void draw_text(int y, const char *text, int scale) {
    const size_t spacing = (sizeof(glyphs[0]) + 1) * scale;
    const size_t length = strnlen(text, OLED_WIDTH / spacing);
    const size_t start = (OLED_WIDTH - length * spacing) / 2;
    for (int page = 0; page < scale; ++page) {
        uint8_t pixels[OLED_WIDTH] = {0};
        for (size_t i = 0; i < length; ++i) {
            const char letter = text[i];
            if (letter < 'A' || letter > 'Z') {
                continue;
            }
            for (int col = 0; col < 5; ++col) {
                uint8_t bits = glyphs[letter - 'A'][col];
                size_t x = start + i * spacing + col * scale;
                if (scale == 1) {
                    pixels[x] = bits;
                } else {
                    uint8_t expanded = 0;
                    for (int bit = 0; bit < 4; ++bit) {
                        if (bits & (1 << (page * 4 + bit))) {
                            expanded |= 3 << (bit * 2);
                        }
                    }
                    pixels[x] = pixels[x + 1] = expanded;
                }
            }
        }
        draw_page(y + page * PAGE_HEIGHT, pixels);
    }
}

void flash_display_message(const char *title, const char *detail, const char *hint) {
    if (!display) {
        return;
    }
    if (last_step >= 0) {
        draw_text(BAR_Y, "", 1);
        last_step = -1;
    }
    draw_text(0, title, 2);
    draw_text(TEXT_Y, detail, 1);
    draw_text(56, hint, 1);
}

void flash_display_progress(size_t written, size_t total) {
    if (!display || total == 0) {
        return;
    }
    const int step = written >= total ? BAR_STEPS : written * BAR_STEPS / total;
    if (step == last_step) {
        return;
    }

    uint8_t pixels[OLED_WIDTH] = {0};
    const int left = (OLED_WIDTH - BAR_WIDTH) / 2;
    const int fill = step * (BAR_WIDTH - 2) / BAR_STEPS;
    pixels[left] = pixels[left + BAR_WIDTH - 1] = 0xff;
    memset(&pixels[left + 1], 0x81, BAR_WIDTH - 2);
    memset(&pixels[left + 1], 0xff, fill);
    draw_page(BAR_Y, pixels);
    last_step = step;
}
