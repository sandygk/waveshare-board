#pragma once

#include <cctype>
#include <string_view>

namespace esp_brookesia::apps::aerials {

struct CaptionLines {
    std::string_view title;
    std::string_view place;  // empty: no second line
};

inline std::string_view trim(std::string_view s)
{
    while (!s.empty() && isspace((unsigned char)s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && isspace((unsigned char)s.back())) {
        s.remove_suffix(1);
    }
    return s;
}

inline bool equals_ignore_case(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); i++) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) {
            return false;
        }
    }
    return true;
}

inline bool contains_ignore_case(std::string_view haystack, std::string_view needle)
{
    if (needle.size() > haystack.size()) {
        return false;
    }
    for (size_t i = 0; i + needle.size() <= haystack.size(); i++) {
        if (equals_ignore_case(haystack.substr(i, needle.size()), needle)) {
            return true;
        }
    }
    return false;
}

// Which caption lines to show, the same rule as Sandy's TV launcher (captionLines in VideoName.kt). With
// the trimmed title t and place l, in this order: no place, or a place of "ISS" or "Undersea", shows only
// t; t containing l shows only t ("China Paddy Field", "China"); l containing t shows only l as the title
// ("Caribbean", "Caribbean Day"); otherwise both. Equal strings hit the third rule.
inline CaptionLines caption_lines(std::string_view title, std::string_view place)
{
    std::string_view t = trim(title);
    std::string_view l = trim(place);
    if (l.empty() || equals_ignore_case(l, "ISS") || equals_ignore_case(l, "Undersea")) {
        return {t, {}};
    }
    if (contains_ignore_case(t, l)) {
        return {t, {}};
    }
    if (contains_ignore_case(l, t)) {
        return {l, {}};
    }
    return {t, l};
}

// The gap between the title and the place when both sit on one line.
constexpr int CAPTION_ONE_LINE_GAP = 12;
// In the corner layout (clock top right) a one line caption also keeps this far from the right margin, so
// it stays clear of the column the clock and date sit in.
constexpr int CAPTION_CORNER_RESERVE = 48;

// How wide one caption line may be: the screen less both side margins, and less the corner reserve when
// the clock sits in the corner.
inline int caption_max_width(int screen, int margin, bool corner_clock)
{
    return screen - 2 * margin - (corner_clock ? CAPTION_CORNER_RESERVE : 0);
}

// Whether the title and place, each measured in its own font, fit on one line with the gap between them.
// When they do not, the caption keeps two lines (title over place).
inline bool caption_fits_one_line(int title_w, int place_w, int max_w)
{
    return (place_w > 0) && (title_w + CAPTION_ONE_LINE_GAP + place_w <= max_w);
}

} // namespace esp_brookesia::apps::aerials
