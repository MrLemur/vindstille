#ifndef VIND_DISPLAY_H
#define VIND_DISPLAY_H

#include <stdint.h>
#include <stdbool.h>

void display_init(void);
void display_backlight_set(bool on);
// pm25_x10 is PM2.5 in 0.1 ug/m3, voc_x10 is the Sensirion VOC index x10 (as in the
// Zigbee attributes). Draws the digits, the TVOC icon with a trend arrow and the
// air-quality bar.
void display_update(int16_t temperature, uint16_t humidity, uint16_t pm25_x10, uint16_t voc_x10);

// Status icons that persist between measurements. Redraws immediately.
void display_set_status(bool joined, bool sensor_fault);

// Backlight brightness, 1..100 %. Takes effect at once if the backlight is on, and
// sets the sun icon and level bars on the LCD.
void display_backlight_level_set(uint8_t percent);

// OTA download progress in the PM2.5 digits (0..100); negative restores normal display.
void display_set_ota_progress(int percent);
// OTA client state code shown as 900 + code in the PM2.5 digits (cleared by display_set_ota_progress(-1)).
void display_set_ota_state(unsigned code);

// Show the temperature in Fahrenheit instead of Celsius (screen only). Redraws at once.
void display_set_temp_unit(bool use_fahrenheit);

// Icons lit from Home Assistant: bitmask in the order of icons.h. Redraws immediately.
void display_set_user_icons(uint16_t mask);

// Backlight mode indicator: the auto-off icon shows while the backlight times out. Redraws immediately.
void display_set_keep_awake(bool keep_awake);

#endif
