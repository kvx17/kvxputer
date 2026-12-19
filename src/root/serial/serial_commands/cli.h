#ifndef __SERIAL_CLI_H__
#define __SERIAL_CLI_H__

#include <Arduino.h>
#include <SimpleCLI.h>
#include <mutex>

class SerialCli {
public:
    SerialCli();
    void setup(void);

    // Command tree (~10 KB heap) is built on first use, not at boot: serialCli is
    // a global, so building it in the constructor cost that RAM before setup().
    bool parse(const String &input) {
        std::call_once(_built, [this]() { setup(); }); // serialcmds task and loopTask both parse
        return _cli.parse(input);
    }

private:
    SimpleCLI _cli;
    std::once_flag _built;
};

void cliErrorCallback(cmd_error *e);

#endif

//  TODO: more commands https://docs.flipper.net/development/cli#0Z9fs
