/*
 * backlight.c — LCD backlight timeout, buttons and the two Zigbee switches.
 *
 * Both buttons are active-low with internal pull-ups (recovered from the IKEA
 * firmware: PA4 = top button, PA3 = pairing button). They are polled from an
 * application event rather than a GPIO interrupt: the device is mains powered
 * and always awake, and polling keeps all work in app context (no ISR rules for
 * NVM3 writes or attribute writes).
 */
#include "backlight.h"
#include "app.h"
#include "display.h"
#include "factory_reset.h"
#include "icons.h"
#include "calibration.h"

#include "app/framework/include/af.h"
#include "network-steering.h"
#include "em_gpio.h"
#include "nvm3_default.h"

#define BTN_PORT        gpioPortA
#define TOP_PIN         4
#define PAIR_PIN        3

#define POLL_MS         30u
#define HOLD_POLLS      (PAIRING_HOLD_MS / POLL_MS)

#define BRIGHTNESS_NVM3_KEY 0x0004DE04u
#define TEMP_UNIT_NVM3_KEY  0x0004DE05u
#define KEEP_AWAKE_NVM3_KEY 0x0004DE02u   // app key range; 0x4DE01 is the factory-reset counter

static sl_zigbee_af_event_t poll_event;
static sl_zigbee_af_event_t timeout_event;

static bool backlight_on;
static bool keep_awake;
static bool attributes_synced;
static uint8_t brightness = 100;
static uint8_t temp_unit;        // 0 = Celsius, 1 = Fahrenheit
static bool ota_hold;            // an OTA download is on screen: keep the light on

typedef struct {
  bool stable;       // debounced level (true = released, high)
  bool last_raw;
  uint32_t down_polls;
  bool hold_fired;
} button_t;

static button_t top_btn = { true, true, 0, false };
static button_t pair_btn = { true, true, 0, false };

static void write_onoff_attr(void)
{
  uint8_t v = backlight_on ? 1 : 0;
  (void)sl_zigbee_af_write_server_attribute(SENSOR_ENDPOINT, ZCL_ON_OFF_CLUSTER_ID,
                                            ZCL_ON_OFF_ATTRIBUTE_ID, &v,
                                            ZCL_BOOLEAN_ATTRIBUTE_TYPE);
}

static void write_keep_awake_attr(void)
{
  uint8_t v = keep_awake ? 1 : 0;
  (void)sl_zigbee_af_write_manufacturer_specific_server_attribute(
      SENSOR_ENDPOINT, ZCL_DEBUG_CLUSTER, ZCL_DEBUG_KEEP_AWAKE_ATTR,
      MGM_MANUFACTURER_CODE, &v, ZCL_BOOLEAN_ATTRIBUTE_TYPE);
}

static void write_brightness_attr(void)
{
  (void)sl_zigbee_af_write_manufacturer_specific_server_attribute(
      SENSOR_ENDPOINT, ZCL_DEBUG_CLUSTER, ZCL_DEBUG_BRIGHTNESS_ATTR,
      MGM_MANUFACTURER_CODE, &brightness, ZCL_INT8U_ATTRIBUTE_TYPE);
}

static void write_temp_unit_attr(void)
{
  (void)sl_zigbee_af_write_manufacturer_specific_server_attribute(
      SENSOR_ENDPOINT, ZCL_DEBUG_CLUSTER, ZCL_DEBUG_TEMP_UNIT_ATTR,
      MGM_MANUFACTURER_CODE, &temp_unit, ZCL_INT8U_ATTRIBUTE_TYPE);
}

static void arm_timeout(void)
{
  if (backlight_on && !keep_awake && !ota_hold) {
    sl_zigbee_af_event_set_delay_ms(&timeout_event, BACKLIGHT_TIMEOUT_MS);
  } else {
    sl_zigbee_af_event_set_inactive(&timeout_event);
  }
}

// Set the real backlight state, publish it, and (re)arm the timeout.
static void apply_backlight(bool on)
{
  backlight_on = on;
  display_backlight_set(on);
  if (attributes_synced) {
    write_onoff_attr();
  }
  arm_timeout();
}

static void set_keep_awake(bool value)
{
  keep_awake = value;
  display_set_keep_awake(value);
  (void)nvm3_writeData(nvm3_defaultHandle, KEEP_AWAKE_NVM3_KEY, &value, 1);
  if (attributes_synced) {
    write_keep_awake_attr();
  }
}

static void timeout_event_handler(sl_zigbee_af_event_t *event)
{
  (void)event;
  sl_zigbee_af_event_set_inactive(&timeout_event);
  if (!keep_awake && !ota_hold) {
    apply_backlight(false);
  }
}

// Debounced edge detection: needs two identical polls (60 ms) to change state.
// Returns -1 on a press (falling), +1 on a release (rising), 0 otherwise.
static int button_poll(button_t *b, unsigned pin)
{
  bool raw = GPIO_PinInGet(BTN_PORT, pin) != 0;
  int edge = 0;
  if (raw == b->last_raw && raw != b->stable) {
    b->stable = raw;
    edge = raw ? 1 : -1;
  }
  b->last_raw = raw;
  return edge;
}

static void poll_event_handler(sl_zigbee_af_event_t *event)
{
  (void)event;

  if (!attributes_synced) {
    // First tick after boot: the stack and attribute store are up, publish state.
    attributes_synced = true;
    write_onoff_attr();
    write_keep_awake_attr();
    icons_publish();
    write_brightness_attr();
    write_temp_unit_attr();
    calibration_publish();
  }

  // Top button: wake the backlight / extend the timeout.
  if (button_poll(&top_btn, TOP_PIN) < 0) {
    apply_backlight(true);
  }

  // Pairing button: short press = steer now if un-joined; long hold = leave + re-pair.
  int pair_edge = button_poll(&pair_btn, PAIR_PIN);
  if (pair_edge < 0) {
    pair_btn.down_polls = 0;
    pair_btn.hold_fired = false;
    apply_backlight(true);                 // visible feedback that the press registered
  } else if (!pair_btn.stable) {
    if (!pair_btn.hold_fired && ++pair_btn.down_polls >= HOLD_POLLS) {
      pair_btn.hold_fired = true;
      factory_reset_leave_network_and_reset();
    }
  } else if (pair_edge > 0 && !pair_btn.hold_fired) {
    if (sl_zigbee_af_network_state() != SL_ZIGBEE_JOINED_NETWORK) {
      (void)sl_zigbee_af_network_steering_start();
    }
  }

  sl_zigbee_af_event_set_delay_ms(&poll_event, POLL_MS);
}

void backlight_init(void)
{
  GPIO_PinModeSet(BTN_PORT, TOP_PIN, gpioModeInputPull, 1);
  GPIO_PinModeSet(BTN_PORT, PAIR_PIN, gpioModeInputPull, 1);

  bool stored = false;
  uint8_t byte = 0;
  if (nvm3_readData(nvm3_defaultHandle, KEEP_AWAKE_NVM3_KEY, &byte, 1) == ECODE_NVM3_OK) {
    stored = byte != 0;
  }
  keep_awake = stored;
  uint8_t level = 0;
  if (nvm3_readData(nvm3_defaultHandle, BRIGHTNESS_NVM3_KEY, &level, 1) == ECODE_NVM3_OK
      && level >= 1 && level <= 100) {
    brightness = level;
  }
  display_backlight_level_set(brightness);
  uint8_t unit = 0;
  if (nvm3_readData(nvm3_defaultHandle, TEMP_UNIT_NVM3_KEY, &unit, 1) == ECODE_NVM3_OK && unit <= 1) {
    temp_unit = unit;
  }
  display_set_temp_unit(temp_unit != 0);
  display_set_keep_awake(keep_awake);
  icons_init();

  sl_zigbee_af_event_init(&timeout_event, timeout_event_handler);
  sl_zigbee_af_event_init(&poll_event, poll_event_handler);

  apply_backlight(true);                    // lit at boot; times out unless keep-awake
  sl_zigbee_af_event_set_delay_ms(&poll_event, POLL_MS);
}

void backlight_on_off_changed(bool on)
{
  if (on == backlight_on) {
    arm_timeout();                          // a repeated "on" just extends the timeout
    return;
  }
  if (!on && keep_awake) {
    set_keep_awake(false);                  // "off" also ends keep-awake
  }
  apply_backlight(on);
}

void backlight_keep_awake_changed(bool value)
{
  if (value == keep_awake) {
    return;
  }
  set_keep_awake(value);
  apply_backlight(true);                    // on: held lit; off: lit for one more timeout
}

void backlight_brightness_changed(uint8_t percent)
{
  if (percent < 1) percent = 1;
  if (percent > 100) percent = 100;
  if (percent == brightness) {
    return;
  }
  brightness = percent;
  (void)nvm3_writeData(nvm3_defaultHandle, BRIGHTNESS_NVM3_KEY, &brightness, 1);
  display_backlight_level_set(brightness);
  apply_backlight(true);                    // show the change, then time out as usual
}

void backlight_ota_hold(bool hold)
{
  if (hold == ota_hold) {
    return;
  }
  ota_hold = hold;
  apply_backlight(true);                    // lit now; on release it times out as usual
}

void backlight_temp_unit_changed(uint8_t unit)
{
  if (unit > 1) unit = 1;
  if (unit == temp_unit) {
    return;
  }
  temp_unit = unit;
  (void)nvm3_writeData(nvm3_defaultHandle, TEMP_UNIT_NVM3_KEY, &temp_unit, 1);
  display_set_temp_unit(temp_unit != 0);
}

bool backlight_is_on(void)
{
  return backlight_on;
}

uint8_t backlight_level(void)
{
  return brightness;
}
