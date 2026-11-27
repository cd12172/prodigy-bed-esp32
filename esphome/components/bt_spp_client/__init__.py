"""bt_spp_client: Bluetooth Classic serial port profile (SPP) client for ESPHome.

Connects out to one or more SPP devices, by MAC address or found by name
through a Bluetooth inquiry, and exposes the byte
stream through write() and an on_data trigger. ESP-IDF framework, original
ESP32 only. Cannot be combined with ESPHome's BLE components: this component
runs the Bluetooth controller in Classic-only mode.

Never run on hardware yet.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components.esp32 import (
    add_idf_sdkconfig_option,
    include_builtin_idf_component,
)
from esphome.const import (
    CONF_CHANNEL,
    CONF_ID,
    CONF_MAC_ADDRESS,
    CONF_ON_CONNECT,
    CONF_ON_DISCONNECT,
    CONF_TRIGGER_ID,
)

CODEOWNERS = []
DEPENDENCIES = ["esp32"]
CONFLICTS_WITH = ["esp32_ble", "esp32_ble_tracker", "ble_client"]
MULTI_CONF = True

CONF_PIN_CODE = "pin_code"
CONF_AUTHENTICATE = "authenticate"
CONF_ON_DATA = "on_data"
CONF_DEVICE_NAME = "device_name"

ns = cg.esphome_ns.namespace("bt_spp_client")
SppClient = ns.class_("SppClient", cg.Component)
SppConnectTrigger = ns.class_("SppConnectTrigger", automation.Trigger.template())
SppDisconnectTrigger = ns.class_("SppDisconnectTrigger", automation.Trigger.template())
SppDataTrigger = ns.class_(
    "SppDataTrigger", automation.Trigger.template(cg.std_vector.template(cg.uint8))
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(SppClient),
        # Without mac_address the device is found by a Bluetooth inquiry: the
        # first unclaimed device whose name starts with device_name is used
        # and remembered in flash.
        cv.Optional(CONF_MAC_ADDRESS): cv.mac_address,
        cv.Optional(CONF_DEVICE_NAME, default="LP BED CONTROL"): cv.string_strict,
        # RFCOMM server channel on the bed; 0 = discover it through SDP.
        cv.Optional(CONF_CHANNEL, default=0): cv.int_range(min=0, max=30),
        cv.Optional(CONF_PIN_CODE, default="0000"): cv.All(
            cv.string_strict, cv.Length(min=1, max=16)
        ),
        cv.Optional(CONF_AUTHENTICATE, default=False): cv.boolean,
        cv.Optional(CONF_ON_CONNECT): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(SppConnectTrigger)}
        ),
        cv.Optional(CONF_ON_DISCONNECT): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(SppDisconnectTrigger)}
        ),
        cv.Optional(CONF_ON_DATA): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(SppDataTrigger)}
        ),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    include_builtin_idf_component("bt")
    add_idf_sdkconfig_option("CONFIG_BT_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_BT_BLUEDROID_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_BT_CLASSIC_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_BT_SPP_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_BTDM_CTRL_MODE_BLE_ONLY", False)
    add_idf_sdkconfig_option("CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY", True)
    add_idf_sdkconfig_option("CONFIG_BTDM_CTRL_MODE_BTDM", False)

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    if CONF_MAC_ADDRESS in config:
        cg.add(var.set_address(config[CONF_MAC_ADDRESS].as_hex))
    cg.add(var.set_device_name(config[CONF_DEVICE_NAME]))
    cg.add(var.set_channel(config[CONF_CHANNEL]))
    cg.add(var.set_pin_code(config[CONF_PIN_CODE]))
    cg.add(var.set_authenticate(config[CONF_AUTHENTICATE]))

    for conf in config.get(CONF_ON_CONNECT, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)
    for conf in config.get(CONF_ON_DISCONNECT, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)
    for conf in config.get(CONF_ON_DATA, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(
            trigger, [(cg.std_vector.template(cg.uint8), "x")], conf
        )
