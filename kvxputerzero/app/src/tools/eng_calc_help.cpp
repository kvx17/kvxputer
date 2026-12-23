#include "eng_calc_help.h"

#include "i18n.h"

#include <sstream>

namespace tools::engcalc {

namespace {

// The help is English; every line is translated on its own, because many lines repeat.
std::string translated(const char* text) {
    std::istringstream lines(text);
    std::string out;
    for (std::string line; std::getline(lines, line);) {
        if (!out.empty()) out += '\n';
        if (line.rfind("Example: ", 0) == 0) out += sfmt(tr("Example: %s"), i18n::ltr(line.substr(9)).c_str());
        else out += tr(line.c_str());
    }
    return out;
}

const char* english_help(Op op) {
    switch (op) {
    case Op::Subnet:
        return N_("IPv4/IPv6 subnet math.") "\n"
               N_("Fields: IP, prefix or mask. Mode chip: bare / mask / split / hosts / v6.") "\n"
               N_("Leave unused fields blank.") "\n"
               "Example: 192.168.1.10/24\n"
               N_("Keys: F/X fields · Z/C mode · Enter run · Tab help");
    case Op::BaseConvert:
        return N_("Convert integers between bases.") "\n"
               N_("Fields: value, from-base, to-base. Optional width.") "\n"
               "Example: FF 16 10\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::ByteUnits:
        return N_("Byte size to human units.") "\n"
               N_("Fields: count, unit (B KB MB GiB…). Bare number = bytes.") "\n"
               "Example: 1.5 MiB\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::Resistor:
        return N_("Resistor color code to ohms.") "\n"
               N_("Mode: 4, 5 or 6 bands. Pick a color for every band.") "\n"
               "Example: brown black red gold\n"
               N_("Keys: F/X bands · Z/C color · Enter run · Tab help");
    case Op::LedResistor:
        return N_("Series resistor for an LED.") "\n"
               N_("Fields: supply V, LED Vf, current mA (default 20).") "\n"
               "Example: 5 2.0 20\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::VoltageDivider:
        return N_("Divider voltage or design R2.") "\n"
               N_("Mode: div / design / ratio. Fields: R1 R2 Vin or Vin Vout R1.") "\n"
               "Example: 10k 4.7k 5\n"
               N_("Keys: F/X fields · Z/C mode · Enter run · Tab help");
    case Op::Baud:
        return N_("Bit time and frame time from baud.") "\n"
               N_("Fields: baud, bits/frame (default 10).") "\n"
               "Example: 115200\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::Dbm:
        return N_("dBm and mW, optional gain.") "\n"
               N_("Fields: value, unit (dBm/mW/W), optional gain_dB.") "\n"
               "Example: 10 dbm 3\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::Epoch:
        return N_("Unix time and date.") "\n"
               N_("Mode: s / ms / date. Fields follow the mode.") "\n"
               "Example: 1700000000\n"
               N_("Keys: F/X fields · Z/C mode · Enter run · Tab help");
    case Op::Measure:
        return N_("Temp, length, or AWG wire.") "\n"
               N_("Mode: temp / len / awg. Enter value and unit.") "\n"
               "Example: temp 25 C\n"
               N_("Keys: F/X fields · Z/C mode · Enter run · Tab help");
    case Op::Bitmask:
        return N_("Set bits or decode a hex mask.") "\n"
               N_("Mode: bits / hex. Width 8/16/32/64.") "\n"
               "Example: bits 8 0,3,7\n"
               N_("Keys: F/X fields · Z/C mode · Enter run · Tab help");
    case Op::Crc:
        return N_("CRC-32 / CCITT / Modbus over hex or text.") "\n"
               N_("Mode chip picks algorithm; paste bytes or text.") "\n"
               "Example: crc32 deadbeef\n"
               N_("Keys: Z/C mode · Enter run · Tab help");
    case Op::Units:
        return N_("Convert units (length, mass…).") "\n"
               N_("Fields: value, from, to. Or list [dim].") "\n"
               "Example: 10 ft m\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::OhmsLaw:
        return N_("Ohm's law / power. Put - for the unknown.") "\n"
               N_("Fields: V I R W (any one blank/-).") "\n"
               "Example: v=12 r=100\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::VoltageDrop:
        return N_("DC wire voltage drop.") "\n"
               N_("Fields: metal (cu/al), length, amps, volts, AWG.") "\n"
               "Example: cu 15 10 120 12\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::Motor:
        return N_("Motor power / torque / rpm.") "\n"
               N_("Fields: hp, torque, rpm, eff%. Use - for unknown.") "\n"
               "Example: 1 - 1800 85\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::Gas:
        return N_("Boyle / ideal gas helpers.") "\n"
               N_("Mode: boyle / ideal / air. Fill known values, - unknown.") "\n"
               "Example: boyle 1 2 2 -\n"
               N_("Keys: F/X fields · Z/C mode · Enter run · Tab help");
    case Op::Flow:
        return N_("Pipe flow / volume / Darcy.") "\n"
               N_("Mode: q / dv / vol / darcy. Units mm, m/s, L/min.") "\n"
               "Example: q 20 1.5\n"
               N_("Keys: F/X fields · Z/C mode · Enter run · Tab help");
    case Op::Parallel:
        return N_("Parallel resistors.") "\n"
               N_("Add one value per row (10k, 4.7k…). Enter runs.") "\n"
               "Example: 10k 10k 1k\n"
               N_("Keys: Down adds a row · Bksp removes it · Enter run");
    case Op::RcTimer:
        return N_("RC time constant and charge time.") "\n"
               N_("Fields: R, C, optional charge %.") "\n"
               "Example: 10k 100n 90\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::Battery:
        return N_("Battery life from capacity and draw.") "\n"
               N_("Fields: mAh and mA (or hours).") "\n"
               "Example: 2000 100\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::Frequency:
        return N_("Frequency, period, wavelength.") "\n"
               N_("Fields: Hz or period or wave length [vf].") "\n"
               "Example: 433M\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::Pwm:
        return N_("PWM duty and high time.") "\n"
               N_("Fields: freq, duty% or high-time.") "\n"
               "Example: 1k 25\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::Percentage:
        return N_("Percent of, change, or ratio.") "\n"
               N_("Mode: of / change / ratio.") "\n"
               "Example: 15% 200\n"
               N_("Keys: F/X fields · Z/C mode · Enter run · Tab help");
    case Op::DateDiff:
        return N_("Days between dates or add days.") "\n"
               N_("Mode: diff / add. Dates YYYY-MM-DD.") "\n"
               "Example: 2024-01-01 2024-06-01\n"
               N_("Keys: F/X fields · Z/C mode · Enter run · Tab help");
    case Op::TimeDiff:
        return N_("Time difference or add duration.") "\n"
               N_("Fields: HH:MM … or full date-times.") "\n"
               "Example: 14:30 18:45\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::TipSplit:
        return N_("Tip and split a bill.") "\n"
               N_("Fields: bill, tip%, people.") "\n"
               "Example: 50 15 3\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::Distance:
        return N_("Great-circle distance (km/mi).") "\n"
               N_("Fields: lat1 lon1 lat2 lon2.") "\n"
               "Example: 40.7 -74 34.05 -118.2\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::Reactance:
        return N_("XC / XL / resonance.") "\n"
               N_("Mode: c / l / rc / lc. Enter F, R, C, L as needed.") "\n"
               "Example: c 1k 100n\n"
               N_("Keys: F/X fields · Z/C mode · Enter run · Tab help");
    case Op::Timer555:
        return N_("555 astable or monostable.") "\n"
               N_("Mode: astable / mono. Ra Rb C or R C.") "\n"
               "Example: 10k 10k 100n\n"
               N_("Keys: F/X fields · Z/C mode · Enter run · Tab help");
    case Op::Entropy:
        return N_("Password entropy / crack time.") "\n"
               N_("Paste a password, or len N charset.") "\n"
               "Example: hunter2\n"
               N_("Keys: Enter run · Tab help");
    case Op::HashId:
        return N_("Guess hash algorithm from a digest.") "\n"
               N_("Paste the hash string.") "\n"
               "Example: $2b$…\n"
               N_("Keys: Enter run · Tab help");
    case Op::Jwt:
        return N_("Decode JWT header and payload (no verify).") "\n"
               N_("Paste header.payload.signature.") "\n"
               N_("Keys: Enter run · Tab help");
    case Op::Xor:
        return N_("XOR cipher helper.") "\n"
               N_("Paste: key text   or   hex:0d text") "\n"
               N_("Keys: Enter run · Tab help");
    case Op::CidrAgg:
        return N_("Aggregate contiguous CIDR blocks.") "\n"
               N_("One net/pfx per row.") "\n"
               "Example: 10.0.0.0/24 10.0.1.0/24\n"
               N_("Keys: Down adds a row · Bksp removes it · Enter run");
    case Op::Oui:
        return N_("Guess vendor from a MAC or OUI.") "\n"
               N_("Field: MAC (preferred) or 24-bit OUI.") "\n"
               N_("Longer MA-M/MA-S/IAB need a full MAC. Private = unlisted name.") "\n"
               "Example: 24:0A:C4:11:22:33\n"
               N_("Keys: Enter · Tab help · F/X next field (Sym+F types F)");
    case Op::Fspl:
        return N_("Free-space path loss / link budget.") "\n"
               N_("Mode: loss / link. Freq + distance, or tx/rx gains.") "\n"
               "Example: 2.4G 1km\n"
               N_("Keys: F/X fields · Z/C mode · Enter run · Tab help");
    case Op::Transfer:
        return N_("Transfer time from size and rate.") "\n"
               N_("Fields: size (GiB…), rate (Mbps…).") "\n"
               "Example: 1GiB 100Mbps\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::Kwh:
        return N_("Energy cost.") "\n"
               N_("Fields: watts/hours/price or kWh + price.") "\n"
               "Example: 1500W 4h 0.25\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::Coord:
        return N_("Decimal and DMS coordinates.") "\n"
               N_("Fields: lat lon   or   d m s N d m s W") "\n"
               "Example: 40.7128 -74.006\n"
               N_("Keys: F/X fields · Enter run · Tab help");
    case Op::HexView:
        return N_("Hex dump of text or hex:bytes.") "\n"
               N_("Paste text or hex:68656c6c6f") "\n"
               N_("Keys: Enter run · Tab help");
    case Op::Count:
        break;
    }
    return N_("Enter values, then Enter. Tab opens help.");
}

} // namespace

std::string help_text(Op op) { return translated(english_help(op)); }

const char* life_help_text(int game) {
    switch (game) {
    case 0:
        return N_("Yu-Gi-Oh life points.\n"
               "Z/C pick side · F +step · X -step\n"
               "1/2/3 set step 100/500/1000 · H half · R reset\n"
               "Tab help · Esc back");
    case 1:
        return N_("Magic life / poison.\n"
               "Z/C side · F/X change · P poison mode\n"
               "1/5 step · S 20/40 start · R reset\n"
               "Tab help · Esc back");
    case 2:
        return "Truco Argentino.\n"
               "Z/C lado · 1/2/3 suman · X -1 · T 15/30\n"
               "Tab help · Esc back";
    default:
        break;
    }
    return N_("Life counter. Tab help · Esc back");
}

std::string scientific_help_text() {
    return translated(N_("Scientific expression calculator.") "\n"
           N_("Type sin(30)+sqrt(2), ans*pi, 2^10…") "\n"
           N_("DEG/RAD chip sets angle mode.") "\n"
           N_("Up opens the symbols · Left/Right pick · Enter inserts") "\n"
           N_("Enter evaluates · Tab help · Esc back"));
}

} // namespace tools::engcalc
