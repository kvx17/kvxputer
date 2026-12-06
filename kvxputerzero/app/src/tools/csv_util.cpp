#include "csv_util.h"

namespace tools {
namespace {

void pad_width(std::vector<std::string>& row, size_t width) {
    if (row.size() < width) row.resize(width);
}

} // namespace

std::string csv_escape(std::string s) {
    for (char& c : s) {
        if (c == '\n' || c == '\r') c = ' ';
    }
    if (s.find_first_of(",\"") == std::string::npos) return s;
    std::string quoted = "\"";
    for (char c : s) {
        if (c == '"') quoted += "\"\"";
        else quoted.push_back(c);
    }
    quoted.push_back('"');
    return quoted;
}

std::string csv_quote_field(const std::string& field) {
    if (field.find_first_of(",\"\r\n") == std::string::npos) return field;
    std::string quoted = "\"";
    for (char c : field) {
        if (c == '"') quoted += "\"\"";
        else quoted.push_back(c);
    }
    quoted.push_back('"');
    return quoted;
}

std::vector<std::string> split_csv_line(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool in_q = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '"') {
            if (in_q && i + 1 < line.size() && line[i + 1] == '"') {
                cur.push_back('"');
                ++i;
            } else {
                in_q = !in_q;
            }
            continue;
        }
        if (c == ',' && !in_q) {
            out.push_back(cur);
            cur.clear();
            continue;
        }
        cur.push_back(c);
    }
    out.push_back(cur);
    return out;
}

CsvTable parse_csv_table(const std::string& data, size_t max_cols, size_t max_data_rows) {
    CsvTable table;
    if (max_cols == 0) max_cols = 1;
    std::vector<std::vector<std::string>> records;
    std::vector<std::string> fields;
    std::string cur;
    bool in_q = false;
    bool touched = false;

    auto end_field = [&]() {
        if (fields.size() < max_cols) {
            fields.push_back(cur);
        } else if (!cur.empty() || touched) {
            table.truncated = true;
        }
        cur.clear();
    };
    // from_break keeps a blank line as an empty row. EOF does not, so a trailing
    // newline does not invent an extra record.
    auto end_record = [&](bool from_break) {
        end_field();
        const bool blank = fields.size() == 1 && fields[0].empty() && !touched;
        if (from_break || !blank) {
            if (records.size() >= 1 + max_data_rows) {
                table.truncated = true;
            } else {
                records.push_back(std::move(fields));
            }
        }
        fields.clear();
        touched = false;
    };

    for (size_t i = 0; i < data.size(); ++i) {
        const char c = data[i];
        if (in_q) {
            touched = true;
            if (c == '"') {
                if (i + 1 < data.size() && data[i + 1] == '"') {
                    cur.push_back('"');
                    ++i;
                } else {
                    in_q = false;
                }
            } else {
                cur.push_back(c);
            }
            continue;
        }
        if (c == '"') {
            in_q = true;
            touched = true;
            continue;
        }
        if (c == ',') {
            touched = true;
            end_field();
            continue;
        }
        if (c == '\n' || c == '\r') {
            if (c == '\r' && i + 1 < data.size() && data[i + 1] == '\n') ++i;
            end_record(true);
            continue;
        }
        touched = true;
        cur.push_back(c);
    }
    if (touched || !cur.empty() || !fields.empty()) end_record(false);

    if (records.empty()) return table;

    size_t width = 0;
    for (const auto& rec : records) {
        if (rec.size() > width) width = rec.size();
    }
    if (width > max_cols) {
        width = max_cols;
        table.truncated = true;
    }
    if (width == 0) width = 1;

    table.header = records[0];
    pad_width(table.header, width);
    if (table.header.size() > width) table.header.resize(width);
    for (size_t i = 1; i < records.size(); ++i) {
        auto row = std::move(records[i]);
        pad_width(row, width);
        if (row.size() > width) row.resize(width);
        table.rows.push_back(std::move(row));
    }
    return table;
}

std::string write_csv_table(const std::vector<std::string>& header,
                            const std::vector<std::vector<std::string>>& rows) {
    std::string out;
    auto write_row = [&](const std::vector<std::string>& row) {
        for (size_t i = 0; i < row.size(); ++i) {
            if (i) out.push_back(',');
            out += csv_quote_field(row[i]);
        }
        out.push_back('\n');
    };
    if (!header.empty()) write_row(header);
    for (const auto& row : rows) write_row(row);
    return out;
}

} // namespace tools
