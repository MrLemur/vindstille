/*
 * calibration.c — case self-heating compensation and user offsets (see calibration.h).
 */
#include "calibration.h"
#include "app.h"
#include "backlight.h"

#include <math.h>
#include "sl_sleeptimer.h"

#include "app/framework/include/af.h"
#include "nvm3_default.h"
#include "ota-client-policy-config.h"   // FW_VERSION, patched in by build_in_container.sh

#ifndef SL_ZIGBEE_AF_PLUGIN_OTA_CLIENT_POLICY_FIRMWARE_VERSION
#error "OTA client policy firmware version missing: firmwareBuild needs it"
#endif

#define TEMP_OFFSET_NVM3_KEY     0x0004DE06u
#define HUMIDITY_OFFSET_NVM3_KEY 0x0004DE07u
#define AUTO_COMP_NVM3_KEY       0x0004DE08u

static int16_t temp_offset;       // 0.01 degC
static int16_t humidity_offset;   // 0.01 %RH
static uint8_t auto_comp = 1;     // 1 = case-heat correction on

// Case self-heating model, like the stock firmware: the electronics and the
// backlight warm the sensor by about 2.0 + 0.85 * brightness degC once settled.
#define HEAT_BASE_C      2.0f
#define HEAT_BACKLIGHT_C 0.85f
#define HEAT_TAU_S       600.0f
#define HEAT_STEP_MAX_S  60.0f     // one filter step; keeps dt/tau <= 0.1, so no overshoot
#define HEAT_GAP_MAX_S   3600.0f   // a longer gap is treated as one hour

static float heat_comp;            // degC, 0 at boot, not persisted
static bool heat_started;
static uint32_t heat_last_tick;

static int16_t clamp16(int32_t v, int32_t lo, int32_t hi)
{
  if (v < lo) return (int16_t)lo;
  if (v > hi) return (int16_t)hi;
  return (int16_t)v;
}

static int16_t load(nvm3_ObjectKey_t key, int32_t lo, int32_t hi)
{
  int16_t stored = 0;
  if (nvm3_readData(nvm3_defaultHandle, key, &stored, sizeof(stored)) != ECODE_NVM3_OK) {
    return 0;
  }
  return clamp16(stored, lo, hi);
}

void calibration_init(void)
{
  temp_offset = load(TEMP_OFFSET_NVM3_KEY, TEMP_OFFSET_MIN, TEMP_OFFSET_MAX);
  humidity_offset = load(HUMIDITY_OFFSET_NVM3_KEY, HUMIDITY_OFFSET_MIN, HUMIDITY_OFFSET_MAX);

  uint8_t stored = 1;
  if (nvm3_readData(nvm3_defaultHandle, AUTO_COMP_NVM3_KEY, &stored, 1) != ECODE_NVM3_OK) {
    stored = 1;
  }
  auto_comp = stored ? 1 : 0;
}

void calibration_publish(void)
{
  // firmwareBuild is written here, with the other settings, on the first poll tick.
  // Written during init it is lost when the attribute table is set up.
  uint16_t build = (uint16_t)SL_ZIGBEE_AF_PLUGIN_OTA_CLIENT_POLICY_FIRMWARE_VERSION;
  (void)sl_zigbee_af_write_manufacturer_specific_server_attribute(
      SENSOR_ENDPOINT, ZCL_DEBUG_CLUSTER, ZCL_DEBUG_FIRMWARE_BUILD_ATTR,
      MGM_MANUFACTURER_CODE, (uint8_t *)&build, ZCL_INT16U_ATTRIBUTE_TYPE);
  (void)sl_zigbee_af_write_manufacturer_specific_server_attribute(
      SENSOR_ENDPOINT, ZCL_DEBUG_CLUSTER, ZCL_DEBUG_TEMP_OFFSET_ATTR,
      MGM_MANUFACTURER_CODE, (uint8_t *)&temp_offset, ZCL_INT16S_ATTRIBUTE_TYPE);
  (void)sl_zigbee_af_write_manufacturer_specific_server_attribute(
      SENSOR_ENDPOINT, ZCL_DEBUG_CLUSTER, ZCL_DEBUG_HUMIDITY_OFFSET_ATTR,
      MGM_MANUFACTURER_CODE, (uint8_t *)&humidity_offset, ZCL_INT16S_ATTRIBUTE_TYPE);
  (void)sl_zigbee_af_write_manufacturer_specific_server_attribute(
      SENSOR_ENDPOINT, ZCL_DEBUG_CLUSTER, ZCL_DEBUG_AUTO_COMP_ATTR,
      MGM_MANUFACTURER_CODE, &auto_comp, ZCL_INT8U_ATTRIBUTE_TYPE);
}

void calibration_temp_changed(int16_t offset)
{
  int16_t v = clamp16(offset, TEMP_OFFSET_MIN, TEMP_OFFSET_MAX);
  if (v == temp_offset) {
    return;
  }
  temp_offset = v;
  (void)nvm3_writeData(nvm3_defaultHandle, TEMP_OFFSET_NVM3_KEY, &temp_offset, sizeof(temp_offset));
}

void calibration_humidity_changed(int16_t offset)
{
  int16_t v = clamp16(offset, HUMIDITY_OFFSET_MIN, HUMIDITY_OFFSET_MAX);
  if (v == humidity_offset) {
    return;
  }
  humidity_offset = v;
  (void)nvm3_writeData(nvm3_defaultHandle, HUMIDITY_OFFSET_NVM3_KEY, &humidity_offset, sizeof(humidity_offset));
}

void calibration_auto_changed(uint8_t on)
{
  uint8_t v = on ? 1 : 0;
  if (v == auto_comp) {
    return;
  }
  auto_comp = v;
  (void)nvm3_writeData(nvm3_defaultHandle, AUTO_COMP_NVM3_KEY, &auto_comp, 1);
}

static float clamp_rh(float h)
{
  if (!(h >= 0.0f)) return 0.0f;   // also catches NaN
  if (h > 100.0f) return 100.0f;
  return h;
}

// Saturation vapour pressure (Magnus), hPa.
static float psat(float t)
{
  return 6.112f * expf(17.62f * t / (243.12f + t));
}

static void heat_update(void)
{
  uint32_t now = sl_sleeptimer_get_tick_count();
  float dt = 0.0f;
  if (heat_started) {
    uint32_t ticks = now - heat_last_tick;   // wraps correctly
    dt = (float)ticks / (float)sl_sleeptimer_get_timer_frequency();
  }
  heat_started = true;
  heat_last_tick = now;
  if (!(dt > 0.0f)) return;
  if (dt > HEAT_GAP_MAX_S) dt = HEAT_GAP_MAX_S;

  float brightness = 0.0f;
  if (backlight_is_on()) {
    brightness = (float)backlight_level() / 100.0f;
    if (brightness > 1.0f) brightness = 1.0f;
  }
  float target = HEAT_BASE_C + HEAT_BACKLIGHT_C * brightness;

  // Steps of at most 60 s, so a 5-minute measure interval still eases in over
  // tau and the result never passes the target.
  while (dt > 0.0f) {
    float step = dt < HEAT_STEP_MAX_S ? dt : HEAT_STEP_MAX_S;
    heat_comp += (target - heat_comp) * (step / HEAT_TAU_S);
    dt -= step;
  }
}

void calibration_apply(float *celsius, float *rh)
{
  if (auto_comp) {
    heat_update();
  } else {
    heat_comp = 0.0f;        // re-enabling eases in again from 0
    heat_started = false;
  }
  if (auto_comp && heat_comp != 0.0f) {
    float t_in = *celsius;
    float t_out = t_in - heat_comp;
    float h = *rh * psat(t_in) / psat(t_out);
    *celsius = t_out;
    *rh = clamp_rh(h);
  }

  *celsius += (float)temp_offset / 100.0f;
  float h = *rh + (float)humidity_offset / 100.0f;
  *rh = clamp_rh(h);
}
