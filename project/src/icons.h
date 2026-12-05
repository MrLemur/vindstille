#ifndef VIND_ICONS_H
#define VIND_ICONS_H

#include <stdint.h>

// Spare LCD icons Home Assistant can light. One writable 16-bit bitmask attribute
// (0xFC10 / 0x0007 displayIcons), persisted in NVM3 so the icons survive a reboot.
// Bit order is shared with display.c and the Zigbee2MQTT converter:
//   0 window, 1 living room, 2 floor, 3 air cleaner, 4 add air cleaner, 5 house, 6 trees
#define ICON_COUNT 7
#define ICON_MASK_ALL ((1u << ICON_COUNT) - 1u)

void icons_init(void);                 // load from NVM3 and draw (display must be up)
void icons_publish(void);              // write the current mask to the attribute
void icons_changed(uint16_t mask);     // attribute written over the air

#endif
