#include "pc_connect.h"

#if !defined(LITE_VERSION)
#include "root/serial/serial_commands/cli.h"
#include <ArduinoJson.h>
#include <SerialDevice.h>
#include <globals.h>

namespace {

class CaptureSerial : public SerialDevice {
public:
    String buf;

    void takeLine(String &line) {
        int nl = buf.indexOf('\n');
        if (nl < 0) {
            line = buf;
            buf = "";
        } else {
            line = buf.substring(0, nl);
            buf.remove(0, nl + 1);
        }
        if (line.endsWith("\r")) line.remove(line.length() - 1);
    }

    size_t println(const String &s) override { return print(s) + println(); }
    size_t println(size_t n) override { return print(String(n)) + println(); }
    size_t println(uint32_t n) override { return print(String(n)) + println(); }
    size_t println() override {
        buf += '\n';
        return 1;
    }
    size_t println(int n, int format) override { return print(n, format) + println(); }
    size_t print(int n, int format) override {
        char tmp[16];
        snprintf(tmp, sizeof(tmp), format == HEX ? "%X" : "%d", n);
        return print(String(tmp));
    }
    size_t print(const String &s) override {
        buf += s;
        return s.length();
    }
    void vprintf(const char *fmt, va_list args) override {
        char tmp[256];
        vsnprintf(tmp, sizeof(tmp), fmt, args);
        buf += tmp;
    }
    int read() override { return -1; }
    size_t write(uint8_t *str, size_t size) override {
        for (size_t i = 0; i < size; i++) buf += (char)str[i];
        return size;
    }
    void flush() override {}
    int available() override { return 0; }
    String readStringUntil(char) override { return String(); }
};

bool blockedCli(const String &cmd) {
    String c = cmd;
    c.toLowerCase();
    int sp = c.indexOf(' ');
    if (sp >= 0) c = c.substring(0, sp);
    static const char *kBlocked[] = {
        "loader", "nav", "navigate", "navigation", "option", "options", "screen", "display",
        "js", "run", "interpreter", "badusb", "webui", "reboot", "poweroff", "sleep",
        "pcconnect", "hello"
    };
    for (const char *b : kBlocked) {
        if (c == b) return true;
    }
    return false;
}

void emitCliText(const String &text) {
    JsonDocument doc;
    doc["evt"] = "cli";
    doc["text"] = text;
    String out;
    serializeJson(doc, out);
    pcConnectEmitJson(out);
}

} // namespace

void pcConnectCliHandle(const String &rest) {
    if (!rest.length()) {
        JsonDocument doc;
        doc["evt"] = "err";
        doc["cmd"] = "cli";
        doc["ok"] = false;
        doc["msg"] = "need command";
        String out;
        serializeJson(doc, out);
        pcConnectEmitJson(out);
        return;
    }
    if (blockedCli(rest)) {
        JsonDocument doc;
        doc["evt"] = "err";
        doc["cmd"] = "cli";
        doc["ok"] = false;
        doc["msg"] = "command not allowed";
        String out;
        serializeJson(doc, out);
        pcConnectEmitJson(out);
        return;
    }

    CaptureSerial cap;
    SerialDevice *prev = serialDevice;
    serialDevice = &cap;
    bool ok = serialCli.parse(rest);
    serialDevice = prev;

    while (cap.buf.length()) {
        String line;
        cap.takeLine(line);
        emitCliText(line);
    }

    JsonDocument doc;
    doc["evt"] = ok ? "ack" : "err";
    doc["cmd"] = "cli";
    doc["ok"] = ok;
    if (!ok) doc["msg"] = "command failed";
    String out;
    serializeJson(doc, out);
    pcConnectEmitJson(out);
}

#endif
