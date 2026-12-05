# ZCL data model

`vindstille.zap` describes the device's Zigbee attributes. `slc generate` turns it into the firmware's attribute table. To open it in the editor:

```
zap config/zcl/vindstille.zap --sdk "$SI_SDK"
```

After editing the `.zap`, do a clean rebuild with `make firmware`. `slc generate` copies the file into `build/config/zcl/` only if no copy exists yet, so an incremental build keeps reading the old copy and a changed value (the Basic `modelId`, say) never reaches the firmware.

## Endpoint 1, HA Temperature Sensor (`0x0302`, profile `0x0104`)

Server clusters:

- Basic (`0x0000`): `modelId = Vindstille`, `manufacturerName = DIY`, power source `0x04` (DC, via USB-C). `modelId` must match `zigbeeModel` in the Z2M converter.
- Identify (`0x0003`).
- Temperature Measurement (`0x0402`): `MeasuredValue` (`0x0000`, INT16S), reportable.
- Relative Humidity Measurement (`0x0405`): `MeasuredValue` (`0x0000`, INT16U), reportable.
- Manufacturer cluster `0xFC10` (manufacturer code `0x1002`). The attribute list is in `custom-clusters.xml` and summarised in [docs/internals.md](../../../docs/internals.md#zigbee-attributes).

The attribute IDs, types and manufacturer code must match the `#define`s in `src/app.h` and the cluster definition in `project/integration/zigbee2mqtt/vindstille.js`.

## custom-clusters.xml

`0xFC10` is not a standard ZCL cluster, so ZAP needs an XML definition for it. `custom-clusters.xml` is modelled on the SDK's `sample-extensions.xml`.

`slc generate` drives ZAP with the SDK's own `zcl-zap.json` and ignores custom XML referenced from the `.zap`. So `build_in_container.sh` copies `custom-clusters.xml` into the SDK's ZCL directory and adds it to that file's `xmlFile[]` on every build. It can run repeatedly and survives an SDK update. If you rename the cluster or its attributes, change `custom-clusters.xml`, `src/app.h`, the `.zap` and the Z2M converter together.

The cluster ID is `0xFC10` and not `0xFC00` because the SDK's `sample-extensions.xml` already defines a `0xFC00`/`0x1002` cluster that would shadow ours.
