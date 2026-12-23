#pragma once

#include <cctype>
#include <map>
#include <string>
#include <string_view>

namespace esp_brookesia::apps::aerials {

struct Caption {
    std::string title;
    std::string place;
};

// Reads aerials.tsv: one video per line, "file name<TAB>title<TAB>place". Calls fn(name, title, place) for
// each line, in file order, with views into text. Blank lines and lines starting with '#' are skipped, a
// missing place is empty and CR line ends are fine.
template <typename Fn>
void for_each_index_line(std::string_view text, Fn fn)
{
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        if (!line.empty() && (line.back() == '\r')) {
            line.remove_suffix(1);
        }
        if (line.empty() || (line.front() == '#')) {
            continue;
        }
        size_t t1 = line.find('\t');
        if ((t1 == std::string_view::npos) || (t1 == 0)) {
            continue;
        }
        std::string_view name = line.substr(0, t1);
        std::string_view rest = line.substr(t1 + 1);
        size_t t2 = rest.find('\t');
        std::string_view title = (t2 == std::string_view::npos) ? rest : rest.substr(0, t2);
        std::string_view place = (t2 == std::string_view::npos) ? std::string_view() : rest.substr(t2 + 1);
        size_t t3 = place.find('\t');
        if (t3 != std::string_view::npos) {
            place = place.substr(0, t3);
        }
        fn(name, title, place);
    }
}

// The index as a map from file name to caption; a later line for the same file wins.
inline std::map<std::string, Caption> parse_index(std::string_view text)
{
    std::map<std::string, Caption> out;
    for_each_index_line(text, [&](std::string_view name, std::string_view title, std::string_view place) {
        out[std::string(name)] = {std::string(title), std::string(place)};
    });
    return out;
}

// A title for a file with no index line: "apple-great-wall-china.mjpeg" becomes "Great Wall China". The
// first dash separated word is the source, so it is dropped when there are more words.
inline std::string title_from_name(std::string_view name)
{
    size_t dot = name.rfind('.');
    if (dot != std::string_view::npos) {
        name = name.substr(0, dot);
    }
    size_t dash = name.find('-');
    if ((dash != std::string_view::npos) && (dash + 1 < name.size())) {
        name = name.substr(dash + 1);
    }
    std::string out;
    bool word_start = true;
    for (char c : name) {
        if ((c == '-') || (c == '_') || (c == ' ')) {
            if (!out.empty() && (out.back() != ' ')) {
                out.push_back(' ');
            }
            word_start = true;
            continue;
        }
        out.push_back(word_start ? (char)toupper((unsigned char)c) : c);
        word_start = false;
    }
    while (!out.empty() && (out.back() == ' ')) {
        out.pop_back();
    }
    return out.empty() ? std::string(name) : out;
}

} // namespace esp_brookesia::apps::aerials
