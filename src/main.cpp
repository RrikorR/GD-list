#include <Geode/Geode.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/utils/async.hpp>

#include <algorithm>
#include <cctype>

using namespace geode::prelude;

// ---------- data ----------
struct Entry { int id = 0; int pos = 0; int status = 0; std::string name; };
struct List { std::string name; std::vector<Entry> levels; };

static std::vector<List> g_lists;
static std::vector<Entry> g_catalog;
static int g_current = 0;
static bool g_hardFirst = true;
static bool g_loaded = false;

static constexpr char const* STATUS[] = {"WANT", "PLAYING", "DONE"};
static constexpr int TAB_ALL = 3;
static constexpr int TAB_SETTINGS = 4;
static constexpr int PER_PAGE = 50;

static matjson::Value toJson(Entry const& e) {
    auto v = matjson::Value::object();
    v["id"] = e.id;
    v["pos"] = e.pos;
    v["status"] = e.status;
    v["name"] = e.name;
    return v;
}

static Entry fromJson(matjson::Value const& v) {
    Entry e;
    e.id = static_cast<int>(v["id"].asInt().unwrapOr(0));
    e.pos = static_cast<int>(v["pos"].asInt().unwrapOr(0));
    e.status = std::clamp(static_cast<int>(v["status"].asInt().unwrapOr(0)), 0, 2);
    e.name = v["name"].asString().unwrapOr("?");
    return e;
}

static void save() {
    auto lists = matjson::Value::array();
    for (auto const& l : g_lists) {
        auto levels = matjson::Value::array();
        for (auto const& e : l.levels) levels.push(toJson(e));
        auto v = matjson::Value::object();
        v["name"] = l.name;
        v["levels"] = levels;
        lists.push(v);
    }
    Mod::get()->setSavedValue("lists", lists);
    Mod::get()->setSavedValue<int64_t>("current", g_current);
    Mod::get()->setSavedValue<bool>("hard-first", g_hardFirst);
}

static void saveCatalog() {
    auto rows = matjson::Value::array();
    for (auto const& e : g_catalog) rows.push(toJson(e));
    Mod::get()->setSavedValue("catalog", rows);
}

static void load() {
    if (g_loaded) return;
    g_loaded = true;
    auto lists = Mod::get()->getSavedValue<matjson::Value>("lists", matjson::Value::array());
    for (auto const& v : lists) {
        List l;
        l.name = v["name"].asString().unwrapOr("List");
        for (auto const& e : v["levels"]) l.levels.push_back(fromJson(e));
        g_lists.push_back(l);
    }
    auto rows = Mod::get()->getSavedValue<matjson::Value>("catalog", matjson::Value::array());
    for (auto const& e : rows) g_catalog.push_back(fromJson(e));

    // first launch: the levels from the web app
    if (g_lists.empty()) {
        g_lists.push_back({"My levels", {
            {83570278, 1126, 0, "Totem"},
            {81753058, 951, 0, "Tron"},
            {113220284, 79, 0, "The Plunge"},
            {77114615, 1368, 2, "doradura"},
            {61079355, 1650, 2, "Acu"},
            {114784521, 1571, 2, "goober land"},
            {114933189, 1652, 2, "Through The Decay"},
        }});
    }
    g_current = std::clamp(
        static_cast<int>(Mod::get()->getSavedValue<int64_t>("current", 0)),
        0, static_cast<int>(g_lists.size()) - 1
    );
    g_hardFirst = Mod::get()->getSavedValue<bool>("hard-first", true);
}

static Entry* findEntry(int id) {
    for (auto& e : g_lists[g_current].levels) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

// ---------- look ----------
struct Theme { char const* name; ccColor3B color; };
static Theme const THEMES[] = {
    {"BLACK", {0, 0, 0}}, {"BLUE", {20, 45, 100}}, {"PURPLE", {60, 20, 90}},
    {"GREEN", {10, 70, 50}}, {"RED", {90, 15, 30}}, {"ORANGE", {115, 60, 0}},
};
static constexpr int THEME_COUNT = 6;

struct Look { int opacity = 65; int theme = 0; int scale = 100; int x = 0; int y = 0; bool anim = true; };
static Look g_look;

static int savedInt(char const* key, int fallback, int low, int high) {
    auto value = static_cast<int>(Mod::get()->getSavedValue<int64_t>(key, fallback));
    return std::clamp(value, low, high);
}

static void loadLook() {
    g_look.opacity = savedInt("ui-opacity", 65, 20, 100);
    g_look.theme = savedInt("ui-theme", 0, 0, THEME_COUNT - 1);
    g_look.scale = savedInt("ui-scale", 100, 70, 110);
    g_look.x = savedInt("ui-x", 0, -120, 120);
    g_look.y = savedInt("ui-y", 0, -60, 60);
    g_look.anim = Mod::get()->getSavedValue<bool>("ui-anim", true);
}

static void saveLook() {
    Mod::get()->setSavedValue<int64_t>("ui-opacity", g_look.opacity);
    Mod::get()->setSavedValue<int64_t>("ui-theme", g_look.theme);
    Mod::get()->setSavedValue<int64_t>("ui-scale", g_look.scale);
    Mod::get()->setSavedValue<int64_t>("ui-x", g_look.x);
    Mod::get()->setSavedValue<int64_t>("ui-y", g_look.y);
    Mod::get()->setSavedValue<bool>("ui-anim", g_look.anim);
}

// ---------- popup ----------
class JournalPopup : public geode::Popup {
protected:
    CCNode* m_content = nullptr;
    CCLabelBMFont* m_info = nullptr;
    TextInput* m_search = nullptr;
    int m_tab = 0;
    int m_page = 0;
    std::string m_query;
    async::TaskHolder<web::WebResponse> m_request;

    static constexpr float W = 440.f;
    static constexpr float H = 290.f;

    CCMenuItemSpriteExtra* button(
        CCMenu* menu, char const* text, float x, float y, float scale,
        char const* bg, geode::Function<void()> action
    ) {
        auto spr = ButtonSprite::create(text, "bigFont.fnt", bg, .8f);
        spr->setScale(scale);
        auto item = CCMenuItemExt::createSpriteExtra(
            spr, [action = std::move(action)](CCMenuItemSpriteExtra*) mutable { action(); }
        );
        item->setPosition({x, y});
        menu->addChild(item);
        return item;
    }

    CCMenu* menuOn(CCNode* parent) {
        auto menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        menu->setContentSize(parent->getContentSize());
        parent->addChild(menu, 5);
        return menu;
    }

    CCLabelBMFont* label(
        CCNode* parent, std::string const& text, float x, float y, float scale,
        float maxWidth, char const* font = "bigFont.fnt"
    ) {
        auto l = CCLabelBMFont::create(text.c_str(), font);
        l->limitLabelWidth(maxWidth, scale, .1f);
        l->setAnchorPoint({0.f, .5f});
        l->setPosition({x, y});
        parent->addChild(l);
        return l;
    }

    bool init() override {
        if (!Popup::init(W, H, "square02b_001.png")) return false;
        load();
        loadLook();
        this->setTitle("Demon Journal");

        m_content = CCNode::create();
        m_content->setContentSize({W, H});
        m_mainLayer->addChild(m_content);

        // rebuilt separately so the keyboard focus survives typing
        m_search = TextInput::create(130.f, "Search");
        m_search->setPosition({W - 85.f, H - 62.f});
        m_search->setScale(.8f);
        m_search->setCallback([this](std::string const& text) {
            m_query = string::toLower(text);
            m_page = 0;
            this->refresh(false);
        });
        m_mainLayer->addChild(m_search, 10);

        this->refresh(true);
        return true;
    }

    std::vector<Entry> visible() {
        auto const& source = m_tab == TAB_ALL ? g_catalog : g_lists[g_current].levels;
        std::vector<Entry> out;
        for (auto const& e : source) {
            if (m_tab != TAB_ALL && e.status != m_tab) continue;
            if (!m_query.empty() && string::toLower(e.name).find(m_query) == std::string::npos) continue;
            out.push_back(e);
        }
        std::stable_sort(out.begin(), out.end(), [this](Entry const& a, Entry const& b) {
            bool hard = m_tab == TAB_ALL || g_hardFirst;
            if (!a.pos || !b.pos) return a.pos > b.pos;
            return hard ? a.pos < b.pos : a.pos > b.pos;
        });
        return out;
    }

public:
    // transparency, colour, size and position of the window
    void applyLayout() {
        m_bgSprite->setColor(THEMES[g_look.theme].color);
        m_bgSprite->setOpacity(static_cast<GLubyte>(g_look.opacity * 255 / 100));
        auto win = CCDirector::get()->getWinSize();
        m_mainLayer->setScale(g_look.scale / 100.f);
        m_mainLayer->setPosition({win.width / 2 + g_look.x, win.height / 2 + g_look.y});
        this->stopAllActions();
        this->setOpacity(40);
    }

protected:
    void change() {
        g_look.opacity = std::clamp(g_look.opacity, 20, 100);
        g_look.scale = std::clamp(g_look.scale, 70, 110);
        g_look.x = std::clamp(g_look.x, -120, 120);
        g_look.y = std::clamp(g_look.y, -60, 60);
        g_look.theme = (g_look.theme + THEME_COUNT) % THEME_COUNT;
        saveLook();
        this->applyLayout();
        this->later();
    }

    void settings(CCMenu* menu) {
        auto text = [this](std::string const& value, float x, float y) {
            auto l = CCLabelBMFont::create(value.c_str(), "bigFont.fnt");
            l->limitLabelWidth(110.f, .45f, .1f);
            l->setPosition({x, y});
            m_content->addChild(l);
        };
        auto step = [this, menu](char const* caption, float x, float y, geode::Function<void()> action) {
            button(menu, caption, x, y, .55f, "GJ_button_04.png",
                [this, action = std::move(action)]() mutable { action(); this->change(); });
        };

        text("Opacity", 80.f, 222.f);
        step("-", 200.f, 222.f, [] { g_look.opacity -= 10; });
        text(fmt::format("{}%", g_look.opacity), 275.f, 222.f);
        step("+", 350.f, 222.f, [] { g_look.opacity += 10; });

        text("Color", 80.f, 184.f);
        step("<", 200.f, 184.f, [] { g_look.theme--; });
        text(THEMES[g_look.theme].name, 275.f, 184.f);
        step(">", 350.f, 184.f, [] { g_look.theme++; });

        text("Size", 80.f, 146.f);
        step("-", 200.f, 146.f, [] { g_look.scale -= 5; });
        text(fmt::format("{}%", g_look.scale), 275.f, 146.f);
        step("+", 350.f, 146.f, [] { g_look.scale += 5; });

        text("Move", 80.f, 108.f);
        step("LEFT", 175.f, 108.f, [] { g_look.x -= 15; });
        step("RIGHT", 240.f, 108.f, [] { g_look.x += 15; });
        step("UP", 305.f, 108.f, [] { g_look.y += 15; });
        step("DOWN", 365.f, 108.f, [] { g_look.y -= 15; });

        text("Animations", 80.f, 70.f);
        step(g_look.anim ? "ON" : "OFF", 275.f, 70.f, [] { g_look.anim = !g_look.anim; });

        step("RESET", W / 2, 28.f, [] { g_look = Look{}; });
    }

    // redraw on the next frame: never delete a button inside its own callback
    void later(bool animate = false) {
        Loader::get()->queueInMainThread([self = Ref(this), animate] {
            if (self->getParent()) self->refresh(animate);
        });
    }

    void refresh(bool animate) {
        m_content->removeAllChildren();
        auto menu = menuOn(m_content);

        bool inSettings = m_tab == TAB_SETTINGS;
        m_search->setVisible(!inSettings);
        m_search->setEnabled(!inSettings);
        button(menu, inSettings ? "BACK" : "SETTINGS", W - 52.f, H - 22.f, .42f, "GJ_button_04.png",
            [this, inSettings] { m_tab = inSettings ? 0 : TAB_SETTINGS; m_page = 0; this->later(true); });
        if (inSettings) {
            this->settings(menu);
            return;
        }

        // tabs
        char const* tabs[] = {"WANT", "PLAYING", "DONE", "FULL LIST"};
        for (int i = 0; i < 4; i++) {
            button(menu, tabs[i], 46.f + i * 71.f, H - 62.f, .48f,
                i == m_tab ? "GJ_button_02.png" : "GJ_button_04.png",
                [this, i] { m_tab = i; m_page = 0; this->later(true); });
        }

        auto rows = this->visible();
        int pages = std::max(1, (static_cast<int>(rows.size()) + PER_PAGE - 1) / PER_PAGE);
        m_page = std::clamp(m_page, 0, pages - 1);

        // list area
        float const listW = W - 30.f;
        float const listH = 150.f;
        float const rowH = 30.f;
        int first = m_page * PER_PAGE;
        int count = std::min(PER_PAGE, static_cast<int>(rows.size()) - first);

        auto scroll = ScrollLayer::create({listW, listH});
        scroll->setPosition({15.f, 62.f});
        float total = std::max(listH, count * rowH);
        scroll->m_contentLayer->setContentSize({listW, total});

        for (int i = 0; i < count; i++) {
            auto row = this->makeRow(rows[first + i], listW, rowH - 3.f);
            float y = total - (i + 1) * rowH;
            row->setPosition({0.f, y});
            scroll->m_contentLayer->addChild(row);
            if (animate && g_look.anim && i < 8) {
                row->setPositionX(-listW);
                row->runAction(CCSequence::create(
                    CCDelayTime::create(i * .04f),
                    CCEaseBackOut::create(CCMoveTo::create(.3f, {0.f, y})),
                    nullptr
                ));
            }
        }
        scroll->scrollToTop();
        m_content->addChild(scroll);

        if (count <= 0) {
            auto empty = CCLabelBMFont::create(
                m_tab == TAB_ALL ? "Press LOAD to get the list" : "Nothing here yet", "bigFont.fnt");
            empty->setScale(.45f);
            empty->setPosition({W / 2, 135.f});
            m_content->addChild(empty);
        }

        // bottom bar
        if (m_tab == TAB_ALL) {
            button(menu, "<", 35.f, 40.f, .6f, "GJ_button_01.png", [this] { m_page--; this->later(true); });
            auto page = CCLabelBMFont::create(fmt::format("{} / {}", m_page + 1, pages).c_str(), "goldFont.fnt");
            page->setScale(.55f);
            page->setPosition({95.f, 40.f});
            m_content->addChild(page);
            button(menu, ">", 155.f, 40.f, .6f, "GJ_button_01.png", [this] { m_page++; this->later(true); });
            button(menu, "LOAD", W - 55.f, 40.f, .65f, "GJ_button_01.png", [this] { this->download(); });
        } else {
            button(menu, g_hardFirst ? "HARDEST" : "EASIEST", 55.f, 40.f, .55f, "GJ_button_04.png", [this] {
                g_hardFirst = !g_hardFirst;
                save();
                this->later(true);
            });
        }

        // list switcher
        button(menu, "<", 125.f + (m_tab == TAB_ALL ? 80.f : 0.f), 15.f, .45f, "GJ_button_04.png", [this] { this->switchList(-1); });
        auto name = CCLabelBMFont::create(g_lists[g_current].name.c_str(), "goldFont.fnt");
        name->limitLabelWidth(110.f, .55f, .1f);
        name->setPosition({195.f + (m_tab == TAB_ALL ? 80.f : 0.f), 15.f});
        m_content->addChild(name);
        button(menu, ">", 265.f + (m_tab == TAB_ALL ? 80.f : 0.f), 15.f, .45f, "GJ_button_04.png", [this] { this->switchList(1); });

        if (m_tab != TAB_ALL) {
            button(menu, "NEW LIST", W - 55.f, 15.f, .45f, "GJ_button_01.png", [this] {
                g_lists.push_back({fmt::format("List {}", g_lists.size() + 1), {}});
                g_current = static_cast<int>(g_lists.size()) - 1;
                save();
                this->later(true);
            });
            if (g_lists.size() > 1) {
                button(menu, "DELETE LIST", W - 55.f, 40.f, .45f, "GJ_button_06.png", [this] { this->deleteList(); });
            }
        }

        // current level (opened from the pause menu)
        if (auto play = PlayLayer::get(); play && play->m_level) {
            auto level = play->m_level;
            int id = level->m_levelID.value();
            std::string levelName = level->m_levelName;
            auto have = findEntry(id);
            auto text = have ? fmt::format("IN LIST: {}", STATUS[have->status]) : std::string("+ THIS LEVEL");
            button(menu, text.c_str(), m_tab == TAB_ALL ? W / 2 : 165.f, 40.f, .45f, "GJ_button_02.png",
                [this, id, levelName] {
                    if (findEntry(id)) return;
                    int pos = 0;
                    for (auto const& e : g_catalog) {
                        if (e.id == id) { pos = e.pos; break; }
                    }
                    g_lists[g_current].levels.push_back({id, pos, 1, levelName});
                    save();
                    this->later();
                });
        }
    }

    CCNode* makeRow(Entry const& e, float width, float height) {
        auto row = CCNode::create();
        row->setContentSize({width, height});

        // colour depends on the level, with a slow pulse
        auto seed = static_cast<uint64_t>(e.id);
        auto r = static_cast<GLubyte>(60 + seed * 37 % 140);
        auto g = static_cast<GLubyte>(40 + seed * 91 % 120);
        auto b = static_cast<GLubyte>(80 + seed * 53 % 150);
        auto alpha = static_cast<GLubyte>(60 + g_look.opacity * 11 / 10);
        auto bg = CCLayerColor::create({r, g, b, alpha}, width, height);
        if (g_look.anim) bg->runAction(CCRepeatForever::create(CCSequence::create(
            CCTintTo::create(1.6f, b, r, g), CCTintTo::create(1.6f, r, g, b), nullptr
        )));
        row->addChild(bg);

        auto saw = CCSprite::createWithSpriteFrameName("GJ_starsIcon_001.png");
        if (saw) {
            saw->setScale(.7f);
            saw->setPosition({14.f, height / 2});
            if (g_look.anim) saw->runAction(CCRepeatForever::create(CCRotateBy::create(4.f, 360.f)));
            row->addChild(saw);
        }

        auto text = e.pos ? fmt::format("#{} {}", e.pos, e.name) : e.name;
        this->label(row, text, 28.f, height / 2, .45f, width - 165.f);

        auto menu = menuOn(row);
        int id = e.id;
        std::string name = e.name;

        button(menu, "YT", width - 112.f, height / 2, .42f, "GJ_button_06.png", [name] {
            std::string query;
            for (unsigned char c : name) {
                if (std::isalnum(c)) query += static_cast<char>(c);
                else query += fmt::format("%{:02X}", c);
            }
            web::openLinkInBrowser("https://www.youtube.com/results?search_query=" + query + "+geometry+dash");
        });

        if (m_tab == TAB_ALL) {
            bool have = findEntry(id);
            Entry copy = e;
            button(menu, have ? "ADDED" : "ADD", width - 45.f, height / 2, .42f,
                have ? "GJ_button_04.png" : "GJ_button_01.png",
                [this, copy] {
                    if (findEntry(copy.id)) return;
                    g_lists[g_current].levels.push_back(copy);
                    save();
                    this->later();
                });
        } else {
            // tap the status to move WANT -> PLAYING -> DONE
            button(menu, STATUS[e.status], width - 62.f, height / 2, .38f, "GJ_button_01.png", [this, id] {
                if (auto entry = findEntry(id)) entry->status = (entry->status + 1) % 3;
                save();
                this->later();
            });
            button(menu, "X", width - 15.f, height / 2, .42f, "GJ_button_06.png", [this, id, name] {
                createQuickPopup("Remove", fmt::format("Remove {} from the list?", name), "No", "Yes",
                    [self = Ref(this), id](auto, bool yes) {
                        if (!yes) return;
                        std::erase_if(g_lists[g_current].levels, [id](Entry const& x) { return x.id == id; });
                        save();
                        self->later();
                    });
            });
        }
        return row;
    }

    void switchList(int step) {
        int n = static_cast<int>(g_lists.size());
        g_current = (g_current + step + n) % n;
        save();
        this->later(true);
    }

    void deleteList() {
        createQuickPopup("Delete list", "Delete this list and all its levels?", "No", "Yes",
            [self = Ref(this)](auto, bool yes) {
                if (!yes || g_lists.size() < 2) return;
                g_lists.erase(g_lists.begin() + g_current);
                g_current = 0;
                save();
                self->later(true);
            });
    }

    void download() {
        Notification::create("Loading the list...", NotificationIcon::Loading, 1.5f)->show();
        auto request = web::WebRequest();
        request.timeout(std::chrono::seconds(30));
        m_request.spawn(
            request.get("https://api.aredl.net/v2/api/aredl/levels"),
            [this](web::WebResponse response) {
                matjson::Value data;
                if (response.ok()) data = response.json().unwrapOr(matjson::Value());
                if (!data.isArray()) {
                    Notification::create("Could not load the list", NotificationIcon::Error)->show();
                    return;
                }
                std::vector<Entry> rows;
                for (auto const& v : data) {
                    Entry e;
                    e.id = static_cast<int>(v["level_id"].asInt().unwrapOr(0));
                    e.pos = static_cast<int>(v["position"].asInt().unwrapOr(0));
                    e.name = v["name"].asString().unwrapOr("");
                    if (e.id && e.pos && !e.name.empty()) rows.push_back(e);
                }
                if (rows.empty()) return;
                g_catalog = std::move(rows);
                saveCatalog();
                m_page = 0;
                this->refresh(true);
                Notification::create("List updated", NotificationIcon::Success)->show();
            }
        );
    }

public:
    static JournalPopup* create() {
        auto ret = new JournalPopup();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

// ---------- menu buttons ----------
static CCMenuItemSpriteExtra* journalButton(float scale) {
    auto sprite = CircleButtonSprite::createWithSpriteFrameName("GJ_starsIcon_001.png", 1.f);
    sprite->setScale(scale);
    return CCMenuItemExt::createSpriteExtra(sprite, [](CCMenuItemSpriteExtra*) {
        auto popup = JournalPopup::create();
        popup->m_noElasticity = true;
        popup->show();
        popup->applyLayout();
    });
}

class $modify(JournalMenuLayer, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        if (auto menu = this->getChildByID("bottom-menu")) {
            auto button = journalButton(1.f);
            button->setID("journal-button"_spr);
            menu->addChild(button);
            menu->updateLayout();
        }
        return true;
    }
};

class $modify(JournalPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        if (auto menu = this->getChildByID("left-button-menu")) {
            auto button = journalButton(.7f);
            button->setID("journal-button"_spr);
            menu->addChild(button);
            menu->updateLayout();
        }
    }
};
