#!/usr/bin/env bash
set -euo pipefail
PROJ=vindstille
PART=${PART:-MGM210L022JNF}
ROOT=/build/project
GEN=/build/gen
slc signature trust --sdk "$SI_SDK" >/dev/null 2>&1 || true
# inject custom cluster xml (custom debug cluster) into SDK zcl set
SDK_ZCL="$SI_SDK/protocol/zigbee/app/zcl"
[ -d "$SDK_ZCL" ] || SDK_ZCL="$SI_SDK/app/zcl"
if [ -f "$ROOT/config/zcl/custom-clusters.xml" ] && [ -d "$SDK_ZCL" ]; then
  cp "$ROOT/config/zcl/custom-clusters.xml" "$SDK_ZCL/mgm-custom-clusters.xml" || true
  python3 - "$SDK_ZCL/zcl-zap.json" <<'PY' || true
import json,sys,os
p=sys.argv[1]
if os.path.exists(p):
    j=json.load(open(p))
    if "mgm-custom-clusters.xml" not in j.get("xmlFile",[]):
        j["xmlFile"].append("mgm-custom-clusters.xml"); json.dump(j,open(p,"w"),indent=1)
PY
fi
slc generate "$ROOT/$PROJ.slcp" -d "$GEN" -o makefile --with "$PART" --sdk-package-path "$SI_SDK" --force
cp "$ROOT/config/sl_i2cspm_sensor_config.h" "$GEN/config/sl_i2cspm_sensor_config.h" 2>/dev/null || true
python3 - "$GEN/config/sl_zigbee_pro_stack_config.h" <<'PY'
import pathlib, re, sys
path = pathlib.Path(sys.argv[1])
text = path.read_text()
text, count = re.subn(r'(#define\s+SL_ZIGBEE_BINDING_TABLE_SIZE\s+)\d+', r'\g<1>8', text)
if count != 1:
    raise SystemExit("Could not set Zigbee binding table size")
path.write_text(text)
PY
python3 - "$GEN/config/ota-client-policy-config.h" "$GEN/config/app_properties_config.h" <<'PY'
import os, pathlib, re, sys
raw_version = os.environ.get("FW_VERSION", "1")
if not re.fullmatch(r"[0-9]+", raw_version) or not 1 <= int(raw_version) <= 65535:
    raise SystemExit("FW_VERSION must be an integer from 1 to 65535")
version = str(int(raw_version))
path = pathlib.Path(sys.argv[1])
text = path.read_text()
text, count = re.subn(r'(#define\s+SL_ZIGBEE_AF_PLUGIN_OTA_CLIENT_POLICY_IMAGE_TYPE_ID\s+)\d+', r'\g<1>1', text)
if count != 1:
    raise SystemExit("Could not set OTA image type id")
# current OTA file version reported to the OTA server (override with FW_VERSION=n)
text, count = re.subn(r'(#define\s+SL_ZIGBEE_AF_PLUGIN_OTA_CLIENT_POLICY_FIRMWARE_VERSION\s+)\d+', r'\g<1>' + version, text)
if count != 1:
    raise SystemExit("Could not set OTA firmware version")
path.write_text(text)
path = pathlib.Path(sys.argv[2])
text, count = re.subn(r'(#define\s+SL_APPLICATION_VERSION\s+)\d+', r'\g<1>' + version, path.read_text())
if count != 1:
    raise SystemExit("Could not set the embedded application version")
path.write_text(text)
PY
# OTA images go into the Gecko bootloader's storage slot 0 (0x84000), never raw flash at 0.
# With DO_NOT_USE_SLOTS an SDK assert fires at init (reset loop) and a download would overwrite the bootloader.
python3 - "$GEN/config/ota-storage-simple-eeprom-config.h" <<'PY'
import pathlib, re, sys
path = pathlib.Path(sys.argv[1])
text = path.read_text()
text, count = re.subn(r'(#define\s+SL_ZIGBEE_AF_PLUGIN_OTA_STORAGE_SIMPLE_EEPROM_GECKO_BOOTLOADER_STORAGE_SUPPORT\s+)\w+', r'\g<1>USE_FIRST_SLOT', text)
if count != 1:
    raise SystemExit("Could not set OTA storage slot mode")
path.write_text(text)
PY
make -C "$GEN" -f "$PROJ.Makefile" clean
make -C "$GEN" -f "$PROJ.Makefile" -j"$(nproc)" ARM_GCC_DIR="$ARM_GCC_DIR"
ls -la "$GEN"/build/debug/ 2>/dev/null || ls -la "$GEN"/build/*/ 2>/dev/null
