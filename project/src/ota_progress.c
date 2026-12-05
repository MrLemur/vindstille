/*
 * ota_progress.c — OTA download progress and state on the LCD.
 *
 * The OTA client keeps its file offset in a client-side attribute on the OTA cluster
 * (updated after every block). Once a second this reads it and, while it is moving,
 * shows a percentage. The total size comes from the Zigbee OTA header (image size
 * field at byte 52) at the start of the storage slot, with a fallback estimate.
 * The offset survives a reboot, so the value at boot is only a baseline: the readout
 * appears when the offset changes.
 *
 * When the offset reaches the image size, or stops moving for OTA_IDLE_S seconds, the
 * PM2.5 digits switch to 900 + the OTA client state (see state_code()) for
 * OTA_STATE_HOLD_S seconds, so a stalled update can be read off the screen.
 *
 * Stall recovery: if the offset moved during this boot and then stays still for
 * OTA_STALL_RESET_S seconds while the client still reports "downloading" or
 * "download complete" (verifying), the device restarts. The OTA client then resumes
 * from the last saved page of the slot, which is what a manual power cycle did.
 */
#include "ota_progress.h"
#include "app.h"
#include "backlight.h"
#include "display.h"

#include "app/framework/include/af.h"
#include "app/framework/plugin/ota-storage-common/ota-storage.h"
#include "app/framework/plugin/ota-common/ota.h"

#define POLL_MS           1000u
#define OTA_IDLE_S        30u
#define OTA_STATE_HOLD_S  300u      // show the state code for 5 minutes
#define OTA_STALL_RESET_S 600u      // longer than the client's 5 min server-delay fallback
#define FALLBACK_TOTAL  225000u     // approximate size of our .ota files
#define OTA_MAGIC       0x0BEEF11Eu
#define HDR_LEN         56u

static sl_zigbee_af_event_t progress_event;
static uint32_t last_offset;
static uint32_t total;
static unsigned idle_s;
static bool shown;                 // percentage on screen
static bool state_shown;           // state code on screen
static unsigned state_s;
static bool moved;                 // the offset moved during this boot
static unsigned stall_s;
static bool baselined;

#define OFFSET_UNSET 0xFFFFFFFFu   // the attribute's default before any download

static bool read_offset(uint32_t *offset)
{
  uint8_t type;
  if (sl_zigbee_af_read_attribute(SENSOR_ENDPOINT, ZCL_OTA_BOOTLOAD_CLUSTER_ID,
                                  ZCL_FILE_OFFSET_ATTRIBUTE_ID, CLUSTER_MASK_CLIENT,
                                  (uint8_t *)offset, sizeof(*offset), &type)
      != SL_ZIGBEE_ZCL_STATUS_SUCCESS) {
    return false;
  }
  if (*offset == OFFSET_UNSET) {
    *offset = 0;                            // no download has happened since boot
  }
  return true;
}

// The client's ImageUpgradeStatus attribute (written on every state change), or 0xFF.
static uint8_t read_status(void)
{
  uint8_t status = 0xFF, type;
  if (sl_zigbee_af_read_attribute(SENSOR_ENDPOINT, ZCL_OTA_BOOTLOAD_CLUSTER_ID,
                                  ZCL_IMAGE_UPGRADE_STATUS_ATTRIBUTE_ID, CLUSTER_MASK_CLIENT,
                                  &status, sizeof(status), &type)
      != SL_ZIGBEE_ZCL_STATUS_SUCCESS) {
    return 0xFF;
  }
  return status;
}

// Map ImageUpgradeStatus back to the client's internal BootloadState numbers
// (6 download, 7 verify, 8 waiting for upgrade end response, 9 countdown,
// 10 out of band). 0 covers all idle states (none, delay, discovery, query);
// 99 means the attribute could not be read.
static unsigned state_code(uint8_t status)
{
  switch (status) {
    case OTA_UPGRADE_STATUS_NORMAL:                         return 0;
    case OTA_UPGRADE_STATUS_DOWNLOAD_IN_PROGRESS:           return 6;
    case OTA_UPGRADE_STATUS_DOWNLOAD_COMPLETE:              return 7;
    case OTA_UPGRADE_STATUS_WAIT:                           return 8;
    case OTA_UPGRADE_STATUS_COUNTDOWN:                      return 9;
    case OTA_UPGRADE_STATUS_WAIT_TO_UPGRADE_VIA_OUT_OF_BAND: return 10;
    default:                                                return 99;
  }
}

static void find_total(void)
{
  uint8_t hdr[HDR_LEN];
  if (sl_zigbee_af_ota_storage_driver_read_cb(0, HDR_LEN, hdr)) {
    uint32_t magic = hdr[0] | (hdr[1] << 8) | (hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
    uint32_t size = hdr[52] | (hdr[53] << 8) | (hdr[54] << 16) | ((uint32_t)hdr[55] << 24);
    if (magic == OTA_MAGIC && size > HDR_LEN && size < 0x100000u) {
      total = size;
    }
  }
}

static void progress_handler(sl_zigbee_af_event_t *event)
{
  (void)event;
  uint32_t offset = 0;
  if (!baselined) {
    // The offset is stored across reboots; the first readable value is only a baseline.
    baselined = read_offset(&last_offset);
    sl_zigbee_af_event_set_delay_ms(&progress_event, POLL_MS);
    return;
  }
  uint8_t status = read_status();
  bool changed = read_offset(&offset) && offset != last_offset;
  if (changed) {
    last_offset = offset;
    idle_s = 0;
    stall_s = 0;
    shown = offset > 0;                     // moving: show (0 = a download just started)
    moved = offset > 0;
    state_shown = false;
    if (offset > HDR_LEN && total == 0) {
      find_total();
    }
  } else if (shown) {
    idle_s++;
  }

  if (shown) {
    if ((total != 0 && last_offset >= total) || idle_s >= OTA_IDLE_S) {
      shown = false;                        // finished or stalled: show the state instead
      state_shown = true;
      state_s = 0;
    } else {
      uint32_t t = total ? total : FALLBACK_TOTAL;
      uint32_t pct = (uint32_t)(((uint64_t)last_offset * 100u) / t);
      if (pct > 99u && last_offset < t) pct = 99u;
      if (pct > 100u) pct = 100u;
      backlight_ota_hold(true);
      display_set_ota_progress((int)pct);
    }
  }

  if (state_shown) {
    if (++state_s > OTA_STATE_HOLD_S) {
      state_shown = false;                  // clear, stay disarmed until the offset moves
      total = 0;
      display_set_ota_progress(-1);
      backlight_ota_hold(false);
    } else {
      backlight_ota_hold(true);
      display_set_ota_state(state_code(status));
    }
  }

  // Stall recovery (see the top of the file). Only after the offset moved in this
  // boot, so a restart cannot repeat unless a resumed download stalls again.
  if (moved && !changed
      && (status == OTA_UPGRADE_STATUS_DOWNLOAD_IN_PROGRESS
          || status == OTA_UPGRADE_STATUS_DOWNLOAD_COMPLETE)) {
    if (++stall_s >= OTA_STALL_RESET_S) {
      NVIC_SystemReset();
    }
  } else if (!changed) {
    stall_s = 0;
  }
  sl_zigbee_af_event_set_delay_ms(&progress_event, POLL_MS);
}

void ota_progress_init(void)
{
  sl_zigbee_af_event_init(&progress_event, progress_handler);
  sl_zigbee_af_event_set_delay_ms(&progress_event, POLL_MS);
}
