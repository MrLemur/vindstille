// Zigbee2MQTT converter for Vindstille on the IKEA VINDSTYRKA.
//
// Zigbee2MQTT 2.x format (ES module + modernExtend).
//
// Install:
//   1. Copy this file into the external_converters directory alongside
//      configuration.yaml.
//   2. Enable advanced.enable_external_js in configuration.yaml.
//   3. Restart Z2M, then run "Reconfigure" on the device.
//
// This custom firmware keeps standard Temperature (0x0402) and Humidity (0x0405)
// clusters, but exposes PM2.5 and VOC on a manufacturer-specific cluster 0xFC10
// (mfg 0x1002): attr 0x0004 = PM2.5 in 0.1 ug/m3, attr 0x0005 = VOC index x10.

import {Zcl} from 'zigbee-herdsman';
import * as m from 'zigbee-herdsman-converters/lib/modernExtend';
import * as exposes from 'zigbee-herdsman-converters/lib/exposes';
import {logger} from 'zigbee-herdsman-converters/lib/logger';

const e = exposes.presets;
const ea = exposes.access;

// Spare LCD icons Home Assistant can light. One 16-bit mask attribute (0xFC10/0x0007);
// bit order MUST match firmware icons.h.
const ICONS = [
    ['window', 'Window icon on the LCD'],
    ['living_room', 'Living room icon on the LCD'],
    ['floor', 'Floor icon on the LCD'],
    ['air_cleaner', 'Air cleaner icon on the LCD'],
    ['air_cleaner_add', 'Add-air-cleaner icon on the LCD'],
    ['house', 'House icon on the LCD'],
    ['trees', 'Trees icon on the LCD'],
];
const iconKey = (name) => `icon_${name}`;
const pendingIconWrites = new WeakMap();

const displayIcons = {
    isModernExtend: true,
    exposes: ICONS.map(([name, description]) => e.binary(iconKey(name), ea.ALL, 'ON', 'OFF').withLabel(`LCD ${name.replace(/_/g, ' ')} icon`).withDescription(description)),
    fromZigbee: [
        {
            cluster: 'mgmDebug',
            type: ['attributeReport', 'readResponse'],
            convert: (model, msg) => {
                if (msg.data.displayIcons === undefined) return;
                const mask = msg.data.displayIcons;
                const out = {};
                ICONS.forEach(([name], bit) => {
                    out[iconKey(name)] = (mask >> bit) & 1 ? 'ON' : 'OFF';
                });
                return out;
            },
        },
    ],
    toZigbee: [
        {
            key: ICONS.map(([name]) => iconKey(name)),
            convertSet: async (entity, key, value) => {
                const bit = 1 << ICONS.findIndex(([name]) => iconKey(name) === key);
                const state = String(value).toUpperCase();
                if (state !== 'ON' && state !== 'OFF') throw new Error('Expected ON or OFF');
                const previous = pendingIconWrites.get(entity) ?? Promise.resolve();
                const write = previous.then(async () => {
                    const options = {manufacturerCode: 0x1002};
                    const {displayIcons: mask} = await entity.read('mgmDebug', ['displayIcons'], options);
                    if (!Number.isInteger(mask)) throw new Error('Could not read the LCD icon mask');
                    const nextMask = state === 'ON' ? mask | bit : mask & ~bit;
                    await entity.write('mgmDebug', {displayIcons: nextMask}, options);
                    return {state: {[key]: state}};
                });
                pendingIconWrites.set(entity, write.then(() => undefined, () => undefined));
                return write;
            },
            convertGet: async (entity) => {
                await entity.read('mgmDebug', ['displayIcons'], {manufacturerCode: 0x1002});
            },
        },
    ],
};

// Read the running firmware build once at configure time (it has no reporting).
const firmwareBuildRead = {
    isModernExtend: true,
    configure: [
        async (device) => {
            const endpoint = device.getEndpoint(1);
            if (!endpoint) return;
            try {
                await endpoint.read('mgmDebug', ['firmwareBuild'], {manufacturerCode: 0x1002});
            } catch (error) {
                logger.warning(`Could not read firmware build from ${device.ieeeAddr}: ${error.message}`, 'vindstille');
            }
        },
    ],
};

export default {
    zigbeeModel: ['Vindstille'],
    model: 'Vindstille',
    vendor: 'IKEA',
    description: 'IKEA VINDSTYRKA with Vindstille custom firmware (0.01 T/RH, PM2.5, VOC)',
    // OTA: image type 1 / manufacturer 0x1002, via ota.zigbee_ota_override_index_location
    ota: true,
    extend: [
        // On/Off cluster = LCD backlight (shows the real state; "off" also ends keep-awake)
        m.onOff({powerOnBehavior: false}),
        m.temperature({reporting: {min: 30, max: 300, change: 10}}),
        m.humidity({reporting: {min: 30, max: 300, change: 50}}),
        m.deviceAddCustomCluster('mgmDebug', {
            name: 'mgmDebug',
            ID: 0xfc10,
            manufacturerCode: 0x1002,
            attributes: {
                sensorStatus: {name: 'sensorStatus', ID: 0x0002, type: Zcl.DataType.UINT8},
                sampleInterval: {name: 'sampleInterval', ID: 0x0003, type: Zcl.DataType.UINT16, write: true},
                pm25: {name: 'pm25', ID: 0x0004, type: Zcl.DataType.UINT16},
                vocIndex: {name: 'vocIndex', ID: 0x0005, type: Zcl.DataType.UINT16},
                keepAwake: {name: 'keepAwake', ID: 0x0006, type: Zcl.DataType.BOOLEAN, write: true},
                displayIcons: {name: 'displayIcons', ID: 0x0007, type: Zcl.DataType.UINT16, write: true},
                backlightBrightness: {name: 'backlightBrightness', ID: 0x0008, type: Zcl.DataType.UINT8, write: true},
                tempUnit: {name: 'tempUnit', ID: 0x0009, type: Zcl.DataType.UINT8, write: true},
                tempOffset: {name: 'tempOffset', ID: 0x000a, type: Zcl.DataType.INT16, write: true},
                humidityOffset: {name: 'humidityOffset', ID: 0x000b, type: Zcl.DataType.INT16, write: true},
                autoCompensation: {name: 'autoCompensation', ID: 0x000c, type: Zcl.DataType.UINT8, write: true},
                firmwareBuild: {name: 'firmwareBuild', ID: 0x000d, type: Zcl.DataType.UINT16},
            },
            commands: {},
            commandsResponse: {},
        }),
        m.enumLookup({
            name: 'sensor_status',
            lookup: {ok: 0, i2c_error: 1, crc_error: 2},
            cluster: 'mgmDebug',
            attribute: 'sensorStatus',
            zigbeeCommandOptions: {manufacturerCode: 0x1002},
            description: 'Status of the last sensor read',
            access: 'STATE_GET',
            entityCategory: 'diagnostic',
            reporting: {min: 0, max: 300, change: 1},
        }),
        m.numeric({
            name: 'pm25',
            cluster: 'mgmDebug',
            attribute: 'pm25',
            reporting: {min: 30, max: 300, change: 10},
            scale: 10,            // firmware sends 0.1 ug/m3 -> ug/m3
            unit: 'µg/m³',
            description: 'Measured PM2.5 (particulate matter) concentration',
            access: 'STATE_GET',
        }),
        m.numeric({
            name: 'voc_index',
            cluster: 'mgmDebug',
            attribute: 'vocIndex',
            reporting: {min: 30, max: 300, change: 10},
            scale: 10,            // firmware sends index x10 -> index (1..500)
            unit: '',
            description: 'Sensirion VOC index (1-500, 100 = typical)',
            access: 'STATE_GET',
        }),
        m.binary({
            name: 'keep_awake',
            cluster: 'mgmDebug',
            attribute: 'keepAwake',
            valueOn: ['ON', 1],
            valueOff: ['OFF', 0],
            description: 'Keep the LCD backlight on (disables the 10 s timeout)',
            access: 'ALL',
            reporting: {min: 0, max: 3600, change: 1},
        }),
        m.numeric({
            name: 'backlight_brightness',
            cluster: 'mgmDebug',
            attribute: 'backlightBrightness',
            valueMin: 1,
            valueMax: 100,
            valueStep: 1,
            unit: '%',
            description: 'LCD backlight brightness (applies the next time the backlight is lit)',
            access: 'ALL',
            reporting: {min: 0, max: 3600, change: 1},
        }),
        m.numeric({
            name: 'measurement_interval',
            label: 'Measurement interval',
            cluster: 'mgmDebug',
            attribute: 'sampleInterval',
            valueMin: 2,
            valueMax: 3600,
            valueStep: 1,
            unit: 's',
            description: 'Time between sensor reads, independent of Zigbee reporting. Resets after a reboot.',
            access: 'ALL',
            entityCategory: 'config',
        }),
        m.enumLookup({
            name: 'display_temperature_unit',
            lookup: {celsius: 0, fahrenheit: 1},
            cluster: 'mgmDebug',
            attribute: 'tempUnit',
            description: 'Temperature unit on the LCD (Zigbee values stay in Celsius)',
            access: 'ALL',
            reporting: {min: 0, max: 3600, change: 1},
        }),
        m.numeric({
            name: 'temperature_offset',
            label: 'Temperature offset',
            cluster: 'mgmDebug',
            attribute: 'tempOffset',
            valueMin: -20,
            valueMax: 20,
            valueStep: 0.1,
            scale: 100,           // firmware stores 0.01 degC
            unit: '°C',
            description: 'Added to the measured temperature (reference minus reading)',
            access: 'ALL',
            entityCategory: 'config',
            reporting: {min: 0, max: 3600, change: 1},
        }),
        m.numeric({
            name: 'humidity_offset',
            label: 'Humidity offset',
            cluster: 'mgmDebug',
            attribute: 'humidityOffset',
            valueMin: -30,
            valueMax: 30,
            valueStep: 0.1,
            scale: 100,           // firmware stores 0.01 %RH
            unit: '%',
            description: 'Added to the measured humidity (reference minus reading)',
            access: 'ALL',
            entityCategory: 'config',
            reporting: {min: 0, max: 3600, change: 1},
        }),
        m.binary({
            name: 'auto_compensation',
            label: 'Automatic case-heat correction',
            cluster: 'mgmDebug',
            attribute: 'autoCompensation',
            valueOn: ['ON', 1],
            valueOff: ['OFF', 0],
            description: 'Remove the warming from the case and backlight before the offsets are added',
            access: 'ALL',
            entityCategory: 'config',
            reporting: {min: 0, max: 3600, change: 1},
        }),
        m.numeric({
            name: 'firmware_build',
            label: 'Firmware build',
            cluster: 'mgmDebug',
            attribute: 'firmwareBuild',
            description: 'FW_VERSION of the firmware the device is running (read from the device, unlike installed_version)',
            access: 'STATE_GET',
            entityCategory: 'diagnostic',
        }),
        firmwareBuildRead,
        displayIcons,
    ],
    meta: {},
};
