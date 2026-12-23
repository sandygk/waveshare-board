#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// The launcher's folders and its key navigation, pure code (host tested in test/host/test_launcher.cpp).
// main/launcher_folders.cpp draws them in LVGL over Brookesia's launcher and feeds this the keys and touches.
//
// The launcher shows three folders, Clocks, Games and Tools, each holding the apps of LAUNCHER_APPS that belong
// there, in LAUNCHER_APPS order (an empty folder is left out). A highlight marks one tile at a time.
//   On the launcher: First and Last move the highlight to the previous and next folder (wrapping round), a short
//                    Middle press opens the highlighted folder. A tap on a folder opens it.
//   In a folder:     First and Last move through its apps; Last on its last app or First on its first leaves the
//                    folder with the highlight back on its tile (no wrap). A short Middle press opens the
//                    highlighted app, a tap opens the app tapped. A tap outside the folder's panel, or the swipe up
//                    from the bottom edge (Brookesia's home gesture, how every app is left), closes it. A folder
//                    of more than one page turns its pages with a swipe left or right.
// The highlight (the ring and the grown icon) is hidden at start and whenever the launcher shows again. A key press
// (key_prev, key_next, key_select) while it is hidden only shows it, on the first tile of the screen it is on. While it shows, the keys act as
// above and each press restarts a HIGHLIGHT_MS timer; tick() hides it at once when the timer runs out. Touch acts as
// before and neither shows the highlight nor restarts the timer.
// Middle acts on a short press only (released within 0.7 s): holding the power key powers the board off.
namespace launcher {

enum class Group : uint8_t { CLOCKS, GAMES, TOOLS };
constexpr int GROUP_COUNT = 3;

inline const char *group_name(Group g)
{
    switch (g) {
    case Group::CLOCKS:
        return "Clocks";
    case Group::GAMES:
        return "Games";
    default:
        return "Tools";
    }
}

// Where an app goes, by its registry name (LAUNCHER_APPS). Photos is Album Clock and Aerials is Aerials Clock (their
// launcher labels). A new clock face or game is added to its list here; any other app goes to Tools.
inline Group group_of(const char *registry_name)
{
    static const char *const CLOCKS[] = {"Photos", "Aerials", "Timer"};
    static const char *const GAMES[] = {"Poker", "Orbit Duet", "4 in a Row"};
    for (const char *name : CLOCKS) {
        if (strcmp(registry_name, name) == 0) {
            return Group::CLOCKS;
        }
    }
    for (const char *name : GAMES) {
        if (strcmp(registry_name, name) == 0) {
            return Group::GAMES;
        }
    }
    return Group::TOOLS;
}

struct Folder {
    Group group = Group::TOOLS;
    std::vector<int> apps;  // indexes into the app list make_folders was given
};

// The folders for the apps on the launcher, in the order Clocks, Games, Tools.
inline std::vector<Folder> make_folders(const std::vector<std::string> &apps)
{
    std::vector<Folder> folders;
    for (int g = 0; g < GROUP_COUNT; g++) {
        Folder f;
        f.group = (Group)g;
        for (int i = 0; i < (int)apps.size(); i++) {
            if (group_of(apps[i].c_str()) == f.group) {
                f.apps.push_back(i);
            }
        }
        if (!f.apps.empty()) {
            folders.push_back(f);
        }
    }
    return folders;
}

enum class Act : uint8_t {
    NONE,
    MOVE,          // the highlight moved (on the launcher or in the open folder)
    OPEN_FOLDER,   // folder() opened, the highlight on its first app (a key) or the app tapped
    CLOSE_FOLDER,  // the folder closed, the highlight on its tile
    LAUNCH,        // open the app: Result::app
};

struct Result {
    Act act = Act::NONE;
    int app = -1;  // LAUNCH: the index into the app list
};

class Nav {
public:
    void set(const std::vector<Folder> &folders)
    {
        _folders = folders;
        _home = 0;
        _open = -1;
        _sel = 0;
        _lit = false;
    }

    static constexpr uint32_t HIGHLIGHT_MS = 4000;

    // Whether the highlight shows.
    bool lit() const
    {
        return _lit;
    }

    // Hides the highlight (the launcher shows again after an app).
    void hide()
    {
        _lit = false;
    }

    // Hides the highlight 4 s after the last key press. True when it just went away (redraw).
    bool tick(uint32_t now)
    {
        if (_lit && (uint32_t)(now - _lit_at) >= HIGHLIGHT_MS) {
            _lit = false;
            return true;
        }
        return false;
    }

    // The key versions of prev, next and select, with the tiles to a page of the view: hidden, a press only shows the
    // highlight (act MOVE) on the first tile of the page it is on, and nothing opens or moves further.
    Result key_prev(uint32_t now, int per_page)
    {
        return key(now, 0, per_page);
    }

    Result key_next(uint32_t now, int per_page)
    {
        return key(now, 1, per_page);
    }

    Result key_select(uint32_t now, int per_page)
    {
        return key(now, 2, per_page);
    }

    int folder_count() const
    {
        return (int)_folders.size();
    }

    const Folder &folder_at(int i) const
    {
        return _folders[i];
    }

    bool in_folder() const
    {
        return _open >= 0;
    }

    // The open folder, or -1.
    int open_folder() const
    {
        return _open;
    }

    // The highlighted folder tile on the launcher (also the open folder's tile).
    int home_selection() const
    {
        return _home;
    }

    // The highlighted app's place in the open folder.
    int folder_selection() const
    {
        return _sel;
    }

    // The highlighted app's index into the app list, or -1 on the launcher.
    int selected_app() const
    {
        return in_folder() ? _folders[_open].apps[_sel] : -1;
    }

    // The page the highlight is on, with per_page tiles to a page (on the launcher or in the open folder).
    int page(int per_page) const
    {
        return ((per_page > 0) ? (in_folder() ? _sel : _home) / per_page : 0);
    }

    // Last.
    Result next()
    {
        if (_folders.empty()) {
            return {};
        }
        if (!in_folder()) {
            _home = (_home + 1) % (int)_folders.size();
            return {Act::MOVE, -1};
        }
        if (_sel + 1 >= (int)_folders[_open].apps.size()) {
            return close();
        }
        _sel++;
        return {Act::MOVE, -1};
    }

    // First.
    Result prev()
    {
        if (_folders.empty()) {
            return {};
        }
        if (!in_folder()) {
            _home = (_home + (int)_folders.size() - 1) % (int)_folders.size();
            return {Act::MOVE, -1};
        }
        if (_sel == 0) {
            return close();
        }
        _sel--;
        return {Act::MOVE, -1};
    }

    // A short Middle press.
    Result select()
    {
        if (_folders.empty()) {
            return {};
        }
        if (!in_folder()) {
            return open(_home, 0);
        }
        return {Act::LAUNCH, selected_app()};
    }

    // A tap outside the open folder's panel, or the home swipe.
    Result back()
    {
        return in_folder() ? close() : Result{};
    }

    // A tap on folder tile i (on the launcher).
    Result tap_folder(int i)
    {
        if (in_folder() || (i < 0) || (i >= (int)_folders.size())) {
            return {};
        }
        return open(i, 0);
    }

    // A tap on the app at place i of the open folder: the highlight goes there and the app opens.
    Result tap_app(int i)
    {
        if (!in_folder() || (i < 0) || (i >= (int)_folders[_open].apps.size())) {
            return {};
        }
        _sel = i;
        return {Act::LAUNCH, selected_app()};
    }

    // A swipe left (dir 1) or right (dir -1) in an open folder of more than one page: the highlight goes to the
    // first app of the next or previous page, stopping at the ends.
    Result page_turn(int dir, int per_page)
    {
        if (!in_folder() || (per_page <= 0)) {
            return {};
        }
        int count = (int)_folders[_open].apps.size();
        int pages = (count + per_page - 1) / per_page;
        int to = _sel / per_page + ((dir > 0) ? 1 : -1);
        if ((to < 0) || (to >= pages)) {
            return {};
        }
        _sel = to * per_page;
        return {Act::MOVE, -1};
    }

private:
    Result key(uint32_t now, int which, int per_page)
    {
        if (_folders.empty()) {
            return {};
        }
        _lit_at = now;
        if (!_lit) {
            _lit = true;
            if (per_page > 0) {
                int &at = in_folder() ? _sel : _home;
                at = at / per_page * per_page;
            }
            return {Act::MOVE, -1};
        }
        return (which == 0) ? prev() : (which == 1) ? next() : select();
    }

    Result open(int folder, int sel)
    {
        _home = folder;
        _open = folder;
        _sel = sel;
        return {Act::OPEN_FOLDER, -1};
    }

    Result close()
    {
        _home = _open;
        _open = -1;
        _sel = 0;
        return {Act::CLOSE_FOLDER, -1};
    }

    std::vector<Folder> _folders;
    int _home = 0;
    int _open = -1;
    int _sel = 0;
    bool _lit = false;
    uint32_t _lit_at = 0;
};

/* ---------- keys ---------- */

struct KeyActs {
    bool prev = false;    // First went down
    bool next = false;    // Last went down
    bool select = false;  // Middle released within LONG_MS
};

// The three keys on the launcher, from screen_idle's debounced levels (First, Middle, Last). First and Last act as
// they go down, once per press (no repeat, so a held key never runs out of a folder). Middle acts on its release,
// and only after a press shorter than LONG_MS. After reset (each time the launcher comes back) a key that is still
// down does nothing until it has been up, so the release of a press made in an app never acts here.
class Keys {
public:
    static constexpr uint32_t LONG_MS = 700;

    void reset()
    {
        for (bool &d : _down) {
            d = true;
        }
        _mid = false;
    }

    KeyActs update(const bool down[3], uint32_t now)
    {
        KeyActs a;
        if (down[0] && !_down[0]) {
            a.prev = true;
        }
        if (down[2] && !_down[2]) {
            a.next = true;
        }
        if (down[1] && !_down[1]) {
            _mid = true;
            _mid_since = now;
        } else if (!down[1] && _down[1] && _mid) {
            _mid = false;
            a.select = (uint32_t)(now - _mid_since) < LONG_MS;
        }
        for (int i = 0; i < 3; i++) {
            _down[i] = down[i];
        }
        return a;
    }

private:
    bool _down[3] = {true, true, true};
    bool _mid = false;
    uint32_t _mid_since = 0;
};

} // namespace launcher
