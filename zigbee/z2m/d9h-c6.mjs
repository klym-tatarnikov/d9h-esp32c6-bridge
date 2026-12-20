// Zigbee2MQTT external converter for the D9-H + ESP32-C6 bridge (model "D9H-C6").
// Install: copy to <z2m data>/external_converters/ and restart Zigbee2MQTT (2.x).
//
// EP1: temperature, humidity, CO2, PM2.5, battery (standard clusters, standard Z2M handling),
//      plus manufacturer-specific cluster 0xFC2B, attribute 0x0000 = formaldehyde, uint16 ug/m3.
// EP2..EP13: Analog Input (presentValue, float), see esp32c6/main/zigbee_ep.c:
//   2 AQI CN, 3 AQI US, 4..9 particle counts >0.3 ... >10 um per 0.1 L,
//   10 PM1 (ug/m3), 11 PM10 (ug/m3), 13 TVOC (ug/m3).
//   EP12 (formaldehyde, mg/m3) is not exposed: HCHO comes from the 0xFC2B attribute as `hcho`.
import * as m from 'zigbee-herdsman-converters/lib/modernExtend';
import * as exposes from 'zigbee-herdsman-converters/lib/exposes';
import {Zcl} from 'zigbee-herdsman';

// zigbee-herdsman matches clusters and attributes by their own `name` fields, so set both.
const D9H_CLUSTER = {
    name: 'd9hCustom',
    ID: 0xfc2b,
    attributes: {formaldehyde: {name: 'formaldehyde', ID: 0x0000, type: Zcl.DataType.UINT16}},
    commands: {},
    commandsResponse: {},
};

const e = exposes.presets;
const ea = exposes.access;

// endpoint: [key, decimals, reportable change]
const ANALOG = {
    2: ['aqi_cn', 0, 1],
    3: ['aqi_us', 0, 1],
    4: ['n0_3', 0, 1],
    5: ['n0_5', 0, 1],
    6: ['n1_0', 0, 1],
    7: ['n2_5', 0, 1],
    8: ['n5_0', 0, 1],
    9: ['n10', 0, 1],
    10: ['pm1', 0, 1],
    11: ['pm10', 0, 1],
    13: ['voc', 0, 1],
};

const fzAnalog = {
    cluster: 'genAnalogInput',
    type: ['attributeReport', 'readResponse'],
    convert: (model, msg) => {
        const a = ANALOG[msg.endpoint.ID];
        const v = msg.data.presentValue;
        if (!a || typeof v !== 'number') return;
        const [key, decimals] = a;
        return {[key]: Number.isNaN(v) ? null : Number(v.toFixed(decimals))};
    },
};

const analogExtend = {
    isModernExtend: true,
    fromZigbee: [fzAnalog],
    exposes: [
        e.numeric('pm1', ea.STATE).withUnit('µg/m³').withDescription('PM1.0'),
        e.numeric('pm10', ea.STATE).withUnit('µg/m³').withDescription('PM10'),
        e.numeric('voc', ea.STATE).withUnit('µg/m³').withDescription('TVOC'),
        e.numeric('aqi_cn', ea.STATE).withDescription('AQI from PM2.5, China HJ 633'),
        e.numeric('aqi_us', ea.STATE).withDescription('AQI from PM2.5, US EPA'),
        ...['0_3', '0_5', '1_0', '2_5', '5_0', '10'].map((s) =>
            e.numeric(`n${s}`, ea.STATE).withUnit('p/0.1L').withDescription(`Particles > ${s.replace('_', '.')} um per 0.1 L`),
        ),
    ],
    configure: [
        async (device, coordinatorEndpoint) => {
            for (const [id, [, , change]] of Object.entries(ANALOG)) {
                const ep = device.getEndpoint(Number(id));
                if (!ep) continue;
                await ep.bind('genAnalogInput', coordinatorEndpoint);
                await ep.configureReporting('genAnalogInput', [
                    {attribute: 'presentValue', minimumReportInterval: 10, maximumReportInterval: 300, reportableChange: change},
                ]);
            }
        },
    ],
};

export default {
    zigbeeModel: ['D9H-C6'],
    model: 'D9H-C6',
    vendor: 'DIY',
    description: 'D9-H air quality monitor with ESP32-C6 Zigbee bridge',
    extend: [
        m.deviceAddCustomCluster('d9hCustom', D9H_CLUSTER),
        m.temperature(),
        m.humidity(),
        m.co2(),
        m.pm25(),
        m.battery(),
        m.numeric({
            name: 'hcho', cluster: 'd9hCustom', attribute: 'formaldehyde', reporting: {min: 10, max: 300, change: 1},
            unit: 'µg/m³', access: 'STATE_GET', description: 'Formaldehyde (HCHO), integer µg/m³ (custom attribute)',
        }),
        analogExtend,
    ],
};
