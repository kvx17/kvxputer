#pragma once

#include <string>
#include <vector>

namespace tools {

// Wardrive writer. Newlines become spaces. A field that contains a comma or a
// quote is returned already wrapped in quotes. Callers that always add their
// own quotes (the WiGLE row) rely on the unquoted path for plain SSIDs.
std::string csv_escape(std::string s);

// One physical line. Quotes and doubled quotes. Does not treat a newline as a
// row break — GPS hands it a line with the break already stripped.
std::vector<std::string> split_csv_line(const std::string& line);

// RFC-style field for the sheet writer. Commas, quotes, and newlines stay
// inside the field and force quoting. A plain field is returned as-is.
std::string csv_quote_field(const std::string& field);

struct CsvTable {
    std::vector<std::string> header;
    std::vector<std::vector<std::string>> rows;
    bool truncated{false};
};

// Whole buffer. A quoted field may contain commas and newlines. CRLF and LF
// break rows only outside quotes. The first record is the header. Ragged rows
// are padded to the widest kept row. max_cols / max_data_rows drop the rest
// and set truncated. An empty buffer yields an empty header and no rows.
CsvTable parse_csv_table(const std::string& data, size_t max_cols, size_t max_data_rows);

// Header first, then data rows, current order. Uses csv_quote_field.
std::string write_csv_table(const std::vector<std::string>& header,
                            const std::vector<std::vector<std::string>>& rows);

} // namespace tools
