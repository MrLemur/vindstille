#ifndef APP_H
#define APP_H

#include <stdint.h>
#include <stdbool.h>

// --- Device data model (must match the ZAP configuration) ---------------
#define SENSOR_ENDPOINT              1
#define ZCL_TEMP_MEASUREMENT_CLUSTER 0x0402
#define ZCL_TEMP_MEASURED_VALUE_ATTR 0x0000   // int16, centi-degrees C
#define ZCL_HUMIDITY_MEASUREMENT_CLUSTER 0x0405
#define ZCL_HUMIDITY_MEASURED_VALUE_ATTR 0x0000   // uint16, 0.01 %RH units

// Manufacturer-specific "debug" cluster (defined in the ZAP, server on EP 1).
// Lets Home Assistant flip debug mode on/off and read a live debug line.
#define MGM_MANUFACTURER_CODE        0x1002   // DIY code, must match the ZAP and the Z2M converter
#define ZCL_DEBUG_CLUSTER            0xFC10   // 0xFC00 is taken by the SDK's sample XML
#define ZCL_DEBUG_ENABLED_ATTR       0x0000   // bool,        RW  (HA toggle)
#define ZCL_DEBUG_TEXT_ATTR          0x0001   // char string, reportable (log line)
#define ZCL_DEBUG_STATUS_ATTR        0x0002   // uint8,       reportable (0=OK,1=I2C,2=CRC)
#define ZCL_DEBUG_INTERVAL_ATTR      0x0003   // uint16 s,    RW  (normal cadence override)
#define ZCL_DEBUG_PM25_ATTR          0x0004   // uint16, PM2.5 in 0.1 ug/m3, reportable
#define ZCL_DEBUG_VOC_ATTR           0x0005   // uint16, VOC index x10, reportable
#define ZCL_DEBUG_KEEP_AWAKE_ATTR    0x0006   // bool, RW: hold the LCD backlight on (no timeout)
#define ZCL_DEBUG_DISPLAY_ICONS_ATTR 0x0007   // uint16 bitmask, RW: spare LCD icons (icons.h)
#define ZCL_DEBUG_BRIGHTNESS_ATTR    0x0008   // uint8 1..100 %, RW: backlight brightness
#define ZCL_DEBUG_TEMP_UNIT_ATTR     0x0009   // uint8, RW: 0 = Celsius, 1 = Fahrenheit (screen only)
#define ZCL_DEBUG_TEMP_OFFSET_ATTR   0x000A   // int16 0.01 degC, RW: temperature calibration offset
#define ZCL_DEBUG_HUMIDITY_OFFSET_ATTR 0x000B // int16 0.01 %RH, RW: humidity calibration offset
#define ZCL_DEBUG_AUTO_COMP_ATTR     0x000C   // uint8, RW: 1 = automatic case-heat correction on
#define ZCL_DEBUG_FIRMWARE_BUILD_ATTR 0x000D  // uint16, RO: FW_VERSION of the running image

// --- Behaviour tuning ----------------------------------------------------
#define MEASURE_INTERVAL_MS          (30u * 1000u)       // normal: 30 seconds
#define DEBUG_MEASURE_INTERVAL_MS    (10u * 1000u)       // debug:  10 seconds

// Radio TX power (dBm). The .slcp only sets this for network steering; app.c
// applies it again on every network-up so it also holds after a warm reboot,
// when an already-joined device skips steering.
#define MGM_TX_POWER_DBM             8

// Software watchdog: a sleeptimer re-armed each measure cycle. If a whole cycle
// is missed the MCU is reset. Timeout = 2x the current sample interval plus this
// grace, so it follows the normal, debug and custom cadence.
#define WATCHDOG_GRACE_MS            30000u

#endif  // APP_H
