// INI file that can be edited and saved back without losing anything the user wrote.
//
// Format (kept deliberately simple, so that polypi.ini can be edited by hand from any PC):
//   ; comment            # comment          (whole-line comments only)
//   [section]
//   key = value          value may be "quoted" to keep leading/trailing spaces
// Section and key names are case-insensitive. Keys before the first section live in section "".
// A repeated key: the last one wins on read and is the one rewritten by set().
//
// The file is kept as a list of its lines: set() rewrites only the value of one line (or inserts a
// line at the end of the section), so comments, blank lines, ordering, unknown sections/keys and
// line endings (LF or CRLF: the file may have been edited on Windows) survive a save untouched.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace polypi
{

class IniFile
{
  public:
    // Parses text. Never fails: lines that are not understood are kept verbatim.
    void parse(std::string_view text);
    // Reads and parses a file. False if it cannot be read (the object is then empty).
    bool load(const std::string& path);
    // Serializes back to text with the original line endings.
    std::string toString() const;
    // Writes atomically (temporary file + rename). False on error.
    bool save(const std::string& path) const;

    std::optional<std::string> get(std::string_view section, std::string_view key) const;
    bool has(std::string_view section, std::string_view key) const { return get(section, key).has_value(); }

    // Sets a value, keeping the line in place; a new key goes after the last entry of its section, a
    // new section to the end of the file.
    void set(std::string_view section, std::string_view key, std::string_view value);
    // Removes every occurrence of the key. True if one existed.
    bool remove(std::string_view section, std::string_view key);

    std::vector<std::string> sections() const;
    std::vector<std::string> keys(std::string_view section) const;

    bool usesCrlf() const { return crlf; }

  private:
    enum class Kind
    {
        kOther, // blank, comment or not understood: kept as is
        kSection,
        kEntry
    };
    struct Line
    {
        Kind kind = Kind::kOther;
        std::string raw;     // text without the line ending
        std::string section; // section the line belongs to (for kSection: its own name)
        std::string key;     // kEntry: key as written
        std::string value;   // kEntry: unquoted value
    };

    static Line parseLine(std::string_view raw, const std::string& currentSection);
    static std::string formatValue(std::string_view value);
    int findEntry(std::string_view section, std::string_view key) const;

    std::vector<Line> lines;
    bool crlf = false;
    bool bom = false;
    bool finalNewline = true;
};

bool iequals(std::string_view a, std::string_view b);

} // namespace polypi
