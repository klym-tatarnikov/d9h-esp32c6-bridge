"""ZHA quirk (zigpy quirks v2) for the D9-H + ESP32-C6 bridge (manufacturer "DIY", model "D9H-C6").

Install: put this file in your custom quirks folder (configuration.yaml:
  zha:
    custom_quirks_path: /config/custom_zha_quirks/
), restart Home Assistant, then remove and re-pair the device.

ZHA already handles temperature, humidity, CO2 and PM2.5 on endpoint 1. This adds the
manufacturer-specific cluster 0xFC2B (attribute 0x0000 = formaldehyde, uint16 ug/m3) and names
the Analog Input endpoints 2..13, with units and device classes:
  2 AQI CN, 3 AQI US, 4..9 particle counts, 10 PM1, 11 PM10, 13 TVOC.
EP12 (formaldehyde, mg/m3) is not exposed: HCHO comes from cluster 0xFC2B in ug/m3.
Encodings: esp32c6/main/zigbee_ep.c.
"""
import zigpy.types as t
from zigpy.quirks import CustomCluster
from zigpy.quirks.v2 import QuirkBuilder
from zigpy.quirks.v2.homeassistant import CONCENTRATION_MICROGRAMS_PER_CUBIC_METER
from zigpy.quirks.v2.homeassistant.sensor import SensorDeviceClass, SensorStateClass
from zigpy.zcl import BaseAttributeDefs
from zigpy.zcl.clusters.general import AnalogInput
from zigpy.zcl.foundation import ZCLAttributeDef

UG = CONCENTRATION_MICROGRAMS_PER_CUBIC_METER

ANALOG = [  # endpoint, key, name, unit, device class
    (2, "aqi_cn", "AQI (China)", None, SensorDeviceClass.AQI),
    (3, "aqi_us", "AQI (US)", None, SensorDeviceClass.AQI),
    (4, "n0_3", "Particles >0.3 µm", "p/0.1L", None),
    (5, "n0_5", "Particles >0.5 µm", "p/0.1L", None),
    (6, "n1_0", "Particles >1.0 µm", "p/0.1L", None),
    (7, "n2_5", "Particles >2.5 µm", "p/0.1L", None),
    (8, "n5_0", "Particles >5.0 µm", "p/0.1L", None),
    (9, "n10", "Particles >10 µm", "p/0.1L", None),
    (10, "pm1", "PM1", UG, SensorDeviceClass.PM1),
    (11, "pm10", "PM10", UG, SensorDeviceClass.PM10),
    (13, "tvoc", "TVOC", UG, SensorDeviceClass.VOLATILE_ORGANIC_COMPOUNDS),
]


class D9hCustom(CustomCluster):
    cluster_id = 0xFC2B
    name = "D9H custom"
    ep_attribute = "d9h_custom"

    class AttributeDefs(BaseAttributeDefs):
        formaldehyde = ZCLAttributeDef(id=0x0000, type=t.uint16_t, access="rp")


builder = (
    QuirkBuilder("DIY", "D9H-C6")
    .replaces(D9hCustom)
    .sensor(
        D9hCustom.AttributeDefs.formaldehyde.name, D9hCustom.cluster_id,
        unit=UG, state_class=SensorStateClass.MEASUREMENT,
        translation_key="hcho_ug", fallback_name="Formaldehyde",
    )
)
for ep, key, name, unit, device_class in ANALOG:
    builder = builder.sensor(
        AnalogInput.AttributeDefs.present_value.name, AnalogInput.cluster_id, endpoint_id=ep,
        unit=unit, device_class=device_class, state_class=SensorStateClass.MEASUREMENT,
        translation_key=key, fallback_name=name,
    )
builder.add_to_registry()
