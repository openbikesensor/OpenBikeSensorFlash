#pragma once

#include <stddef.h>

void flash_display_init(void);
void flash_display_message(const char *text);
void flash_display_progress(size_t written, size_t total);
