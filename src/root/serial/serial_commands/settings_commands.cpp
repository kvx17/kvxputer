#include "settings_commands.h"
#include "root/hal/pahub.h"
#include <globals.h>

namespace {
bool parsePahubDev(const String &raw, PahubDevice &out) {
    String s = raw;
    s.trim();
    s.toLowerCase();
    if (s == "0" || s == "none") {
        out = PahubDevNone;
        return true;
    }
    if (s == "1" || s == "rfid2") {
        out = PahubDevRFID2;
        return true;
    }
    if (s == "2" || s == "nfc") {
        out = PahubDevNFC;
        return true;
    }
    if (s == "3" || s == "scroll") {
        out = PahubDevScroll;
        return true;
    }
    if (s == "4" || s == "joy2" || s == "joystick2") {
        out = PahubDevJoystick2;
        return true;
    }
    if (s == "5" || s == "rf433r") {
        out = PahubDevRF433R;
        return true;
    }
    return false;
}
} // namespace

uint32_t settingsCallback(cmd *c) {
    Command cmd(c);

    Argument setting_name_arg = cmd.getArgument("setting_name");
    Argument setting_value_arg = cmd.getArgument("setting_value");
    String setting_name = setting_name_arg.getValue();
    String setting_value = setting_value_arg.getValue();
    setting_name.trim();
    setting_value.trim();

    JsonDocument jsonDoc = kvxConfig.toJson();
    JsonObject setting = jsonDoc.as<JsonObject>();

    if (setting_name.length() == 0 && setting_value.length() == 0) {
        // no args, just prints current config
        String dump;
        serializeJsonPretty(jsonDoc, dump);
        serialDevice->println(dump);
        serialDevice->println("");
        return true;
    }

    // Pin/device settings live in kvxConfigPins, which is not part of
    // kvxConfig.toJson(); handle them before the kvxConfig whitelist check
    // below (otherwise they are wrongly rejected as "Invalid field name").
    {
        bool isPinField = true;
        if (setting_name == "bleName") kvxConfigPins.setBleName(setting_value);
        else if (setting_name == "irTx") kvxConfigPins.setIrTxPin(setting_value.toInt());
        else if (setting_name == "irTxRepeats")
            kvxConfigPins.setIrTxRepeats(static_cast<uint8_t>(setting_value.toInt()));
        else if (setting_name == "irRx") kvxConfigPins.setIrRxPin(setting_value.toInt());
        else if (setting_name == "rfTx") kvxConfigPins.setRfTxPin(setting_value.toInt());
        else if (setting_name == "rfRx") kvxConfigPins.setRfRxPin(setting_value.toInt());
        else if (setting_name == "rfModule")
            kvxConfigPins.setRfModule(static_cast<RFModules>(setting_value.toInt()));
        else if (setting_name == "rfFreq") kvxConfigPins.setRfFreq(setting_value.toFloat());
        else if (setting_name == "rfFxdFreq") kvxConfigPins.setRfFxdFreq(setting_value.toInt());
        else if (setting_name == "rfScanRange") kvxConfigPins.setRfScanRange(setting_value.toInt());
        else if (setting_name == "rfidModule")
            kvxConfigPins.setRfidModule(static_cast<RFIDModules>(setting_value.toInt()));
        else if (setting_name == "nfcModule")
            kvxConfigPins.setNfcModule(static_cast<RFIDModules>(setting_value.toInt()));
        else isPinField = false;
        if (isPinField) {
            serialDevice->println(setting_name + " = " + setting_value);
            return true;
        }
    }

    if (setting_name == "pahubEnabled" || setting_name == "pahubAddr" ||
        (setting_name.startsWith("pahubCh") && setting_name.length() == 8)) {
        if (setting_name == "pahubEnabled") {
            if (setting_value.length()) kvxConfig.setPahubEnabled(setting_value.toInt() != 0);
            serialDevice->println(String("pahubEnabled = ") + (kvxConfig.pahubEnabled ? "1" : "0"));
            return true;
        }
        if (setting_name == "pahubAddr") {
            if (setting_value.length()) {
                uint8_t addr = (uint8_t)strtol(setting_value.c_str(), nullptr, 0);
                kvxConfig.setPahubAddr(addr);
            }
            serialDevice->printf("pahubAddr = 0x%02X\n", kvxConfig.pahubAddr);
            return true;
        }
        int ch = setting_name.charAt(7) - '0';
        if (ch < 0 || ch > 5) {
            serialDevice->println("Invalid field name: " + setting_name);
            return false;
        }
        if (setting_value.length()) {
            PahubDevice dev = PahubDevNone;
            if (!parsePahubDev(setting_value, dev) || !kvxConfig.setPahubChannel((uint8_t)ch, dev)) {
                serialDevice->println("Invalid pahub channel assignment");
                return false;
            }
        }
        serialDevice->print(setting_name + " = ");
        serialDevice->println(pahubDeviceName((PahubDevice)kvxConfig.pahubChannels[ch]));
        return true;
    }

    if (setting[setting_name].isNull()) {
        serialDevice->println("Invalid field name: " + setting_name);
        return false;
    }

    if (setting_value.length() == 0) {
        serialDevice->print(setting_name + " = ");
        serialDevice->println(setting[setting_name].as<String>());
        return true;
    }

    // TODO: improve this logic and move to KvxputerConfig
    if (setting_name == "priColor") kvxConfig.setUiColor(setting_value.toInt());
    if (setting_name == "rot") kvxConfigPins.setRotation(setting_value.toInt());
    if (setting_name == "dimmerSet") kvxConfig.setDimmer(setting_value.toInt());
    if (setting_name == "bright") kvxConfig.setBright(setting_value.toInt());
    if (setting_name == "tmz") kvxConfig.setTmz(setting_value.toFloat());
    if (setting_name == "soundEnabled") kvxConfig.setSoundEnabled(setting_value.toInt());
    if (setting_name == "wifiAtStartup") kvxConfig.setWifiAtStartup(setting_value.toInt());
    if (setting_name == "webUI") {
        kvxConfig.setWebUICreds(
            setting_value.substring(0, setting_value.indexOf(",")),
            setting_value.substring(setting_value.indexOf(",") + 1)
        );
    }
    if (setting_name == "wifiAp") {
        kvxConfig.setWifiApCreds(
            setting_value.substring(0, setting_value.indexOf(",")),
            setting_value.substring(setting_value.indexOf(",") + 1)
        );
    }
    if (setting_name == "wifi") {
        kvxConfig.addWifiCredential(
            setting_value.substring(0, setting_value.indexOf(",")),
            setting_value.substring(setting_value.indexOf(",") + 1)
        );
    }
    if (setting_name == "wigleBasicToken") kvxConfig.setWigleBasicToken(setting_value);
    if (setting_name == "wdgwarsApiKey") kvxConfig.setWdgwarsApiKey(setting_value);
    if (setting_name == "devMode") kvxConfig.setDevMode(setting_value.toInt());
    if (setting_name == "disabledMenus") kvxConfig.addDisabledMenu(setting_value);

    return true;
}

uint32_t factoryResetCallback(cmd *c) {
    kvxConfig.factoryReset();
    serialDevice->println("Factory reset done");
    return true;
}

void createSettingsCommands(SimpleCLI *cli) {
    cli->addCommand("factory_reset", factoryResetCallback);

    Command cmd = cli->addCommand("set/tings", settingsCallback);
    cmd.addPosArg("setting_name", "");
    cmd.addPosArg("setting_value", "");
}
