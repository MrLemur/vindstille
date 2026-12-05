/*
 * app.c — Vindstille: application logic for the VINDSTYRKA Zigbee router.
 *
 * Built against Simplicity SDK 2025.6.3 (Zigbee App Framework, sl_zigbee_af_* API).
 *
 * Lifecycle:
 *   1. Boot -> sl_zigbee_af_main_init_cb inits the sensor + the measure event.
 *   2. The measure event: if not joined, run network steering and retry; once
 *      joined, read temperature and humidity, write the ZCL attributes, emit a
 *      debug line, and reschedule at the current cadence (30 s, or 10 s in
 *      debug mode). The reporting engine pushes attribute changes to the
 *      coordinator.
 */

#include "app.h"
#include "temp_sensor.h"
#include "debug.h"
#include "backlight.h"
#include "icons.h"
#include "ota_progress.h"
#include "display.h"
#include "factory_reset.h"
#include "calibration.h"

#include "app/framework/include/af.h"
#include "network-steering.h"

#include "sl_clock_manager.h"
#include "sl_sleeptimer.h"
#include "ota-client-policy-config.h"   // FW_VERSION, patched in by build_in_container.sh


#define JOIN_RETRY_MS  (60u * 1000u)

// ---------------------------------------------------------------------------
// Periodic measurement event
// ---------------------------------------------------------------------------
static sl_zigbee_af_event_t measure_event;
static void measure_event_handler(sl_zigbee_af_event_t *event);

// --- Software watchdog (see WATCHDOG_GRACE_MS in app.h) ---------------------
static sl_sleeptimer_timer_handle_t watchdog_timer;

static void watchdog_expired(sl_sleeptimer_timer_handle_t *handle, void *data)
{
  (void)handle; (void)data;
  // A full measurement cycle was missed, so the app hung. Reset to recover.
  NVIC_SystemReset();
}

// Re-arm the watchdog for 2× the current sample interval (+ grace). Called from
// init and at the top of every measure cycle; if it ever fires, we reset.
static void watchdog_kick(void)
{
  uint32_t ms = 2u * debug_measure_interval_ms() + WATCHDOG_GRACE_MS;
  // ms32 variant (out-param, not a return value): the watchdog timeout (minutes)
  // overflows the uint16 ms_to_tick. If the conversion is rejected, leave the
  // previously-armed timer running rather than disarming the watchdog.
  uint32_t ticks;
  if (sl_sleeptimer_ms32_to_tick(ms, &ticks) != SL_STATUS_OK) {
    return;
  }
  sl_sleeptimer_restart_timer(&watchdog_timer, ticks,
                              watchdog_expired, NULL, 0, 0);
}

static void schedule_next_measurement(void)
{
  // Cadence depends on mode: 10 s in debug, otherwise the configured interval.
  sl_zigbee_af_event_set_delay_ms(&measure_event, debug_measure_interval_ms());
}

/** Encode °C -> ZCL Temperature Measurement MeasuredValue (int16, 0.01 °C). */
static int16_t to_centidegrees(float celsius)
{
  return (int16_t)(celsius * 100.0f + (celsius >= 0 ? 0.5f : -0.5f));
}

static void measure_event_handler(sl_zigbee_af_event_t *event)
{
  (void)event;
  watchdog_kick();   // we reached the measure loop, so the app is alive

  // Not commissioned yet? Try to join an open network, then retry later.
  if (sl_zigbee_af_network_state() != SL_ZIGBEE_JOINED_NETWORK) {
    display_set_status(false, false);       // pairing icon until we are on a network
    sl_status_t st_steer = sl_zigbee_af_network_steering_start();
    (void)st_steer; // Steering might already be in progress (SL_STATUS_INVALID_STATE)
    debug_log("JOINTRACE nwkstate=%d steer_status=0x%04lX",
              (int)sl_zigbee_af_network_state(), (unsigned long)st_steer);
    sl_zigbee_af_event_set_delay_ms(&measure_event, JOIN_RETRY_MS);
    return;
  }

  float celsius = 0.0f, humidity = 0.0f;
  temp_sensor_status_t st = temp_sensor_read(&celsius, &humidity);
  uint8_t sensor_status = (uint8_t)st;
  (void)sl_zigbee_af_write_manufacturer_specific_server_attribute(
      SENSOR_ENDPOINT, ZCL_DEBUG_CLUSTER, ZCL_DEBUG_STATUS_ATTR,
      MGM_MANUFACTURER_CODE, &sensor_status, ZCL_INT8U_ATTRIBUTE_TYPE);
  if (st == TEMP_SENSOR_OK) {
    calibration_apply(&celsius, &humidity);   // the only place the user offsets are added
  }
  int16_t  centi    = to_centidegrees(celsius);
  uint16_t rh_centi = (uint16_t)(humidity * 100.0f + 0.5f);   // ZCL 0.01 %RH units
  if (st == TEMP_SENSOR_OK) {
    sl_zigbee_af_write_server_attribute(
        SENSOR_ENDPOINT, ZCL_TEMP_MEASUREMENT_CLUSTER,
        ZCL_TEMP_MEASURED_VALUE_ATTR, (uint8_t *)&centi, ZCL_INT16S_ATTRIBUTE_TYPE);
    sl_zigbee_af_write_server_attribute(
        SENSOR_ENDPOINT, ZCL_HUMIDITY_MEASUREMENT_CLUSTER,
        ZCL_HUMIDITY_MEASURED_VALUE_ATTR, (uint8_t *)&rh_centi, ZCL_INT16U_ATTRIBUTE_TYPE);
    uint16_t pm25 = 0, voc = 0;
    temp_sensor_get_air(&pm25, &voc);
    display_set_status(true, false);
    display_update(centi, rh_centi, pm25, voc);
    sl_zigbee_af_write_manufacturer_specific_server_attribute(
        SENSOR_ENDPOINT, ZCL_DEBUG_CLUSTER, ZCL_DEBUG_PM25_ATTR,
        MGM_MANUFACTURER_CODE, (uint8_t *)&pm25, ZCL_INT16U_ATTRIBUTE_TYPE);
    sl_zigbee_af_write_manufacturer_specific_server_attribute(
        SENSOR_ENDPOINT, ZCL_DEBUG_CLUSTER, ZCL_DEBUG_VOC_ATTR,
        MGM_MANUFACTURER_CODE, (uint8_t *)&voc, ZCL_INT16U_ATTRIBUTE_TYPE);
    debug_log("AIR pm25x10=%u vocx10=%u", (unsigned)pm25, (unsigned)voc);
  }

  if (st != TEMP_SENSOR_OK) {
    display_set_status(true, true);        // wrench icon while the sensor read is failing
  }

  // RTT log every cycle; mirrored to HA's debug cluster only in debug mode.
  int whole = centi / 100;
  int frac = (centi < 0 ? -centi : centi) % 100;
  debug_log("T=%s%d.%02dC RH=%u%% st=%u",
            (centi < 0 && whole == 0) ? "-" : "", whole, frac,
            (unsigned)(rh_centi / 100), (unsigned)st);

  schedule_next_measurement();
}

// ---------------------------------------------------------------------------
// App Framework callbacks
// ---------------------------------------------------------------------------
void sl_zigbee_af_main_init_cb(void)
{
  // Count this boot for the power-cycle factory-reset, before anything else so
  // the streak is captured even if later init misbehaves.
  factory_reset_boot_check();

  temp_sensor_init();
  debug_init();
  calibration_init();
  display_init();
  backlight_init();
  ota_progress_init();

  watchdog_kick();                                 // arm the software watchdog
  sl_zigbee_af_event_init(&measure_event, measure_event_handler);
  sl_zigbee_af_event_set_active(&measure_event);   // kick off join + measurement
}

/** Stack came up / down (join, rejoin, parent change). */
void sl_zigbee_af_stack_status_cb(sl_status_t status)
{
  if (status == SL_STATUS_NETWORK_DOWN) {
    factory_reset_network_down();
    display_set_status(false, false);      // pairing icon while not on a network
  }
  if (status == SL_STATUS_NETWORK_UP) {
    // Re-apply the TX power on every join/rejoin. Network steering sets it for a
    // fresh join, but a warm reboot of an already-joined device skips steering and
    // would otherwise run at the radio's default power.
    (void)sl_zigbee_set_radio_power(MGM_TX_POWER_DBM);
    sl_zigbee_af_event_set_active(&measure_event);  // start measuring promptly
  }
}

/** Commissioning finished. Retry later on failure. */
void sl_zigbee_af_network_steering_complete_cb(sl_status_t status,
                                               uint8_t totalBeacons,
                                               uint8_t joinAttempts,
                                               uint8_t finalState)
{
  (void)totalBeacons; (void)joinAttempts; (void)finalState;
  if (status != SL_STATUS_OK) {
    sl_zigbee_af_event_set_delay_ms(&measure_event, JOIN_RETRY_MS);
  }
}

/*
 * Fires whenever a ZCL attribute is written locally — including by the
 * coordinator over the air. Used to react to Home Assistant toggling debug mode.
 */
void sl_zigbee_af_post_attribute_change_cb(uint8_t endpoint,
                                           sl_zigbee_af_cluster_id_t clusterId,
                                           sl_zigbee_af_attribute_id_t attributeId,
                                           uint8_t mask,
                                           uint16_t manufacturerCode,
                                           uint8_t type,
                                           uint8_t size,
                                           uint8_t *value)
{
  (void)mask; (void)manufacturerCode; (void)type; (void)size;
  if (endpoint != SENSOR_ENDPOINT) {
    return;
  }
  if (clusterId == ZCL_ON_OFF_CLUSTER_ID && attributeId == ZCL_ON_OFF_ATTRIBUTE_ID) {
    backlight_on_off_changed(value[0] != 0);
    return;
  }
  if (clusterId != ZCL_DEBUG_CLUSTER) {
    return;
  }

  switch (attributeId) {
    case ZCL_DEBUG_ENABLED_ATTR:
      debug_set_enabled(value[0] != 0);
      sl_zigbee_af_event_set_active(&measure_event);   // apply new cadence now
      break;
    case ZCL_DEBUG_KEEP_AWAKE_ATTR:
      backlight_keep_awake_changed(value[0] != 0);
      break;
    case ZCL_DEBUG_TEMP_UNIT_ATTR:
      backlight_temp_unit_changed(value[0]);
      break;
    case ZCL_DEBUG_BRIGHTNESS_ATTR:
      backlight_brightness_changed(value[0]);
      break;
    case ZCL_DEBUG_TEMP_OFFSET_ATTR:
      calibration_temp_changed((int16_t)(value[0] | (value[1] << 8)));
      break;
    case ZCL_DEBUG_HUMIDITY_OFFSET_ATTR:
      calibration_humidity_changed((int16_t)(value[0] | (value[1] << 8)));
      break;
    case ZCL_DEBUG_AUTO_COMP_ATTR:
      calibration_auto_changed(value[0]);
      break;
    case ZCL_DEBUG_DISPLAY_ICONS_ATTR:
      icons_changed((uint16_t)(value[0] | (value[1] << 8)));
      break;
    case ZCL_DEBUG_INTERVAL_ATTR:
      debug_set_normal_interval_s((uint16_t)(value[0] | (value[1] << 8)));
      sl_zigbee_af_event_set_active(&measure_event);
      break;
    default:
      break;
  }
}
