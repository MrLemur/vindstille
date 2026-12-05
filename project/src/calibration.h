#ifndef VIND_CALIBRATION_H
#define VIND_CALIBRATION_H

#include <stdint.h>

// User calibration offsets for temperature and humidity, set from Home Assistant.
// Writable attributes on 0xFC10, persisted in NVM3:
//   0x000A tempOffset      0.01 degC, -2000..2000
//   0x000B humidityOffset  0.01 %RH,  -3000..3000
//   0x000C autoCompensation uint8 0/1, default 1: case-heat correction on
#define TEMP_OFFSET_MIN     (-2000)
#define TEMP_OFFSET_MAX     2000
#define HUMIDITY_OFFSET_MIN (-3000)
#define HUMIDITY_OFFSET_MAX 3000

void calibration_init(void);                       // load from NVM3 (0 on any failure)
void calibration_publish(void);                    // write all three values to the attributes
void calibration_temp_changed(int16_t offset);     // attribute written over the air
void calibration_humidity_changed(int16_t offset); // attribute written over the air
void calibration_auto_changed(uint8_t on);         // attribute written over the air

// Correct a sensor reading: first remove the case self-heating (a low-pass of
// 2.0 + 0.85 * backlight brightness degC, tau 600 s, starting at 0 at boot) and
// recalculate humidity for the corrected temperature, then add the user offsets.
// The correction is skipped when autoCompensation is 0.
// Humidity is clamped to 0..100 %. Call once per measurement.
void calibration_apply(float *celsius, float *rh);

#endif
