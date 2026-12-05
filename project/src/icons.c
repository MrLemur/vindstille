/*
 * icons.c — Home Assistant controlled LCD icons (see icons.h).
 */
#include "icons.h"
#include "app.h"
#include "display.h"

#include "app/framework/include/af.h"
#include "nvm3_default.h"

#define ICONS_NVM3_KEY 0x0004DE03u   // app key range; 0x4DE01 reset counter, 0x4DE02 keep-awake

static uint16_t mask;

void icons_init(void)
{
  uint16_t stored = 0;
  if (nvm3_readData(nvm3_defaultHandle, ICONS_NVM3_KEY, &stored, sizeof(stored)) == ECODE_NVM3_OK) {
    mask = stored & ICON_MASK_ALL;
  }
  display_set_user_icons(mask);
}

void icons_publish(void)
{
  (void)sl_zigbee_af_write_manufacturer_specific_server_attribute(
      SENSOR_ENDPOINT, ZCL_DEBUG_CLUSTER, ZCL_DEBUG_DISPLAY_ICONS_ATTR,
      MGM_MANUFACTURER_CODE, (uint8_t *)&mask, ZCL_INT16U_ATTRIBUTE_TYPE);
}

void icons_changed(uint16_t value)
{
  value &= ICON_MASK_ALL;
  if (value == mask) {
    return;
  }
  mask = value;
  (void)nvm3_writeData(nvm3_defaultHandle, ICONS_NVM3_KEY, &mask, sizeof(mask));
  display_set_user_icons(mask);
}
