#ifndef VIND_BACKLIGHT_H
#define VIND_BACKLIGHT_H

#include <stdbool.h>
#include <stdint.h>

// LCD backlight, top button (PA4), pairing button (PA3) and the two Zigbee switches.
//
//   - Backlight switch (On/Off cluster 0x0006) always shows the real backlight state.
//     Boot, a top-button press or an "on" command lights it for BACKLIGHT_TIMEOUT_MS.
//     An "off" command switches it off and also clears keep-awake.
//   - Keep-awake (manufacturer attribute 0xFC10/0x0006): while set, the backlight is
//     held on and the timeout is disabled. Persisted in NVM3 across reboots.
//   - Pairing button: a short press while un-joined starts network steering at once;
//     holding it for PAIRING_HOLD_MS leaves the network, resets and re-pairs.
#define BACKLIGHT_TIMEOUT_MS 10000u
#define PAIRING_HOLD_MS      5000u

void backlight_init(void);

// Called from sl_zigbee_af_post_attribute_change_cb for writes made over the air.
void backlight_on_off_changed(bool on);
void backlight_keep_awake_changed(bool keep_awake);
void backlight_temp_unit_changed(uint8_t unit);          // 0 Celsius, 1 Fahrenheit, persisted
void backlight_ota_hold(bool hold);                   // keep the light on while an OTA download shows
void backlight_brightness_changed(uint8_t percent);   // 1..100, persisted

// Current backlight state, for the case-heating compensation in calibration.c.
bool backlight_is_on(void);
uint8_t backlight_level(void);                        // 1..100, the setting even while off

#endif
