/*
 * temp_sensor.c — Sensirion SEN54 driver over the Silicon Labs I2CSPM
 * (I2C Simple Poll Master) driver instance named "sensor".
 *
 * Target: IKEA VINDSTYRKA (E2112). The SEN54 is wired to the EFR32MG21's
 * I2C0 with SDA = PC00, SCL = PC01 (recovered from the stock firmware's
 * GPIO route config).
 *
 * SEN5x protocol: 16-bit big-endian commands; data words are uint16 big-endian
 * each followed by a Sensirion CRC-8 byte (poly 0x31, init 0xFF).
 *   Start Measurement        0x0021  (full mode; fan + PM + RH/T/VOC)
 *   Read Data-Ready flag     0x0202  -> 1 word, LSB=1 when a new sample is ready
 *   Read Measured Values     0x03C4  -> 8 words (PM1.0/2.5/4/10, RH, T, VOC, NOx)
 *   Device Reset             0xD304
 * Ambient temperature = (int16)word[5] / 200 °C; humidity = (int16)word[4] / 100 %RH.
 * The application applies case-heat correction after reading these values.
 */

#include "temp_sensor.h"
#include "sl_i2cspm_instances.h"   // generated: exposes sl_i2cspm_sensor + init
#include "sl_sleeptimer.h"         // sl_sleeptimer_delay_millisecond()
#include "em_gpio.h"               // GPIO for I2C bus-recovery clock pulses

#include <stddef.h>
#include <stdint.h>

// I2C pin map — mirrors config/sl_i2cspm_sensor_config.h (SDA=PC00, SCL=PC01).
// Used only by the bus-recovery path; normal transfers go through I2CSPM.
#define I2C_SCL_PORT  gpioPortC
#define I2C_SCL_PIN   1
#define I2C_SDA_PORT  gpioPortC
#define I2C_SDA_PIN   0

#define SEN5X_ADDR               0x69       // 7-bit SEN5x I2C address
#define SEN5X_CMD_START_MEAS     0x0021     // full measurement (fan on)
#define SEN5X_CMD_READ_READY     0x0202     // data-ready flag
#define SEN5X_CMD_READ_MEAS      0x03C4     // read measured values (8 words)
#define SEN5X_CMD_RESET          0xD304     // device reset

// Timings (datasheet): command execution ~20 ms; reset ~100 ms; full-mode fan
// spin-up means the first valid sample lands ~1 s after start.
#define SEN5X_CMD_DELAY_MS       20
#define SEN5X_RESET_MS           100
#define SEN5X_READY_POLL_MS      100
#define SEN5X_READY_MAX_POLLS    20         // up to ~2 s waiting for first sample

// CRC-8, polynomial 0x31, init 0xFF (Sensirion standard).
static uint8_t sen5x_crc(const uint8_t *data, int len)
{
  uint8_t crc = 0xFF;
  for (int i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++) {
      crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
    }
  }
  return crc;
}

// Send a bare 16-bit command (no arguments).
static temp_sensor_status_t sen5x_send_cmd(uint16_t cmd)
{
  I2C_TransferSeq_TypeDef seq;
  uint8_t tx[2] = { (uint8_t)(cmd >> 8), (uint8_t)(cmd & 0xFF) };
  seq.addr        = SEN5X_ADDR << 1;
  seq.flags       = I2C_FLAG_WRITE;
  seq.buf[0].data = tx;
  seq.buf[0].len  = sizeof(tx);
  return (I2CSPM_Transfer(sl_i2cspm_sensor, &seq) == i2cTransferDone)
         ? TEMP_SENSOR_OK : TEMP_SENSOR_ERR_I2C;
}

// Issue a read command, wait, then read `nwords` CRC-protected words into out[].
static temp_sensor_status_t sen5x_read_words(uint16_t cmd, uint16_t *out, int nwords)
{
  if (sen5x_send_cmd(cmd) != TEMP_SENSOR_OK) {
    return TEMP_SENSOR_ERR_I2C;
  }
  sl_sleeptimer_delay_millisecond(SEN5X_CMD_DELAY_MS);

  uint8_t rx[24];                      // max 8 words * 3 bytes
  int nbytes = nwords * 3;
  if (nbytes > (int)sizeof(rx)) {
    return TEMP_SENSOR_ERR_I2C;
  }

  I2C_TransferSeq_TypeDef seq;
  seq.addr        = SEN5X_ADDR << 1;
  seq.flags       = I2C_FLAG_READ;
  seq.buf[0].data = rx;
  seq.buf[0].len  = nbytes;
  if (I2CSPM_Transfer(sl_i2cspm_sensor, &seq) != i2cTransferDone) {
    return TEMP_SENSOR_ERR_I2C;
  }

  for (int i = 0; i < nwords; i++) {
    const uint8_t *w = &rx[i * 3];
    if (sen5x_crc(w, 2) != w[2]) {
      return TEMP_SENSOR_ERR_CRC;
    }
    out[i] = (uint16_t)((w[0] << 8) | w[1]);
  }
  return TEMP_SENSOR_OK;
}

static bool sen5x_data_ready(void)
{
  uint16_t w;
  if (sen5x_read_words(SEN5X_CMD_READ_READY, &w, 1) != TEMP_SENSOR_OK) {
    return false;
  }
  return (w & 0x0001) != 0;   // low byte bit0 = data ready
}

static void i2c_bus_recover(void)
{
  GPIO_PinModeSet(I2C_SCL_PORT, I2C_SCL_PIN, gpioModeWiredAnd, 1);  // open-drain, released
  GPIO_PinModeSet(I2C_SDA_PORT, I2C_SDA_PIN, gpioModeWiredAnd, 1);

  for (int i = 0; i < 9 && GPIO_PinInGet(I2C_SDA_PORT, I2C_SDA_PIN) == 0; i++) {
    GPIO_PinOutClear(I2C_SCL_PORT, I2C_SCL_PIN);
    sl_sleeptimer_delay_millisecond(1);
    GPIO_PinOutSet(I2C_SCL_PORT, I2C_SCL_PIN);
    sl_sleeptimer_delay_millisecond(1);
  }

  // STOP condition: SDA low->high while SCL is high.
  GPIO_PinOutClear(I2C_SDA_PORT, I2C_SDA_PIN);
  sl_sleeptimer_delay_millisecond(1);
  GPIO_PinOutSet(I2C_SDA_PORT, I2C_SDA_PIN);
  sl_sleeptimer_delay_millisecond(1);

  sl_i2cspm_init_instances();
}

void temp_sensor_init(void)
{
  // sl_i2cspm_init_instances() (generated startup) already brought the bus up.
  // Reset the sensor to a known state, then start a full measurement. The fan
  // then runs continuously, so
  // samples are always fresh when temp_sensor_read() is called. Errors here are
  // ignored; the first read reports any I2C fault.
  (void)sen5x_send_cmd(SEN5X_CMD_RESET);
  sl_sleeptimer_delay_millisecond(SEN5X_RESET_MS);
  (void)sen5x_send_cmd(SEN5X_CMD_START_MEAS);
  // Give the fan/sensor a moment; the first read also polls data-ready.
  sl_sleeptimer_delay_millisecond(SEN5X_CMD_DELAY_MS);
}

static uint16_t s_pm25_x10, s_voc_x10;

void temp_sensor_get_air(uint16_t *pm25_x10_out, uint16_t *voc_x10_out)
{
  if (pm25_x10_out != NULL) { *pm25_x10_out = s_pm25_x10; }
  if (voc_x10_out != NULL) { *voc_x10_out = s_voc_x10; }
}

static temp_sensor_status_t sen5x_measure(float *celsius_out, float *rh_out)
{
  // Wait (bounded) for a fresh sample so the first read after boot isn't 0xFFFF.
  for (int i = 0; i < SEN5X_READY_MAX_POLLS && !sen5x_data_ready(); i++) {
    sl_sleeptimer_delay_millisecond(SEN5X_READY_POLL_MS);
  }

  uint16_t v[8];
  temp_sensor_status_t st = sen5x_read_words(SEN5X_CMD_READ_MEAS, v, 8);
  if (st != TEMP_SENSOR_OK) {
    return st;
  }

  // v[1] = PM2.5 (/10 ug/m3); v[6] = VOC index (/10). 0xFFFF = not ready/invalid.
  s_pm25_x10 = v[1];
  s_voc_x10 = v[6];

  // v[4] = ambient humidity (int16, /100 %RH); v[5] = ambient temp (int16, /200 °C).
  if (celsius_out != NULL) {
    *celsius_out = (float)((int16_t)v[5]) / 200.0f;
  }
  if (rh_out != NULL) {
    float rh = (float)((int16_t)v[4]) / 100.0f;
    *rh_out = (rh < 0.0f) ? 0.0f : (rh > 100.0f ? 100.0f : rh);
  }
  return TEMP_SENSOR_OK;
}

temp_sensor_status_t temp_sensor_read(float *celsius_out, float *rh_out)
{
  temp_sensor_status_t st = sen5x_measure(celsius_out, rh_out);
  if (st == TEMP_SENSOR_ERR_I2C) {
    // A bus error can mean a slave is holding SDA low. Clock the bus free,
    // restart measurement, and retry once.
    i2c_bus_recover();
    (void)sen5x_send_cmd(SEN5X_CMD_START_MEAS);
    sl_sleeptimer_delay_millisecond(SEN5X_CMD_DELAY_MS);
    st = sen5x_measure(celsius_out, rh_out);
  }
  return st;
}
