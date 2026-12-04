#include "config/IniFile.h"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <unistd.h>

namespace polypi
{

namespace
{
std::string_view trim(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return s;
}
} // namespace

bool iequals(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
    {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

IniFile::Line IniFile::parseLine(std::string_view raw, const std::string& currentSection)
{
    Line line;
    line.raw = std::string(raw);
    line.section = currentSection;

    std::string_view s = trim(raw);
    if (s.empty() || s.front() == ';' || s.front() == '#')
        return line;

    if (s.front() == '[')
    {
        size_t close = s.find(']');
        if (close != std::string_view::npos)
        {
            line.kind = Kind::kSection;
            line.section = std::string(trim(s.substr(1, close - 1)));
        }
        return line;
    }

    size_t eq = s.find('=');
    if (eq == std::string_view::npos)
        return line;
    std::string_view key = trim(s.substr(0, eq));
    if (key.empty())
        return line;
    std::string_view value = trim(s.substr(eq + 1));
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
        value = value.substr(1, value.size() - 2);

    line.kind = Kind::kEntry;
    line.key = std::string(key);
    line.value = std::string(value);
    return line;
}

void IniFile::parse(std::string_view text)
{
    lines.clear();
    crlf = false;
    bom = false;
    finalNewline = true;

    if (text.substr(0, 3) == "\xEF\xBB\xBF")
    {
        bom = true;
        text.remove_prefix(3);
    }
    if (text.empty())
        return;

    crlf = text.find("\r\n") != std::string_view::npos;
    finalNewline = text.back() == '\n';

    std::string section;
    size_t pos = 0;
    while (pos < text.size())
    {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos)
            end = text.size();
        std::string_view raw = text.substr(pos, end - pos);
        if (!raw.empty() && raw.back() == '\r')
            raw.remove_suffix(1);
        Line line = parseLine(raw, section);
        if (line.kind == Kind::kSection)
            section = line.section;
        lines.push_back(std::move(line));
        pos = end + 1;
    }
}

bool IniFile::load(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        parse({});
        return false;
    }
    std::stringstream buffer;
    buffer << in.rdbuf();
    parse(buffer.str());
    return true;
}

std::string IniFile::toString() const
{
    const char* eol = crlf ? "\r\n" : "\n";
    std::string out;
    if (bom)
        out += "\xEF\xBB\xBF";
    for (size_t i = 0; i < lines.size(); ++i)
    {
        out += lines[i].raw;
        if (i + 1 < lines.size() || finalNewline)
            out += eol;
    }
    return out;
}

bool IniFile::save(const std::string& path) const
{
    std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (f == nullptr)
        return false;
    std::string text = toString();
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = (std::fflush(f) == 0) && ok;
    if (ok)
        fsync(fileno(f)); // best effort: the file may sit on the FAT boot partition
    ok = (std::fclose(f) == 0) && ok;
    if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0)
    {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

int IniFile::findEntry(std::string_view section, std::string_view key) const
{
    for (int i = static_cast<int>(lines.size()) - 1; i >= 0; --i)
    {
        const Line& l = lines[i];
        if (l.kind == Kind::kEntry && iequals(l.section, section) && iequals(l.key, key))
            return i;
    }
    return -1;
}

std::optional<std::string> IniFile::get(std::string_view section, std::string_view key) const
{
    int i = findEntry(section, key);
    if (i < 0)
        return std::nullopt;
    return lines[i].value;
}

std::string IniFile::formatValue(std::string_view value)
{
    bool needsQuotes = !value.empty() && (std::isspace(static_cast<unsigned char>(value.front())) ||
                                          std::isspace(static_cast<unsigned char>(value.back())));
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
        needsQuotes = true; // would otherwise lose its quotes on the next read
    return needsQuotes ? "\"" + std::string(value) + "\"" : std::string(value);
}

void IniFile::set(std::string_view section, std::string_view key, std::string_view value)
{
    int i = findEntry(section, key);
    if (i >= 0)
    {
        Line& l = lines[i];
        // Keep the indentation and the "key =" part exactly as written; replace only the value.
        size_t eq = l.raw.find('=');
        size_t valueStart = eq + 1;
        while (valueStart < l.raw.size() && (l.raw[valueStart] == ' ' || l.raw[valueStart] == '\t'))
            ++valueStart;
        std::string prefix = l.raw.substr(0, valueStart);
        // "key =" with no value yet: follow the spacing used before the '='.
        if (valueStart == l.raw.size() && valueStart == eq + 1 && eq > 0 && l.raw[eq - 1] == ' ')
            prefix += ' ';
        l.raw = prefix + formatValue(value);
        l.value = std::string(value);
        return;
    }

    Line entry;
    entry.kind = Kind::kEntry;
    entry.section = std::string(section);
    entry.key = std::string(key);
    entry.value = std::string(value);
    entry.raw = std::string(key) + " = " + formatValue(value);

    // Insert after the last entry/header of the section (before its trailing blanks and comments,
    // which usually belong to the next section).
    int insertAfter = -1;
    for (int j = 0; j < static_cast<int>(lines.size()); ++j)
    {
        const Line& l = lines[j];
        if (l.kind != Kind::kOther && iequals(l.section, section))
            insertAfter = j;
    }
    if (insertAfter >= 0 || section.empty())
    {
        entry.section = insertAfter >= 0 ? lines[insertAfter].section : std::string();
        // (a new top-level key, with no other top-level key yet, goes to the very first line)
        lines.insert(lines.begin() + (insertAfter + 1), std::move(entry));
        return;
    }

    if (!lines.empty() && !trim(lines.back().raw).empty())
    {
        Line blank;
        blank.section = lines.back().section;
        lines.push_back(blank);
    }
    Line header;
    header.kind = Kind::kSection;
    header.section = std::string(section);
    header.raw = "[" + std::string(section) + "]";
    lines.push_back(std::move(header));
    lines.push_back(std::move(entry));
    finalNewline = true;
}

bool IniFile::remove(std::string_view section, std::string_view key)
{
    bool removed = false;
    for (int i; (i = findEntry(section, key)) >= 0;)
    {
        lines.erase(lines.begin() + i);
        removed = true;
    }
    return removed;
}

std::vector<std::string> IniFile::sections() const
{
    std::vector<std::string> out;
    for (const Line& l : lines)
    {
        if (l.kind == Kind::kOther)
            continue;
        bool known = false;
        for (const std::string& s : out)
            known = known || iequals(s, l.section);
        if (!known)
            out.push_back(l.section);
    }
    return out;
}

std::vector<std::string> IniFile::keys(std::string_view section) const
{
    std::vector<std::string> out;
    for (const Line& l : lines)
    {
        if (l.kind != Kind::kEntry || !iequals(l.section, section))
            continue;
        bool known = false;
        for (const std::string& k : out)
            known = known || iequals(k, l.key);
        if (!known)
            out.push_back(l.key);
    }
    return out;
}

} // namespace polypi
