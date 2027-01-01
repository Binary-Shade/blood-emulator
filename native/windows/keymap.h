// Turns PC keys into touches. One text file per game, chosen by the Android app in front.
// The file format is described in keymaps/README.txt.
struct Keymap {
    using Clock = std::chrono::steady_clock;
    enum Kind { Tap, DoubleTap, Swipe, Stick, Back, Look };
    struct Binding {
        Kind kind;
        std::array<UINT, 4> keys{}; // Stick: up, left, down, right
        double x = 50, y = 55, dx = 0, dy = 0; // Percent. dx and dy are percent of the height. Look: dx is the speed.
    };
    struct Profile {
        std::string name;
        std::set<std::string> apps;
        std::vector<Binding> bindings;
    };
    struct Step {
        bool down;
        double x, y, dx, dy;
        int wait; // Milliseconds until the next step
    };
    static constexpr Q gestureId = 1000, holdId = 1001, lookId = 1100;
    std::filesystem::path folder;
    std::vector<Profile> profiles;
    std::string app, error;
    bool enabled = true;
    int active = -1;
    std::set<UINT> held;    // Mapped keys that are down
    bool aiming = false;    // The mouse moves the view instead of the pointer
    double lookX = 0, lookY = 0; // Pixels from the start of the drag
    Clock::time_point lookMoved{};
    std::deque<Step> steps; // Swipes and double taps run one after another
    Clock::time_point next{}, checked{};
    std::map<std::filesystem::path, std::filesystem::file_time_type> stamps;

    static UINT keyOf(const std::string &name) {
        static const std::map<std::string, UINT> names = {
            {"Space", VK_SPACE}, {"Enter", VK_RETURN}, {"Escape", VK_ESCAPE}, {"Tab", VK_TAB},
            {"Shift", VK_SHIFT}, {"Ctrl", VK_CONTROL}, {"Alt", VK_MENU},      {"Left", VK_LEFT},
            {"Right", VK_RIGHT}, {"Up", VK_UP},        {"Down", VK_DOWN},
            {"MouseLeft", VK_LBUTTON}, {"MouseRight", VK_RBUTTON}, {"MouseMiddle", VK_MBUTTON}};
        if (name.size() == 1) {
            char c = name[0];
            if (c >= 'a' && c <= 'z')
                c = char(c - 32);
            if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
                return UINT(c);
        }
        if (name.size() > 1 && name.size() < 4 && name[0] == 'F' && name[1] > '0' && name[1] <= '9') {
            int n = atoi(name.c_str() + 1);
            if (n >= 1 && n <= 12 && n != 9 && n != 11) // F9 and F11 belong to the emulator
                return UINT(VK_F1 + n - 1);
        }
        auto it = names.find(name);
        require(it != names.end(), ("unknown key " + name).c_str());
        return it->second;
    }
    static Profile parse(std::istream &file) {
        Profile profile;
        std::set<UINT> used;
        std::string line;
        for (int number = 1; std::getline(file, line); ++number) {
            if (number == 1 && line.compare(0, 3, "\xef\xbb\xbf") == 0)
                line.erase(0, 3);
            std::istringstream in(line);
            std::string word, text;
            if (!(in >> word) || word[0] == '#')
                continue;
            try {
                auto key = [&] {
                    require(bool(in >> text), "a key is missing");
                    UINT code = keyOf(text);
                    require(used.insert(code).second, ("key used twice: " + text).c_str());
                    return code;
                };
                auto percent = [&](double &value) {
                    require(bool(in >> value) && value >= 0 && value <= 100, "a position from 0 to 100 is missing");
                };
                Binding b{};
                if (word == "name") {
                    std::getline(in >> std::ws, profile.name);
                    while (!profile.name.empty() && profile.name.back() == '\r')
                        profile.name.pop_back();
                    continue;
                } else if (word == "app") {
                    require(bool(in >> text), "the app name is missing");
                    profile.apps.insert(text);
                    continue;
                } else if (word == "swipe") {
                    b.kind = Swipe;
                    b.keys[0] = key();
                    require(bool(in >> text), "a direction is missing");
                    require(text == "left" || text == "right" || text == "up" || text == "down",
                            "the direction must be left, right, up or down");
                    b.dx = text == "left" ? -18 : text == "right" ? 18 : 0;
                    b.dy = text == "up" ? -18 : text == "down" ? 18 : 0;
                    if (!(in >> std::ws).eof()) {
                        percent(b.x);
                        percent(b.y);
                    }
                } else if (word == "tap" || word == "doubletap") {
                    b.kind = word == "tap" ? Tap : DoubleTap;
                    b.keys[0] = key();
                    percent(b.x);
                    percent(b.y);
                } else if (word == "stick") {
                    b.kind = Stick;
                    for (auto &k : b.keys)
                        k = key();
                    percent(b.x);
                    percent(b.y);
                    percent(b.dx);
                } else if (word == "look") {
                    b.kind = Look;
                    b.keys[0] = key();
                    percent(b.x);
                    percent(b.y);
                    b.dx = 1;
                    if (!(in >> std::ws).eof())
                        require(bool(in >> b.dx) && b.dx >= 0.05 && b.dx <= 20, "the speed must be 0.05 to 20");
                    for (auto &other : profile.bindings)
                        require(other.kind != Look, "only one look line is possible");
                } else if (word == "back") {
                    b.kind = Back;
                    b.keys[0] = key();
                } else
                    throw std::runtime_error("unknown word " + word);
                require(!(in >> text), "too much on this line");
                profile.bindings.push_back(b);
            } catch (const std::exception &e) {
                throw std::runtime_error("line " + std::to_string(number) + ": " + e.what());
            }
        }
        return profile;
    }
    // Reads the folder again when a file changed. A file with a mistake is skipped and named in the title.
    bool reload() {
        std::map<std::filesystem::path, std::filesystem::file_time_type> now;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
            if (it->path().extension() == ".txt" && it->path().filename() != "README.txt")
                now[it->path()] = it->last_write_time(ec);
        if (now == stamps)
            return false;
        stamps = now;
        profiles.clear();
        error.clear();
        for (auto &found : now) {
            try {
                std::ifstream file(found.first);
                profiles.push_back(parse(file));
            } catch (const std::exception &e) {
                error = found.first.filename().u8string() + " " + e.what();
            }
        }
        return true;
    }
    void choose() {
        active = -1;
        for (size_t i = 0; enabled && i < profiles.size(); ++i)
            if (profiles[i].apps.count(app))
                active = int(i);
    }
    void clear(Input &input) {
        for (size_t i = 0; i < 64; ++i)
            input.touch(holdId + i, false, 0, 0);
        input.touch(gestureId, false, 0, 0);
        input.touch(lookId, false, 0, 0);
        aiming = false;
        input.key(158, false);
        held.clear();
        steps.clear();
    }
    std::string title() const {
        if (!error.empty())
            return "Key file error: " + error;
        if (!enabled)
            return "Keys off (F9)";
        return active < 0 ? "" : "Keys: " + profiles[active].name + (aiming ? " - mouse aiming" : "") + " (F9 off)";
    }
    static void place(Input &input, Q id, double x, double y, double dx, double dy) {
        double px = (x * input.width + dx * input.height) / 100, py = (y + dy) * input.height / 100;
        input.touch(id, true, U(std::clamp(px, 0., input.width - 1.)), U(std::clamp(py, 0., input.height - 1.)));
    }
    void stick(const Binding &b, Q id, Input &input) {
        double dx = double(held.count(b.keys[3])) - double(held.count(b.keys[1]));
        double dy = double(held.count(b.keys[2])) - double(held.count(b.keys[0]));
        if (!dx && !dy) {
            input.touch(id, false, 0, 0);
            return;
        }
        double scale = b.dx / std::sqrt(dx * dx + dy * dy);
        if (std::find(input.contacts.begin(), input.contacts.end(), id) == input.contacts.end())
            place(input, id, b.x, b.y, 0, 0); // Games measure the stick from where the finger lands
        place(input, id, b.x, b.y, dx * scale, dy * scale);
    }
    // Returns true when the key belongs to the mapping and must not reach Android as a key.
    bool key(UINT code, bool down, Input &input, Clock::time_point now) {
        if (active < 0)
            return false;
        auto &list = profiles[active].bindings;
        for (size_t i = 0; i < list.size(); ++i) {
            auto &b = list[i];
            size_t count = b.kind == Stick ? 4 : 1;
            if (std::find(b.keys.begin(), b.keys.begin() + count, code) == b.keys.begin() + count)
                continue;
            if (down ? !held.insert(code).second : !held.erase(code))
                return true; // Auto repeat, or pressed before the mapping was on
            switch (b.kind) {
            case Tap:
                if (down)
                    place(input, holdId + i, b.x, b.y, 0, 0);
                else
                    input.touch(holdId + i, false, 0, 0);
                break;
            case Stick:
                stick(b, holdId + i, input);
                break;
            case Back:
                input.key(158, down);
                break;
            case Look:
                if (down) {
                    aiming = !aiming;
                    input.touch(lookId, false, 0, 0);
                    if (!aiming)
                        for (UINT button : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON})
                            if (held.count(button))
                                key(button, false, input, now);
                }
                break;
            case Swipe:
                if (down && steps.size() < 24) {
                    for (int n = 0; n < 5; ++n)
                        steps.push_back({true, b.x, b.y, b.dx * n / 4, b.dy * n / 4, 8});
                    steps.push_back({false, 0, 0, 0, 0, 8});
                }
                break;
            case DoubleTap:
                if (down && steps.size() < 24)
                    for (int n = 0; n < 2; ++n) {
                        steps.push_back({true, b.x, b.y, 0, 0, 24});
                        steps.push_back({false, 0, 0, 0, 0, 48});
                    }
                break;
            }
            tick(input, now);
            return true;
        }
        return false;
    }
    // Mouse movement while aiming: a finger drags across the view and starts again near the edge.
    void look(int dx, int dy, Input &input, Clock::time_point now) {
        if (!aiming || active < 0 || (!dx && !dy))
            return;
        for (auto &b : profiles[active].bindings) {
            if (b.kind != Look)
                continue;
            double cx = b.x * input.width / 100, cy = b.y * input.height / 100;
            auto inside = [&](double x, double y) {
                return std::abs(x) < 0.2 * input.width && std::abs(y) < 0.3 * input.height && cx + x >= 1 &&
                       cy + y >= 1 && cx + x < input.width - 1. && cy + y < input.height - 1.;
            };
            double mx = std::clamp(dx * b.dx, -0.15 * input.width, 0.15 * input.width),
                   my = std::clamp(dy * b.dx, -0.25 * input.height, 0.25 * input.height);
            bool touching =
                std::find(input.contacts.begin(), input.contacts.end(), lookId) != input.contacts.end();
            if (!touching || !inside(lookX + mx, lookY + my)) {
                input.touch(lookId, false, 0, 0);
                lookX = lookY = 0;
                input.touch(lookId, true, U(cx), U(cy));
            }
            lookX += mx;
            lookY += my;
            input.touch(lookId, true, U(std::clamp(cx + lookX, 0., input.width - 1.)),
                        U(std::clamp(cy + lookY, 0., input.height - 1.)));
            lookMoved = now;
        }
    }
    void tick(Input &input, Clock::time_point now) {
        if (aiming && now - lookMoved > std::chrono::milliseconds(250))
            input.touch(lookId, false, 0, 0);
        if (steps.empty() || now < next)
            return;
        auto s = steps.front();
        steps.pop_front();
        if (s.down)
            place(input, gestureId, s.x, s.y, s.dx, s.dy);
        else
            input.touch(gestureId, false, 0, 0);
        next = now + std::chrono::milliseconds(s.wait);
    }
    // Called from the window loop. Returns true when the title may have changed.
    bool update(Input &input, const std::string *front, Clock::time_point now) {
        bool changed = false;
        if (now - checked >= std::chrono::seconds(1)) {
            checked = now;
            changed = reload();
        }
        if (front && *front != app) {
            app = *front;
            changed = true;
        }
        if (changed) {
            clear(input);
            choose();
        }
        tick(input, now);
        return changed;
    }
    void toggle(Input &input) {
        enabled = !enabled;
        clear(input);
        choose();
    }
};
// Finds the app in front in Android's log: "input_focus: [Focus entering 6046a0d com.app/com.app.Main,reason=..."
struct FocusWatch {
    std::string line, app;
    void feed(const B *data, size_t size) {
        for (size_t i = 0; i < size; ++i) {
            if (data[i] != '\n') {
                if (line.size() < 400)
                    line.push_back(char(data[i]));
                continue;
            }
            static const std::string mark = "input_focus: [Focus entering ";
            auto at = line.find(mark);
            if (at != line.npos) {
                auto begin = line.find(' ', at + mark.size());
                auto end = begin == line.npos ? begin : line.find_first_of("/,", begin);
                if (end != line.npos)
                    app = line.substr(begin + 1, end - begin - 1);
            }
            line.clear();
        }
    }
};
