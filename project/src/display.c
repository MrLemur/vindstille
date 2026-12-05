/* VINDSTYRKA VK1621 display. GPIO routing recovered from the IKEA firmware;
 * segment positions cross-checked against the public VINDSTYRKA LCD map. */
#include "display.h"
#include "icons.h"
#include "em_gpio.h"
#include "em_timer.h"
#include "sl_clock_manager.h"
#include "sl_power_manager.h"
#include <stdbool.h>
#include <string.h>

#define LCD_PORT gpioPortC
#define LCD_CLOCK 3
#define LCD_DATA 2
#define LCD_BACKLIGHT 4
#define LCD_SELECT 5

static uint8_t pixels[128];
static const uint8_t digits[10] = {95, 6, 61, 47, 102, 107, 123, 14, 127, 111};

static void delay_edge(void)
{
  for (volatile unsigned i = 0; i < 80; i++) { }
}

static void bit(bool value)
{
  GPIO_PinOutClear(LCD_PORT, LCD_CLOCK);
  if (value) GPIO_PinOutSet(LCD_PORT, LCD_DATA);
  else GPIO_PinOutClear(LCD_PORT, LCD_DATA);
  delay_edge();
  GPIO_PinOutSet(LCD_PORT, LCD_CLOCK);
  delay_edge();
}

static void bits(uint32_t value, unsigned count)
{
  while (count--) bit((value >> count) & 1u);
}

static void command(uint8_t value)
{
  GPIO_PinOutClear(LCD_PORT, LCD_SELECT);
  bits(8, 4);
  bits(value, 8);
  GPIO_PinOutSet(LCD_PORT, LCD_SELECT);
  delay_edge();
}

static void number(unsigned value, const uint8_t pos[3])
{
  if (value > 999) value = 999;
  for (unsigned i = 0; i < 3; i++) {
    unsigned divisor = i == 0 ? 100 : i == 1 ? 10 : 1;
    unsigned digit = value / divisor % 10;
    uint8_t pattern = (i == 0 && value < 100) || (i == 1 && value < 10)
                        ? 0 : digits[digit];
    for (unsigned j = 0; j < 7; j++) pixels[pos[i] + j] = (pattern >> (6 - j)) & 1;
  }
}

static void flush(void)
{
  GPIO_PinOutClear(LCD_PORT, LCD_SELECT);
  bits(5, 3);
  bits(0, 6);
  for (unsigned i = 0; i < sizeof(pixels); i++) bit(pixels[i]);
  GPIO_PinOutSet(LCD_PORT, LCD_SELECT);
}

void display_init(void)
{
  GPIO_PinModeSet(LCD_PORT, LCD_CLOCK, gpioModePushPull, 1);
  GPIO_PinModeSet(LCD_PORT, LCD_DATA, gpioModePushPull, 0);
  GPIO_PinModeSet(LCD_PORT, LCD_SELECT, gpioModePushPull, 1);
  GPIO_PinModeSet(LCD_PORT, LCD_BACKLIGHT, gpioModePushPull, 1);
  command(0x52);
  command(0x30);
  command(0x00);
  command(0x0a);
  command(0x02);
  command(0x06);
  memset(pixels, 0, sizeof(pixels));
  flush();
}

// Backlight on PC4. Full brightness is a plain GPIO high; anything dimmer is PWM from
// TIMER3 (the chip is held in EM1 while PWM runs, as timers stop in EM2).
#define PWM_TIMER        TIMER3
#define PWM_TIMER_INDEX  3
#define PWM_TOP          1000u

static bool backlight_lit;
static uint8_t backlight_pct = 100;
static bool pwm_running;

static void pwm_stop(void)
{
  if (!pwm_running) {
    return;
  }
  TIMER_Enable(PWM_TIMER, false);
  GPIO->TIMERROUTE[PWM_TIMER_INDEX].ROUTEEN = 0;
  sl_power_manager_remove_em_requirement(SL_POWER_MANAGER_EM1);
  pwm_running = false;
}

static void pwm_start(uint32_t duty)
{
  if (!pwm_running) {
    sl_clock_manager_enable_bus_clock(SL_BUS_CLOCK_TIMER3);
    TIMER_Init_TypeDef init = TIMER_INIT_DEFAULT;
    init.enable = false;
    init.prescale = timerPrescale64;
    TIMER_Init(PWM_TIMER, &init);
    TIMER_InitCC_TypeDef cc = TIMER_INITCC_DEFAULT;
    cc.mode = timerCCModePWM;
    cc.cmoa = timerOutputActionToggle;
    TIMER_InitCC(PWM_TIMER, 0, &cc);
    TIMER_TopSet(PWM_TIMER, PWM_TOP);
    GPIO->TIMERROUTE[PWM_TIMER_INDEX].CC0ROUTE =
        ((uint32_t)LCD_PORT << _GPIO_TIMER_CC0ROUTE_PORT_SHIFT) |
        ((uint32_t)LCD_BACKLIGHT << _GPIO_TIMER_CC0ROUTE_PIN_SHIFT);
    GPIO->TIMERROUTE[PWM_TIMER_INDEX].ROUTEEN = GPIO_TIMER_ROUTEEN_CC0PEN;
    sl_power_manager_add_em_requirement(SL_POWER_MANAGER_EM1);
    TIMER_CompareBufSet(PWM_TIMER, 0, duty);
    TIMER_Enable(PWM_TIMER, true);
    pwm_running = true;
  } else {
    TIMER_CompareBufSet(PWM_TIMER, 0, duty);
  }
}

static void backlight_apply(void)
{
  if (!backlight_lit) {
    pwm_stop();
    GPIO_PinOutClear(LCD_PORT, LCD_BACKLIGHT);
  } else if (backlight_pct >= 100) {
    pwm_stop();
    GPIO_PinOutSet(LCD_PORT, LCD_BACKLIGHT);
  } else {
    // Quadratic curve so the slider feels even to the eye; never fully off while "on".
    uint32_t duty = (uint32_t)backlight_pct * backlight_pct / 10u;
    pwm_start(duty < 5u ? 5u : duty);
  }
}

static void draw_status(void);
static void flush(void);

void display_backlight_set(bool on)
{
  bool changed = on != backlight_lit;
  backlight_lit = on;
  backlight_apply();
  if (changed) {
    draw_status();                          // sun + level bars follow the backlight
    flush();
  }
}

void display_backlight_level_set(uint8_t percent)
{
  if (percent < 1) percent = 1;
  if (percent > 100) percent = 100;
  if (percent == backlight_pct) {
    return;
  }
  backlight_pct = percent;
  backlight_apply();
  if (backlight_lit) {
    draw_status();
    flush();
  }
}

// Segment positions (VK1621 RAM bit index) from the public VINDSTYRKA LCD map.
#define SEG_PM25_ICON      101
#define SEG_THERMOMETER    36
#define SEG_CELSIUS        63
#define SEG_FAHRENHEIT     52
#define SEG_WATER_DROP     64
#define SEG_HUMIDITY_PCT   92
#define SEG_TVOC_ICON      80
#define SEG_TVOC_UP        89
#define SEG_TVOC_DOWN      90
#define SEG_TVOC_STEADY    91   // "arrow right"
#define SEG_AQ_GREEN       60
#define SEG_AQ_GREEN_YEL   96
#define SEG_AQ_YELLOW      97
#define SEG_AQ_YELLOW_RED  98
#define SEG_AQ_RED         99
#define SEG_GROUND_LINE    100
#define SEG_PAIRING_ICON   103
#define SEG_WRENCH_ICON    106
#define SEG_BRIGHTNESS     35   // sun icon, shown while the backlight is on
#define SEG_BRIGHT_BAR0    32   // level bars 32 (tallest), 33, 34 (shortest)
#define SEG_AUTO_OFF       44   // shown while the backlight times out
// The LCD map calls this the pollen indicator. Vindstille uses it for VOC levels.
#define SEG_LEVEL_LINES    93
#define SEG_LEVEL_HIGH     88
#define SEG_LEVEL_MID      94
#define SEG_LEVEL_LOW      95

// Icons Home Assistant can light, in displayIcons bitmask order (see icons.h).
static const uint8_t user_icon_segments[ICON_COUNT] = {
  24,   // 0 window
  8,    // 1 living room
  16,   // 2 floor
  102,  // 3 air cleaner
  107,  // 4 add air cleaner
  104,  // 5 house
  105,  // 6 trees
};

static const uint8_t aq_segments[5] = {
  SEG_AQ_GREEN, SEG_AQ_GREEN_YEL, SEG_AQ_YELLOW, SEG_AQ_YELLOW_RED, SEG_AQ_RED
};

static const uint8_t pm_pos[3] = {9, 17, 25};
static uint16_t last_pm25_x10;
static int ota_percent = -1;          // >= 0 while an over-the-air readout is shown (percent, or 900 + state)
static bool ota_blink;

static const uint8_t temp_pos[3] = {37, 45, 53};
static int16_t last_temp_centi;       // Celsius x100, as measured
static bool temp_valid;
static bool fahrenheit;

static bool status_joined = true;     // assume joined until the stack says otherwise
static bool status_fault;
static uint16_t user_icons;
static bool mode_keep_awake;

// VOC trend: compare the latest index with the one TREND_LAG samples ago.
#define VOC_HISTORY 4
#define TREND_LAG   3
static uint16_t voc_history[VOC_HISTORY];
static unsigned voc_samples;

static unsigned pm25_level(uint16_t pm25_x10)
{
  // US-EPA style breakpoints in ug/m3: 12 / 35 / 55 / 150
  if (pm25_x10 < 120) return 0;
  if (pm25_x10 < 350) return 1;
  if (pm25_x10 < 550) return 2;
  if (pm25_x10 < 1500) return 3;
  return 4;
}

static unsigned voc_level(uint16_t index)
{
  // Sensirion VOC index: 100 is the long-term average, higher is worse.
  if (index <= 100) return 0;
  if (index <= 150) return 1;
  if (index <= 250) return 2;
  if (index <= 350) return 3;
  return 4;
}

// Temperature digits and the unit mark. The Zigbee value stays in Celsius; only the
// screen converts.
static void draw_temp(void)
{
  if (!temp_valid) {
    return;
  }
  int32_t centi = last_temp_centi;
  if (fahrenheit) {
    centi = centi * 9 / 5 + 3200;
  }
  number(centi < 0 ? 0 : (unsigned)((centi + 50) / 100), temp_pos);
  pixels[SEG_CELSIUS] = !fahrenheit;
  pixels[SEG_FAHRENHEIT] = fahrenheit;
}

static void draw_status(void)
{
  draw_temp();
  // The PM2.5 digits double as the OTA progress readout: percentage, PM icon off,
  // pairing icon blinking once a second.
  if (ota_percent >= 0) {
    number((unsigned)ota_percent, pm_pos);
    pixels[SEG_PM25_ICON] = 0;
  } else {
    number((last_pm25_x10 + 5u) / 10u, pm_pos);
    pixels[SEG_PM25_ICON] = 1;
  }
  pixels[SEG_PAIRING_ICON] = ota_percent >= 0 ? ota_blink : !status_joined;
  pixels[SEG_WRENCH_ICON] = status_fault;
  unsigned bars = backlight_pct > 66 ? 3 : backlight_pct > 33 ? 2 : 1;
  pixels[SEG_BRIGHTNESS] = backlight_lit;
  for (unsigned i = 0; i < 3; i++) {
    pixels[SEG_BRIGHT_BAR0 + 2 - i] = backlight_lit && i < bars;   // 34 is the shortest bar, 32 the tallest
  }
  pixels[SEG_AUTO_OFF] = !mode_keep_awake;
  for (unsigned i = 0; i < ICON_COUNT; i++) {
    pixels[user_icon_segments[i]] = (user_icons >> i) & 1u;
  }
}

void display_set_user_icons(uint16_t mask)
{
  if (mask == user_icons) {
    return;
  }
  user_icons = mask;
  draw_status();
  flush();
}

void display_set_keep_awake(bool keep_awake)
{
  if (keep_awake == mode_keep_awake) {
    return;
  }
  mode_keep_awake = keep_awake;
  draw_status();
  flush();
}

void display_set_status(bool joined, bool sensor_fault)
{
  if (joined == status_joined && sensor_fault == status_fault) {
    return;                                 // nothing changed, skip the LCD write
  }
  status_joined = joined;
  status_fault = sensor_fault;
  draw_status();
  flush();
}

void display_update(int16_t temperature, uint16_t humidity, uint16_t pm25_x10, uint16_t voc_x10)
{
  static const uint8_t humidity_pos[3] = {65, 73, 81};
  memset(pixels, 0, sizeof(pixels));
  last_temp_centi = temperature;
  temp_valid = true;
  number((humidity + 50u) / 100u, humidity_pos);
  last_pm25_x10 = pm25_x10;
  pixels[SEG_THERMOMETER] = pixels[SEG_WATER_DROP] = 1;
  pixels[SEG_HUMIDITY_PCT] = 1;

  // TVOC icon with a trend arrow (steady until there is enough history).
  uint16_t voc_index = voc_x10 / 10u;
  pixels[SEG_TVOC_ICON] = 1;
  unsigned arrow = SEG_TVOC_STEADY;
  if (voc_samples >= TREND_LAG) {
    uint16_t past = voc_history[(voc_samples - TREND_LAG) % VOC_HISTORY];
    int delta = (int)voc_index - (int)past;
    int threshold = (int)past / 10 > 10 ? (int)past / 10 : 10;   // 10 % or 10 index points
    if (delta > threshold) arrow = SEG_TVOC_UP;
    else if (delta < -threshold) arrow = SEG_TVOC_DOWN;
  }
  voc_history[voc_samples % VOC_HISTORY] = voc_index;
  voc_samples++;
  pixels[arrow] = 1;

  // VOC level on the three-line glyph: low up to index 150, mid up to 250, high above.
  pixels[SEG_LEVEL_LINES] = 1;
  pixels[voc_index <= 150 ? SEG_LEVEL_LOW : voc_index <= 250 ? SEG_LEVEL_MID : SEG_LEVEL_HIGH] = 1;

  // Air-quality bar: the worse of PM2.5 and VOC picks one segment.
  unsigned level = pm25_level(pm25_x10);
  unsigned vl = voc_level(voc_index);
  if (vl > level) level = vl;
  pixels[SEG_GROUND_LINE] = 1;
  pixels[aq_segments[level]] = 1;

  draw_status();
  flush();
}

// percent < 0 clears the readout and restores PM2.5. Called about once a second during
// a download, so it also drives the blink.
void display_set_ota_progress(int percent)
{
  if (percent > 100) percent = 100;
  if (percent < 0) {
    if (ota_percent < 0) {
      return;
    }
    ota_percent = -1;
    ota_blink = false;
  } else {
    ota_percent = percent;
    ota_blink = !ota_blink;
  }
  draw_status();
  flush();
}

// OTA client state after a download: 900 + code in the PM2.5 digits, pairing icon steady.
void display_set_ota_state(unsigned code)
{
  if (code > 99u) code = 99u;
  ota_percent = 900 + (int)code;
  ota_blink = true;
  draw_status();
  flush();
}

void display_set_temp_unit(bool use_fahrenheit)
{
  if (use_fahrenheit == fahrenheit) {
    return;
  }
  fahrenheit = use_fahrenheit;
  draw_status();                            // draw_status also redraws the temperature
  flush();
}
