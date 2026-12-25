#include "pc_connect.h"

#if !defined(LITE_VERSION)
#include "menu/gps/gps_hw.h"
#include "root/hal/bus_HAL.h"
#include <ArduinoJson.h>
#include <HardwareSerial.h>
#include <TinyGPS++.h>
#include <globals.h>

namespace {

bool g_active = false;
HardwareSerial g_ser(2);
TinyGPSPlus g_gps;
uint32_t g_lastEmit = 0;
uint32_t g_chars = 0;
uint32_t g_charsWindow = 0;

void emitGps() {
    const bool data = g_charsWindow > 0;
    const bool fix = g_gps.location.isValid() &&
                     (g_gps.location.lat() != 0.0 || g_gps.location.lng() != 0.0);
    JsonDocument doc;
    doc["evt"] = "gps";
    doc["data"] = data;
    doc["fix"] = fix;
    doc["sats"] = g_gps.satellites.isValid() ? (int)g_gps.satellites.value() : 0;
    if (fix) {
        doc["lat"] = g_gps.location.lat();
        doc["lon"] = g_gps.location.lng();
    }
    if (g_gps.altitude.isValid()) doc["alt"] = g_gps.altitude.meters();
    if (g_gps.date.isValid() && g_gps.time.isValid()) {
        char utc[24];
        snprintf(
            utc,
            sizeof(utc),
            "%04d-%02d-%02dT%02d:%02d:%02dZ",
            g_gps.date.year(),
            g_gps.date.month(),
            g_gps.date.day(),
            g_gps.time.hour(),
            g_gps.time.minute(),
            g_gps.time.second()
        );
        doc["utc"] = utc;
    }
    String out;
    serializeJson(doc, out);
    pcConnectEmitJson(out);
    g_charsWindow = 0;
}

} // namespace

bool pcConnectGpsActive() { return g_active; }

bool pcConnectGpsStart() {
    pcConnectStopRadio();
    releaseI2CBus();
#if !defined(HAS_LORA_CAP)
    gpsHwApplySource(GpsHwSource::GroveUnit);
#endif
    GpsHwInfo hw = gpsHwPrepare(g_ser);
    (void)hw;
    g_gps = TinyGPSPlus();
    g_chars = 0;
    g_charsWindow = 0;
    g_lastEmit = millis();
    g_active = true;
    pcConnectSetStatus(PcRadio::Gps, "gps.read", 0);
    return true;
}

void pcConnectGpsStop() {
    if (!g_active) return;
    g_ser.end();
    g_active = false;
}

void pcConnectGpsTick() {
    if (!g_active) return;
    while (g_ser.available() > 0) {
        char c = (char)g_ser.read();
        g_chars++;
        g_charsWindow++;
        g_gps.encode(c);
        pcConnectPollSerial();
    }
    if (millis() - g_lastEmit >= 1000) {
        g_lastEmit = millis();
        emitGps();
    }
}

#endif
