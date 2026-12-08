#include <Geode/Geode.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/EndLevelLayer.hpp>
#include <Geode/modify/MenuGameLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/LazySprite.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/file.hpp>
#include <Geode/loader/SettingV3.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <random>
#include <unordered_map>

using namespace geode::prelude;

// ---------- data ----------
// a practice or start position copy; local (editor) copies have id 0 and are found by name
struct LevelCopy { int id = 0; int rev = 0; int base = 0; int count = 0; std::string name; };
struct Entry {
    int id = 0; int pos = 0; int status = 0;
    std::string name; std::string note; std::string date;
    std::vector<LevelCopy> copies = {};
};
struct List { std::string name; std::vector<Entry> levels; };

static std::vector<List> g_lists;
static std::vector<Entry> g_catalog;
static int g_current = 0;
static bool g_hardFirst = true;
static bool g_loaded = false;

static constexpr char const* STATUS[] = {"WANT", "PLAYING", "DONE"};
static constexpr int TAB_ALL = 3;
static constexpr int TAB_SETTINGS = 4;
static constexpr int TAB_STATS = 5;
static constexpr int TAB_RENAME = 6;
static constexpr int TAB_LEVEL = 7;
static constexpr int TAB_COPIES = 8;
static constexpr int TAB_CAREER = 9;
static constexpr int TAB_NEXT = 10;
static constexpr int TAB_CHANGES = 11;
static constexpr int PER_PAGE = 50;
static constexpr size_t MAX_COPIES = 5;

static matjson::Value toJson(Entry const& e) {
    auto v = matjson::Value::object();
    v["id"] = e.id;
    v["pos"] = e.pos;
    v["status"] = e.status;
    v["name"] = e.name;
    v["note"] = e.note;
    v["date"] = e.date;
    auto copies = matjson::Value::array();
    for (auto const& c : e.copies) {
        auto item = matjson::Value::object();
        item["id"] = c.id;
        item["rev"] = c.rev;
        item["base"] = c.base;
        item["count"] = c.count;
        item["name"] = c.name;
        copies.push(item);
    }
    v["copies"] = copies;
    return v;
}

static Entry fromJson(matjson::Value const& v) {
    Entry e;
    e.id = static_cast<int>(v["id"].asInt().unwrapOr(0));
    e.pos = static_cast<int>(v["pos"].asInt().unwrapOr(0));
    e.status = std::clamp(static_cast<int>(v["status"].asInt().unwrapOr(0)), 0, 2);
    e.name = v["name"].asString().unwrapOr("?");
    e.note = v["note"].asString().unwrapOr("");
    e.date = v["date"].asString().unwrapOr("");
    for (auto const& item : v["copies"]) {
        LevelCopy c;
        c.id = static_cast<int>(item["id"].asInt().unwrapOr(0));
        c.rev = static_cast<int>(item["rev"].asInt().unwrapOr(0));
        c.base = static_cast<int>(item["base"].asInt().unwrapOr(0));
        c.count = static_cast<int>(item["count"].asInt().unwrapOr(0));
        c.name = item["name"].asString().unwrapOr("?");
        e.copies.push_back(c);
    }
    return e;
}

static matjson::Value listsJson() {
    auto lists = matjson::Value::array();
    for (auto const& l : g_lists) {
        auto levels = matjson::Value::array();
        for (auto const& e : l.levels) levels.push(toJson(e));
        auto v = matjson::Value::object();
        v["name"] = l.name;
        v["levels"] = levels;
        lists.push(v);
    }
    return lists;
}

static std::vector<List> parseLists(matjson::Value const& lists) {
    std::vector<List> out;
    for (auto const& v : lists) {
        List l;
        l.name = v["name"].asString().unwrapOr("List");
        for (auto const& e : v["levels"]) l.levels.push_back(fromJson(e));
        out.push_back(l);
    }
    return out;
}

static void save() {
    Mod::get()->setSavedValue("lists", listsJson());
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
    g_lists = parseLists(Mod::get()->getSavedValue<matjson::Value>("lists", matjson::Value::array()));
    auto rows = Mod::get()->getSavedValue<matjson::Value>("catalog", matjson::Value::array());
    for (auto const& e : rows) g_catalog.push_back(fromJson(e));

    // first launch: the levels from the web app
    if (g_lists.empty()) {
        g_lists.push_back({"My levels", {
            {83570278, 1126, 0, "Totem", "", ""},
            {81753058, 951, 0, "Tron", "", ""},
            {113220284, 79, 0, "The Plunge", "", ""},
            {77114615, 1368, 2, "doradura", "", ""},
            {61079355, 1650, 2, "Acu", "", ""},
            {114784521, 1571, 2, "goober land", "", ""},
            {114933189, 1652, 2, "Through The Decay", "", ""},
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

// ---------- game data ----------
struct Progress { bool known = false; int percent = 0; int attempts = 0; };

// what the game itself remembers about a level
static Progress progressOf(int id) {
    Progress p;
    if (auto level = GameLevelManager::get()->getSavedLevel(id)) {
        p.known = true;
        p.percent = level->m_normalPercent.value();
        p.attempts = level->m_attempts.value();
    }
    return p;
}

static bool isCopy(LevelCopy const& c, GJGameLevel* level) {
    if (c.id > 0) return level->m_levelID.value() == c.id;
    return level->m_levelID.value() == 0
        && std::string(level->m_levelName) == c.name && level->m_levelRev == c.rev;
}

static int copyAttempts(LevelCopy const& c) {
    GJGameLevel* found = nullptr;
    if (c.id > 0) {
        found = GameLevelManager::get()->getSavedLevel(c.id);
    } else {
        for (auto level : CCArrayExt<GJGameLevel*>(LocalLevelManager::get()->m_localLevels)) {
            if (isCopy(c, level)) { found = level; break; }
        }
    }
    int game = found ? found->m_attempts.value() : 0;
    // the mod counts too, in case the game skips start position attempts
    return std::max(game, c.base + c.count);
}

static int totalAttempts(Entry const& e) {
    int total = progressOf(e.id).attempts;
    for (auto const& c : e.copies) total += copyAttempts(c);
    return total;
}

static void countAttempt(GJGameLevel* level) {
    load();
    bool changed = false;
    for (auto& list : g_lists) {
        for (auto& e : list.levels) {
            for (auto& c : e.copies) {
                if (!isCopy(c, level)) continue;
                c.count++;
                changed = true;
            }
        }
    }
    if (changed) save();
}

static std::filesystem::path backupPath() {
    return dirs::getGameDir() / "demon-journal-backup.json";
}

static std::string today() {
    std::time_t now = std::time(nullptr);
    std::tm* t = std::localtime(&now);
    if (!t) return "";
    return fmt::format("{:02}.{:02}.{}", t->tm_mday, t->tm_mon + 1, t->tm_year + 1900);
}

// a finished level moves to DONE in every list that has it
static bool markDone(int id) {
    load();
    bool changed = false;
    for (auto& list : g_lists) {
        for (auto& e : list.levels) {
            if (e.id != id || e.status == 2) continue;
            e.status = 2;
            e.date = today();
            changed = true;
        }
    }
    if (changed) save();
    return changed;
}

static void openYouTube(std::string const& name) {
    std::string query;
    for (unsigned char c : name) {
        if (std::isalnum(c)) query += static_cast<char>(c);
        else query += fmt::format("%{:02X}", c);
    }
    web::openLinkInBrowser("https://www.youtube.com/results?search_query=" + query + "+geometry+dash");
}

// ---------- look ----------
struct Theme { char const* name; ccColor3B color; };
static Theme const THEMES[] = {
    {"DARK", {16, 16, 20}}, {"BLUE", {20, 45, 100}}, {"PURPLE", {60, 20, 90}},
    {"GREEN", {10, 70, 50}}, {"RED", {90, 15, 30}}, {"ORANGE", {115, 60, 0}},
};
static constexpr int THEME_COUNT = 6;

struct Look {
    int opacity = 95; int theme = 0; bool anim = true; bool pics = true;
    bool pauseCard = true; bool winCard = true; bool darkMenu = true;
};
static Look g_look;

static int savedInt(char const* key, int fallback, int low, int high) {
    auto value = static_cast<int>(Mod::get()->getSavedValue<int64_t>(key, fallback));
    return std::clamp(value, low, high);
}

static void loadLook() {
    g_look.opacity = savedInt("ui-opacity", 95, 20, 100);
    g_look.theme = savedInt("ui-theme", 0, 0, THEME_COUNT - 1);
    g_look.anim = Mod::get()->getSavedValue<bool>("ui-anim", true);
    g_look.pics = Mod::get()->getSavedValue<bool>("ui-pics", true);
    g_look.pauseCard = Mod::get()->getSavedValue<bool>("ui-pause-card", true);
    g_look.winCard = Mod::get()->getSavedValue<bool>("ui-win-card", true);
    g_look.darkMenu = Mod::get()->getSavedValue<bool>("ui-dark-menu", true);
}

static void saveLook() {
    Mod::get()->setSavedValue<int64_t>("ui-opacity", g_look.opacity);
    Mod::get()->setSavedValue<int64_t>("ui-theme", g_look.theme);
    Mod::get()->setSavedValue<bool>("ui-anim", g_look.anim);
    Mod::get()->setSavedValue<bool>("ui-pics", g_look.pics);
    Mod::get()->setSavedValue<bool>("ui-pause-card", g_look.pauseCard);
    Mod::get()->setSavedValue<bool>("ui-win-card", g_look.winCard);
    Mod::get()->setSavedValue<bool>("ui-dark-menu", g_look.darkMenu);
}

// ---------- pictures and effects ----------
// WebP pictures can only be decoded with the ImagePlus mod installed
static bool canShowPictures() {
    return Loader::get()->isModLoaded("prevter.imageplus");
}

// a moment from the level (Level Thumbnails server), cropped to the box
static void addPicture(CCNode* parent, int id, float x, float y, float width, float height) {
    if (!g_look.pics || id <= 0 || !canShowPictures()) return;

    auto clip = CCClippingNode::create(CCLayerColor::create({255, 255, 255, 255}, width, height));
    clip->setPosition({x, y});

    auto picture = LazySprite::create({width, height}, false);
    picture->setVisible(false);
    picture->setLoadCallback([picture, width, height](Result<> result) {
        if (result.isErr()) return;
        auto size = picture->getContentSize();
        if (size.width <= 0.f || size.height <= 0.f) return;
        picture->setScale(std::max(width / size.width, height / size.height));
        picture->setPosition({width / 2, height / 2});
        picture->setVisible(true);
        if (g_look.anim) {
            picture->setOpacity(0);
            picture->runAction(CCFadeIn::create(.35f));
        }
    });
    picture->loadFromUrl(fmt::format("https://levelthumbs.prevter.me/thumbnail/{}/small", id));
    clip->addChild(picture);

    // darker on the left so the name stays readable
    auto shade = CCLayerGradient::create({0, 0, 0, 215}, {0, 0, 0, 70}, {1.f, 0.f});
    shade->setContentSize({width, height});
    clip->addChild(shade);
    parent->addChild(clip);
}

// colour of the position, hotter for harder levels
static ccColor3B rankColor(int pos) {
    if (pos <= 0) return {255, 255, 255};
    if (pos <= 75) return {255, 80, 80};
    if (pos <= 150) return {255, 145, 45};
    if (pos <= 500) return {255, 215, 60};
    if (pos <= 1000) return {195, 125, 255};
    return {95, 195, 255};
}

static void removeLater(CCNode* node, CCFiniteTimeAction* action) {
    node->runAction(CCSequence::create(
        action, CCCallFunc::create(node, callfunc_selector(CCNode::removeFromParent)), nullptr
    ));
}

// a burst of stars when a level from a list is finished
static void celebrate() {
    Notification::create("Added to DONE", NotificationIcon::Success)->show();
    loadLook();
    auto scene = CCDirector::get()->getRunningScene();
    if (!g_look.anim || !scene) return;
    auto win = CCDirector::get()->getWinSize();
    CCPoint const middle = {win.width / 2, win.height / 2};

    auto text = CCLabelBMFont::create("DONE!", "goldFont.fnt");
    text->setPosition({middle.x, middle.y + 60.f});
    text->setScale(0.f);
    scene->addChild(text, 1000);
    removeLater(text, CCSequence::create(
        CCEaseElasticOut::create(CCScaleTo::create(.8f, 1.8f)),
        CCDelayTime::create(1.2f),
        CCFadeOut::create(.5f),
        nullptr
    ));

    for (int i = 0; i < 28; i++) {
        auto star = CCSprite::createWithSpriteFrameName("GJ_starsIcon_001.png");
        if (!star) return;
        float angle = i * 6.2831853f / 28.f;
        float distance = 110.f + (i * 37 % 90);
        star->setPosition(middle);
        star->setScale(.5f + (i % 4) * .15f);
        scene->addChild(star, 999);
        star->runAction(CCRotateBy::create(1.3f, 540.f));
        star->runAction(CCSequence::create(CCDelayTime::create(.6f), CCFadeOut::create(.7f), nullptr));
        removeLater(star, CCEaseExponentialOut::create(CCMoveBy::create(
            1.3f, {std::cos(angle) * distance, std::sin(angle) * distance}
        )));
    }
}

// flat rounded rectangle; does not depend on the texture pack colours
static CCNode* flatBox(float width, float height, ccColor3B color) {
    auto node = CCNode::create();
    node->setContentSize({width, height});
    auto bg = NineSlice::create("square02b_001.png");
    bg->setScale(.3f);
    bg->setContentSize({width / .3f, height / .3f});
    bg->setColor(color);
    bg->setPosition({width / 2, height / 2});
    node->addChild(bg);
    return node;
}

static constexpr ccColor3B ACCENT = {124, 108, 240};
static constexpr ccColor3B ACCENT_DIM = {84, 72, 158};
static constexpr ccColor3B CARD = {46, 46, 58};
static constexpr ccColor3B DANGER = {168, 52, 76};
static constexpr float SIDE = 94.f;

// ---------- career ----------
// one finished level: from the AREDL profile or from your own lists
struct Completion {
    int id = 0; int pos = 0; int day = 0; bool official = false;
    std::string name; std::string video;
};

// "2026-12-08..." or "08.12.2026" -> 20261208, 0 if unknown
static int dayKey(std::string const& date) {
    auto part = [&date](size_t from, size_t length) {
        return numFromString<int>(date.substr(from, length)).unwrapOr(0);
    };
    if (date.size() >= 10 && date[4] == '-') return part(0, 4) * 10000 + part(5, 2) * 100 + part(8, 2);
    if (date.size() == 10 && date[2] == '.') return part(6, 4) * 10000 + part(3, 2) * 100 + part(0, 2);
    return 0;
}

static std::string dayText(int day) {
    if (!day) return "";
    return fmt::format("{:02}.{:02}.{}", day % 100, day / 100 % 100, day / 10000);
}

static matjson::Value careerData() {
    return Mod::get()->getSavedValue<matjson::Value>("career", matjson::Value::object());
}

static std::string aredlUser() {
    return Mod::get()->getSavedValue<std::string>("aredl-user", "rikor");
}

// official records first, then DONE levels from the lists that AREDL does not have
static std::vector<Completion> completions() {
    std::vector<Completion> out;
    auto data = careerData();
    for (auto const& v : data["records"]) {
        Completion c;
        c.id = static_cast<int>(v["id"].asInt().unwrapOr(0));
        c.pos = static_cast<int>(v["pos"].asInt().unwrapOr(0));
        c.day = static_cast<int>(v["day"].asInt().unwrapOr(0));
        c.name = v["name"].asString().unwrapOr("?");
        c.video = v["video"].asString().unwrapOr("");
        c.official = true;
        out.push_back(c);
    }
    for (auto const& list : g_lists) {
        for (auto const& e : list.levels) {
            if (e.status != 2) continue;
            bool known = std::any_of(out.begin(), out.end(), [&e](Completion const& c) { return c.id == e.id; });
            if (!known) out.push_back({e.id, e.pos, dayKey(e.date), false, e.name, ""});
        }
    }
    std::stable_sort(out.begin(), out.end(), [](Completion const& a, Completion const& b) {
        if (!a.pos || !b.pos) return a.pos > b.pos;
        return a.pos < b.pos;
    });
    return out;
}

// ---------- next level ----------
// extra AREDL data that the catalog rows do not keep
static matjson::Value levelInfo() {
    return Mod::get()->getSavedValue<matjson::Value>("level-info", matjson::Value::object());
}

static std::string infoText(matjson::Value const& info) {
    std::string text;
    int enjoy = static_cast<int>(info["enjoy"].asInt().unwrapOr(-1));
    int tier = static_cast<int>(info["tier"].asInt().unwrapOr(0));
    if (enjoy >= 0) text += fmt::format("Fun {}   ", enjoy);
    if (tier > 0) text += fmt::format("Tier {}   ", tier);
    int shown = 0;
    for (auto const& tag : info["tags"]) {
        if (shown == 3) break;
        if (shown++) text += ", ";
        text += tag.asString().unwrapOr("");
    }
    return text;
}

// position of the hardest finished level, 0 if there is none
static int hardestPosition() {
    int best = 0;
    for (auto const& c : completions()) {
        if (c.pos && (!best || c.pos < best)) best = c.pos;
    }
    return best;
}

// ---------- choose from a list ----------
class ChoicePopup : public geode::Popup {
protected:
    geode::Function<void(int)> m_pick;

    bool init(char const* title, std::vector<std::string> const& options, int current, geode::Function<void(int)> pick) {
        if (!Popup::init(210.f, 240.f, "square02b_001.png")) return false;
        m_pick = std::move(pick);
        m_bgSprite->setColor({24, 24, 32});
        this->setTitle(title, "bigFont.fnt", .5f);

        float const width = 180.f;
        float const height = 184.f;
        float const rowH = 26.f;
        auto scroll = ScrollLayer::create({width, height});
        scroll->setPosition({15.f, 14.f});
        float total = std::max(height, options.size() * rowH);
        scroll->m_contentLayer->setContentSize({width, total});
        auto menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        // the scroll layer hides children that look off screen, so the menu must be as tall as the list
        menu->setContentSize({width, total});
        scroll->m_contentLayer->addChild(menu);

        for (int i = 0; i < static_cast<int>(options.size()); i++) {
            auto box = flatBox(width - 4.f, rowH - 4.f, i == current ? ACCENT : CARD);
            auto caption = CCLabelBMFont::create(options[i].c_str(), "bigFont.fnt");
            caption->limitLabelWidth(width - 20.f, .4f, .1f);
            caption->setPosition({(width - 4.f) / 2, (rowH - 4.f) / 2 + .5f});
            box->addChild(caption, 1);
            auto item = CCMenuItemExt::createSpriteExtra(box, [this, i](CCMenuItemSpriteExtra*) {
                // close after the tap is over
                queueInMainThread([self = Ref(this), i] {
                    if (!self->getParent()) return;
                    self->m_pick(i);
                    self->onClose(nullptr);
                });
            });
            item->setPosition({width / 2, total - (i + .5f) * rowH});
            menu->addChild(item);
        }
        scroll->scrollToTop();
        m_mainLayer->addChild(scroll);
        return true;
    }

public:
    static void open(char const* title, std::vector<std::string> const& options, int current, geode::Function<void(int)> pick) {
        auto popup = new ChoicePopup();
        if (!popup->init(title, options, current, std::move(pick))) {
            delete popup;
            return;
        }
        popup->autorelease();
        popup->m_noElasticity = true;
        popup->show();
    }
};

// ---------- popup ----------
class JournalPopup : public geode::Popup {
protected:
    CCNode* m_content = nullptr;
    CCNode* m_side = nullptr;
    CCLabelBMFont* m_info = nullptr;
    TextInput* m_search = nullptr;
    int m_tab = 0;
    int m_page = 0;
    std::string m_query;
    int m_listTab = 0;
    int m_selected = 0;
    std::string m_newName;
    std::string m_copyId;
    std::string m_userName;
    matjson::Value m_levelInfo;
    std::string m_tag;
    int m_range = 1;
    int m_offset = 0;
    bool m_infoAsked = false;
    std::string m_filterTag;
    int m_filterFun = 0;
    int m_filterRank = 0;
    bool m_changesAsked = false;
    bool m_profileAsked = false;
    async::TaskHolder<web::WebResponse> m_profileRequest;
    int m_moveTo = 0;
    async::TaskHolder<web::WebResponse> m_request;

    // the window fills the whole screen
    float W = 0.f;
    float H = 0.f;

    CCMenuItemSpriteExtra* button(
        CCMenu* menu, char const* text, float x, float y, float scale,
        char const* bg, geode::Function<void()> action
    ) {
        std::string_view kind = bg;
        ccColor3B color = CARD;
        if (kind == "GJ_button_01.png") color = ACCENT;
        else if (kind == "GJ_button_02.png") color = ACCENT_DIM;
        else if (kind == "GJ_button_06.png") color = DANGER;

        auto caption = CCLabelBMFont::create(text, "bigFont.fnt");
        caption->setScale(scale * .72f);
        float height = 32.f * scale;
        float width = std::max(height, caption->getContentSize().width * scale * .72f + 22.f * scale);
        auto box = flatBox(width, height, color);
        caption->setPosition({width / 2, height / 2 + .5f});
        box->addChild(caption, 1);

        auto item = CCMenuItemExt::createSpriteExtra(
            box, [action = std::move(action)](CCMenuItemSpriteExtra*) mutable { action(); }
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
        auto win = CCDirector::get()->getWinSize();
        W = win.width;
        H = win.height;
        if (!Popup::init(W, H, "square02b_001.png")) return false;
        // keep the close button inside the screen
        m_closeBtn->updateAnchoredPosition(Anchor::TopLeft, {22.f, -22.f});
        load();
        loadLook();
        W -= SIDE;

        m_side = CCNode::create();
        m_side->setContentSize({SIDE, H});
        m_mainLayer->addChild(m_side);

        m_content = CCNode::create();
        m_content->setContentSize({W, H});
        m_mainLayer->addChild(m_content);

        // rebuilt separately so the keyboard focus survives typing
        m_search = TextInput::create(130.f, "Search");
        m_search->setPosition({SIDE + W - 85.f, H - 24.f});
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

    bool passesFilters(Entry const& e) {
        static constexpr int RANKS[][2] = {{0, 0}, {1, 150}, {151, 500}, {501, 1000}, {1001, 1000000}};
        if (m_filterRank && (e.pos < RANKS[m_filterRank][0] || e.pos > RANKS[m_filterRank][1])) return false;
        if (!m_filterFun && m_filterTag.empty()) return true;
        auto key = std::to_string(e.id);
        if (!m_levelInfo.contains(key)) return false;
        auto const& info = m_levelInfo[key];
        static constexpr int FUN[] = {0, 40, 60, 80};
        if (m_filterFun && static_cast<int>(info["enjoy"].asInt().unwrapOr(-1)) < FUN[m_filterFun]) return false;
        if (m_filterTag.empty()) return true;
        for (auto const& tag : info["tags"]) {
            if (tag.asString().unwrapOr("") == m_filterTag) return true;
        }
        return false;
    }

    void chooseTag(std::vector<std::string> tags, std::string& target, geode::Function<void()> done) {
        std::sort(tags.begin(), tags.end());
        tags.insert(tags.begin(), "Any");
        int current = 0;
        for (int i = 1; i < static_cast<int>(tags.size()); i++) {
            if (tags[i] == target) current = i;
        }
        auto options = tags;
        ChoicePopup::open("Tag", options, current, [&target, tags, done = std::move(done)](int i) mutable {
            target = i ? tags[i] : std::string();
            done();
        });
    }

    void filtersChanged() {
        m_page = 0;
        if (m_levelInfo.size() == 0) this->download();
        this->later(true);
    }

    void filterBar(CCMenu* menu) {
        static std::vector<std::string> const FUN = {"Any", "40+", "60+", "80+"};
        static std::vector<std::string> const RANKS = {"All", "1-150", "151-500", "501-1000", "1001+"};
        auto tagText = "TAG: " + (m_filterTag.empty() ? std::string("Any") : m_filterTag);
        button(menu, tagText.c_str(), W * .2f, H - 56.f, .5f,
            m_filterTag.empty() ? "GJ_button_04.png" : "GJ_button_01.png", [this] {
                std::vector<std::string> tags;
                for (auto const& e : g_catalog) {
                    auto key = std::to_string(e.id);
                    if (!m_levelInfo.contains(key)) continue;
                    for (auto const& item : m_levelInfo[key]["tags"]) {
                        auto tag = item.asString().unwrapOr("");
                        if (std::find(tags.begin(), tags.end(), tag) == tags.end()) tags.push_back(tag);
                    }
                }
                if (tags.empty()) return this->download();
                this->chooseTag(tags, m_filterTag, [this] { this->filtersChanged(); });
            });
        auto funText = "FUN: " + FUN[m_filterFun];
        button(menu, funText.c_str(), W * .5f, H - 56.f, .5f,
            m_filterFun ? "GJ_button_01.png" : "GJ_button_04.png", [this] {
                ChoicePopup::open("Fun", FUN, m_filterFun, [this](int i) {
                    m_filterFun = i;
                    this->filtersChanged();
                });
            });
        auto rankText = "TOP: " + RANKS[m_filterRank];
        button(menu, rankText.c_str(), W * .8f, H - 56.f, .5f,
            m_filterRank ? "GJ_button_01.png" : "GJ_button_04.png", [this] {
                ChoicePopup::open("Place in the top", RANKS, m_filterRank, [this](int i) {
                    m_filterRank = i;
                    this->filtersChanged();
                });
            });
    }

    std::vector<Entry> visible() {
        auto const& source = m_tab == TAB_ALL ? g_catalog : g_lists[g_current].levels;
        std::vector<Entry> out;
        for (auto const& e : source) {
            if (m_tab != TAB_ALL && e.status != m_tab) continue;
            if (m_tab == TAB_ALL && !this->passesFilters(e)) continue;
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
    // transparency and colour of the window
    void applyLayout() {
        m_bgSprite->setColor(THEMES[g_look.theme].color);
        m_bgSprite->setOpacity(static_cast<GLubyte>(g_look.opacity * 255 / 100));
        this->stopAllActions();
        this->setOpacity(40);
    }

protected:
    void change() {
        g_look.opacity = std::clamp(g_look.opacity, 20, 100);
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

        float const mid = W / 2;

        text("Opacity", mid - 130.f, H - 62.f);
        step("-", mid - 20.f, H - 62.f, [] { g_look.opacity -= 10; });
        text(fmt::format("{}%", g_look.opacity), mid + 55.f, H - 62.f);
        step("+", mid + 130.f, H - 62.f, [] { g_look.opacity += 10; });

        text("Color", mid - 130.f, H - 96.f);
        step("<", mid - 20.f, H - 96.f, [] { g_look.theme--; });
        text(THEMES[g_look.theme].name, mid + 55.f, H - 96.f);
        step(">", mid + 130.f, H - 96.f, [] { g_look.theme++; });

        auto toggle = [&](char const* caption, bool& value, float column, float y) {
            text(caption, mid + column, y);
            step(value ? "ON" : "OFF", mid + column + 78.f, y, [&value] { value = !value; });
        };
        toggle("Animations", g_look.anim, -130.f, H - 132.f);
        toggle("Pictures", g_look.pics, 55.f, H - 132.f);
        toggle("Pause card", g_look.pauseCard, -130.f, H - 166.f);
        toggle("Win card", g_look.winCard, 55.f, H - 166.f);
        toggle("Dark menu", g_look.darkMenu, -130.f, H - 200.f);
        if (!canShowPictures()) text("Install ImagePlus", mid + 120.f, H - 200.f);

        button(menu, "BACKUP", mid - 65.f, H - 236.f, .6f, "GJ_button_01.png", [] {
            auto result = file::writeString(backupPath(), listsJson().dump());
            Notification::create(
                result.isOk() ? "Saved to the game folder" : "Could not save",
                result.isOk() ? NotificationIcon::Success : NotificationIcon::Error
            )->show();
        });
        button(menu, "RESTORE", mid + 65.f, H - 236.f, .6f, "GJ_button_06.png", [this] { this->restore(); });

        step("RESET LOOK", mid, 40.f, [] { g_look = Look{}; });
    }

    void centered(std::string const& value, float y, float scale, char const* font = "bigFont.fnt") {
        auto l = CCLabelBMFont::create(value.c_str(), font);
        l->limitLabelWidth(W - 60.f, scale, .1f);
        l->setPosition({W / 2, y});
        m_content->addChild(l);
    }

    void open(int screen) {
        m_tab = screen;
        m_page = 0;
        this->later(true);
    }

    void openLevel(int id) {
        m_selected = id;
        this->open(TAB_LEVEL);
    }

    // go to the level page in the game
    void play(int id) {
        if (PlayLayer::get() || LevelEditorLayer::get()) {
            Notification::create("Exit the level or editor first", NotificationIcon::Info)->show();
            return;
        }
        Loader::get()->queueInMainThread([self = Ref(this), id] {
            if (!self->getParent()) return;
            self->onClose(nullptr);
            CCScene* scene = nullptr;
            if (auto level = GameLevelManager::get()->getSavedLevel(id)) {
                scene = LevelInfoLayer::scene(level, false);
            } else {
                auto search = GJSearchObject::create(SearchType::Search, std::to_string(id));
                scene = LevelBrowserLayer::scene(search);
            }
            CCDirector::get()->pushScene(CCTransitionFade::create(.5f, scene));
        });
    }

    void restore() {
        createQuickPopup("Restore", "Replace all lists with the backup?", "No", "Yes",
            [self = Ref(this)](auto, bool yes) {
                if (!yes) return;
                auto data = file::readJson(backupPath());
                auto lists = data.isOk() ? parseLists(data.unwrap()) : std::vector<List>{};
                if (lists.empty()) {
                    Notification::create("No backup found", NotificationIcon::Error)->show();
                    return;
                }
                g_lists = std::move(lists);
                g_current = 0;
                save();
                self->later();
                Notification::create("Lists restored", NotificationIcon::Success)->show();
            });
    }

    bool addCopy(int entryId, LevelCopy const& copy) {
        auto entry = findEntry(entryId);
        if (!entry) return false;
        for (auto const& c : entry->copies) {
            bool same = copy.id > 0 ? c.id == copy.id : (c.id == 0 && c.name == copy.name && c.rev == copy.rev);
            if (same) {
                Notification::create("Already added", NotificationIcon::Info)->show();
                return false;
            }
        }
        if (entry->copies.size() >= MAX_COPIES) {
            Notification::create("Too many copies", NotificationIcon::Info)->show();
            return false;
        }
        entry->copies.push_back(copy);
        save();
        this->later();
        return true;
    }

    void copies(CCMenu* menu) {
        auto entry = findEntry(m_selected);
        if (!entry) {
            this->open(m_listTab);
            return;
        }
        int id = entry->id;
        centered("Copies of " + entry->name, H - 55.f, .6f, "bigFont.fnt");

        float y = H - 85.f;
        for (size_t i = 0; i < entry->copies.size(); i++) {
            auto const& c = entry->copies[i];
            auto text = fmt::format("{}{} - {} att", c.name, c.id ? "" : " (local)", copyAttempts(c));
            this->label(m_content, text, 40.f, y, .45f, W - 120.f);
            button(menu, "X", W - 45.f, y, .45f, "GJ_button_06.png", [this, id, i] {
                auto e = findEntry(id);
                if (!e || i >= e->copies.size()) return;
                e->copies.erase(e->copies.begin() + i);
                save();
                this->later();
            });
            y -= 25.f;
        }
        if (entry->copies.empty()) centered("No copies yet", H - 110.f, .45f);

        m_copyId.clear();
        auto input = TextInput::create(170.f, "Copy ID");
        input->setCommonFilter(CommonFilter::Uint);
        input->setMaxCharCount(10);
        input->setCallback([this](std::string const& text) { m_copyId = text; });
        input->setPosition({W / 2 - 50.f, 85.f});
        m_content->addChild(input);
        button(menu, "ADD ID", W / 2 + 90.f, 85.f, .55f, "GJ_button_01.png", [this, id] {
            int copyId = numFromString<int>(m_copyId).unwrapOr(0);
            if (copyId <= 0 || copyId == id) return;
            LevelCopy c;
            c.id = copyId;
            c.name = fmt::format("ID {}", copyId);
            if (auto level = GameLevelManager::get()->getSavedLevel(copyId)) {
                c.name = std::string(level->m_levelName);
                c.base = level->m_attempts.value();
            }
            this->addCopy(id, c);
        });

        // opened from the pause menu of the copy itself
        auto play = PlayLayer::get();
        if (play && play->m_level && play->m_level->m_levelID.value() != id) {
            button(menu, "ADD CURRENT LEVEL", W / 2, 45.f, .55f, "GJ_button_02.png", [this, id] {
                auto layer = PlayLayer::get();
                if (!layer || !layer->m_level) return;
                auto level = layer->m_level;
                LevelCopy c;
                c.id = level->m_levelID.value();
                c.rev = level->m_levelRev;
                c.base = level->m_attempts.value();
                c.name = std::string(level->m_levelName);
                this->addCopy(id, c);
            });
        } else {
            centered("Local copy: open this screen from its pause menu", 45.f, .35f);
        }
    }

    void moveLevel(int id) {
        if (m_moveTo == g_current || m_moveTo >= static_cast<int>(g_lists.size())) return;
        auto entry = findEntry(id);
        if (!entry) return;
        auto& target = g_lists[m_moveTo].levels;
        for (auto const& e : target) {
            if (e.id == id) {
                Notification::create("Already in that list", NotificationIcon::Info)->show();
                return;
            }
        }
        target.push_back(*entry);
        std::erase_if(g_lists[g_current].levels, [id](Entry const& x) { return x.id == id; });
        save();
        Notification::create("Moved", NotificationIcon::Success)->show();
        this->open(m_listTab);
    }

    void loadProfile() {
        auto user = m_userName.empty() ? aredlUser() : m_userName;
        Mod::get()->setSavedValue<std::string>("aredl-user", user);
        m_profileAsked = true;
        auto request = web::WebRequest();
        request.timeout(std::chrono::seconds(30));
        m_profileRequest.spawn(
            request.get("https://api.aredl.net/v2/api/aredl/profile/" + user),
            [this, user](web::WebResponse response) {
                matjson::Value data;
                if (response.ok()) data = response.json().unwrapOr(matjson::Value());
                if (!data.isObject() || !data["records"].isArray()) {
                    Notification::create("Could not load the profile", NotificationIcon::Error)->show();
                    return;
                }
                auto saved = matjson::Value::object();
                saved["user"] = user;
                // AREDL sends points multiplied by ten
                saved["points"] = static_cast<int>(data["rank"]["total_points"].asInt().unwrapOr(0));
                saved["rank"] = static_cast<int>(data["rank"]["rank"].asInt().unwrapOr(0));
                auto records = matjson::Value::array();
                for (auto const& v : data["records"]) {
                    auto item = matjson::Value::object();
                    item["id"] = static_cast<int>(v["level"]["level_id"].asInt().unwrapOr(0));
                    item["pos"] = static_cast<int>(v["level"]["position"].asInt().unwrapOr(0));
                    item["name"] = v["level"]["name"].asString().unwrapOr("?");
                    item["day"] = dayKey(v["achieved_at"].asString().unwrapOr(""));
                    bool hidden = v["hide_video"].asBool().unwrapOr(false);
                    item["video"] = hidden ? std::string() : v["video_url"].asString().unwrapOr("");
                    records.push(item);
                }
                saved["records"] = records;
                Mod::get()->setSavedValue("career", saved);
                if (m_tab == TAB_CAREER) this->refresh(false);
                Notification::create("Profile updated", NotificationIcon::Success)->show();
            }
        );
    }

    // line of the hardest completion over time
    void chart(std::vector<Completion> done, float x, float y, float width, float height) {
        auto box = flatBox(width, height, CARD);
        box->setPosition({x, y});
        m_content->addChild(box);
        this->label(box, "Hardest over time", 8.f, height - 10.f, .3f, width)->setColor({170, 170, 190});

        std::erase_if(done, [](Completion const& c) { return !c.day || !c.pos; });
        std::stable_sort(done.begin(), done.end(), [](Completion const& a, Completion const& b) {
            return a.day < b.day;
        });
        std::vector<int> best;
        for (auto const& c : done) best.push_back(best.empty() ? c.pos : std::min(best.back(), c.pos));
        if (best.size() < 2) {
            auto hint = CCLabelBMFont::create("Needs two completions with a date", "bigFont.fnt");
            hint->setScale(.32f);
            hint->setPosition({width / 2, height / 2 - 5.f});
            box->addChild(hint, 1);
            return;
        }
        int hard = best.back();
        int easy = std::max(best.front(), hard + 1);
        auto draw = CCDrawNode::create();
        CCPoint previous;
        for (size_t i = 0; i < best.size(); i++) {
            CCPoint point = {
                12.f + (width - 24.f) * i / (best.size() - 1),
                8.f + (height - 28.f) * static_cast<float>(easy - best[i]) / (easy - hard)
            };
            if (i) draw->drawSegment(previous, point, 1.2f, {.49f, .42f, .94f, 1.f});
            draw->drawDot(point, 2.5f, {1.f, 1.f, 1.f, 1.f});
            previous = point;
        }
        box->addChild(draw, 1);
    }

    void career(CCMenu* menu) {
        m_userName = aredlUser();
        auto input = TextInput::create(150.f, "AREDL name");
        input->setCommonFilter(CommonFilter::ID);
        input->setMaxCharCount(32);
        input->setString(m_userName);
        input->setCallback([this](std::string const& text) { m_userName = text; });
        input->setScale(.8f);
        input->setPosition({W - 160.f, H - 24.f});
        m_content->addChild(input);
        button(menu, "LOAD", W - 50.f, H - 24.f, .55f, "GJ_button_01.png", [this] { this->loadProfile(); });

        auto data = careerData();
        auto done = completions();
        auto number = [&data](char const* key) {
            return static_cast<int>(data[key].asInt().unwrapOr(0));
        };
        bool loaded = data.contains("records");

        Completion const* hardest = nullptr;
        for (auto const& c : done) {
            if (c.pos && (!hardest || c.pos < hardest->pos)) hardest = &c;
        }
        std::pair<char const*, std::string> const cards[] = {
            {"AREDL points", loaded ? fmt::format("{:.1f}", number("points") / 10.0) : std::string("-")},
            {"AREDL rank", loaded && number("rank") ? fmt::format("#{}", number("rank")) : std::string("-")},
            {"Beaten", fmt::format("{}", done.size())},
            {"Hardest", hardest ? fmt::format("#{}", hardest->pos) : std::string("-")},
        };
        float const cardW = (W - 36.f - 18.f) / 4;
        float x = 18.f;
        for (auto const& card : cards) {
            auto box = flatBox(cardW, 40.f, CARD);
            box->setPosition({x, H - 88.f});
            this->label(box, card.first, 7.f, 31.f, .28f, cardW - 10.f)->setColor({170, 170, 190});
            this->label(box, card.second, 7.f, 14.f, .55f, cardW - 12.f);
            m_content->addChild(box, 1);
            x += cardW + 6.f;
        }

        this->chart(done, 18.f, H - 164.f, W - 36.f, 68.f);

        float const listW = W - 36.f;
        float const listH = H - 180.f;
        float const rowH = 28.f;
        int count = static_cast<int>(done.size());
        auto scroll = ScrollLayer::create({listW, listH});
        scroll->setPosition({18.f, 10.f});
        float total = std::max(listH, count * rowH);
        scroll->m_contentLayer->setContentSize({listW, total});
        for (int i = 0; i < count; i++) {
            auto const& c = done[i];
            auto row = CCNode::create();
            row->setContentSize({listW, rowH - 3.f});
            row->setPosition({0.f, total - (i + 1) * rowH});
            row->addChild(CCLayerColor::create({32, 32, 42, 235}, listW, rowH - 3.f));
            auto color = rankColor(c.pos);
            row->addChild(CCLayerColor::create({color.r, color.g, color.b, 255}, 4.f, rowH - 3.f));
            auto title = c.pos ? fmt::format("#{} {}", c.pos, c.name) : c.name;
            this->label(row, title, 12.f, 12.5f, .4f, listW - 230.f);
            auto when = dayText(c.day);
            this->label(row, when, listW - 205.f, 12.5f, .32f, 75.f)->setColor({170, 170, 190});
            this->label(row, c.official ? "AREDL" : "local", listW - 120.f, 12.5f, .32f, 50.f)
                ->setColor(c.official ? ccColor3B{150, 135, 255} : ccColor3B{130, 130, 150});
            auto rowMenu = menuOn(row);
            std::string video = c.video;
            std::string name = c.name;
            button(rowMenu, video.empty() ? "YT" : "VIDEO", listW - 36.f, 12.5f, .4f, "GJ_button_06.png",
                [video, name] {
                    if (video.empty()) openYouTube(name);
                    else web::openLinkInBrowser(video);
                });
            scroll->m_contentLayer->addChild(row);
        }
        scroll->scrollToTop();
        m_content->addChild(scroll);
        if (!count) centered("No completions yet", 10.f + listH / 2, .45f);

        // first visit in this window: fetch the profile
        if (!loaded && !m_profileAsked) this->loadProfile();
    }

    void next(CCMenu* menu) {
        m_levelInfo = levelInfo();
        if (g_catalog.empty() || m_levelInfo.size() == 0) {
            centered("Loading data from AREDL...", H / 2 + 20.f, .45f);
            button(menu, "LOAD", W / 2, H / 2 - 15.f, .7f, "GJ_button_01.png", [this] { this->download(); });
            if (!m_infoAsked) {
                m_infoAsked = true;
                this->download();
            }
            return;
        }

        int const hardest = hardestPosition();
        int const last = g_catalog.back().pos;
        int const base = hardest ? hardest : last;
        // a smaller position is a harder level
        std::pair<int, int> const ranges[] = {
            {base, base + std::max(20, base * 15 / 100)},
            {base - std::max(20, base * 15 / 100), base - 1},
            {base - std::max(60, base * 40 / 100), base - std::max(20, base * 15 / 100) - 1},
        };
        auto [from, to] = ranges[m_range];

        std::vector<int> beaten;
        for (auto const& c : completions()) beaten.push_back(c.id);

        std::vector<std::string> tags;
        std::vector<std::pair<int, Entry>> found;
        for (auto const& e : g_catalog) {
            if (e.pos < from || e.pos > to) continue;
            if (std::find(beaten.begin(), beaten.end(), e.id) != beaten.end()) continue;
            auto key = std::to_string(e.id);
            if (!m_levelInfo.contains(key)) continue;
            auto const& info = m_levelInfo[key];
            bool match = m_tag.empty();
            for (auto const& item : info["tags"]) {
                auto tag = item.asString().unwrapOr("");
                if (std::find(tags.begin(), tags.end(), tag) == tags.end()) tags.push_back(tag);
                if (tag == m_tag) match = true;
            }
            if (match) found.push_back({static_cast<int>(info["enjoy"].asInt().unwrapOr(-1)), e});
        }
        // the most enjoyable levels first
        std::stable_sort(found.begin(), found.end(), [](auto const& a, auto const& b) {
            return a.first > b.first;
        });
        std::sort(tags.begin(), tags.end());

        char const* const names[] = {"EASIER", "NEXT STEP", "CHALLENGE"};
        for (int i = 0; i < 3; i++) {
            button(menu, names[i], W / 2 + (i - 1) * 100.f, H - 56.f, .55f,
                i == m_range ? "GJ_button_01.png" : "GJ_button_04.png", [this, i] {
                    m_range = i;
                    m_offset = 0;
                    this->later(true);
                });
        }
        centered(hardest ? fmt::format("Your hardest: #{}", hardest) : std::string("No completions yet, starting from the easiest"),
            H - 78.f, .3f);

        int const shown = 8;
        int count = static_cast<int>(found.size());
        if (m_offset >= count) m_offset = 0;
        int rowCount = std::min(shown, count - m_offset);

        float const listW = W - 40.f;
        float const listH = H - 128.f;
        float const rowH = 42.f;
        auto scroll = ScrollLayer::create({listW, listH});
        scroll->setPosition({20.f, 38.f});
        float total = std::max(listH, rowCount * rowH);
        scroll->m_contentLayer->setContentSize({listW, total});
        for (int i = 0; i < rowCount; i++) {
            auto row = this->makeRow(found[m_offset + i].second, listW, rowH - 3.f);
            row->setPosition({0.f, total - (i + 1) * rowH});
            scroll->m_contentLayer->addChild(row);
        }
        scroll->scrollToTop();
        m_content->addChild(scroll);
        if (!count) centered("Nothing in this range", 38.f + listH / 2, .45f);

        auto tagText = "TAG: " + (m_tag.empty() ? std::string("Any") : m_tag);
        button(menu, tagText.c_str(), 80.f, 18.f, .5f, "GJ_button_04.png", [this, tags] {
            this->chooseTag(tags, m_tag, [this] {
                m_offset = 0;
                this->later(true);
            });
        });
        centered(fmt::format("{} levels", count), 18.f, .3f);
        if (count > shown) {
            button(menu, "OTHERS", W - 60.f, 18.f, .55f, "GJ_button_02.png", [this] {
                m_offset += 8;
                this->later(true);
            });
        }
    }

    void changes(CCMenu* menu) {
        auto saved = Mod::get()->getSavedValue<matjson::Value>("changes", matjson::Value::array());
        button(menu, "CHECK NOW", W - 65.f, H - 24.f, .5f, "GJ_button_01.png", [this] { this->download(); });
        centered("How the levels from your lists moved in the top", H - 54.f, .3f);

        // look for news once a day
        if (!m_changesAsked && Mod::get()->getSavedValue<std::string>("checked-day", "") != today()) {
            m_changesAsked = true;
            this->download();
        }

        float const listW = W - 40.f;
        float const listH = H - 108.f;
        float const rowH = 30.f;
        int count = static_cast<int>(saved.size());
        auto scroll = ScrollLayer::create({listW, listH});
        scroll->setPosition({20.f, 38.f});
        float total = std::max(listH, count * rowH);
        scroll->m_contentLayer->setContentSize({listW, total});
        int i = 0;
        for (auto const& v : saved) {
            int from = static_cast<int>(v["from"].asInt().unwrapOr(0));
            int to = static_cast<int>(v["to"].asInt().unwrapOr(0));
            auto row = CCNode::create();
            row->setContentSize({listW, rowH - 3.f});
            row->setPosition({0.f, total - (++i) * rowH});
            row->addChild(CCLayerColor::create({32, 32, 42, 235}, listW, rowH - 3.f));
            // a smaller number means the level got higher in the top
            ccColor3B color = to < from ? ccColor3B{110, 220, 130} : ccColor3B{240, 110, 120};
            row->addChild(CCLayerColor::create({color.r, color.g, color.b, 255}, 4.f, rowH - 3.f));
            this->label(row, v["name"].asString().unwrapOr("?"), 12.f, 13.5f, .4f, listW - 270.f);
            this->label(row, fmt::format("#{} > #{}", from, to), listW - 250.f, 13.5f, .36f, 100.f);
            auto move = fmt::format("{} {}", to < from ? "UP" : "DOWN", std::abs(from - to));
            this->label(row, move, listW - 140.f, 13.5f, .34f, 70.f)->setColor(color);
            this->label(row, v["day"].asString().unwrapOr(""), listW - 65.f, 13.5f, .26f, 60.f)
                ->setColor({170, 170, 190});
            scroll->m_contentLayer->addChild(row);
        }
        scroll->scrollToTop();
        m_content->addChild(scroll);
        if (!count) centered("No changes yet", 38.f + listH / 2, .45f);
        else button(menu, "CLEAR", W - 50.f, 18.f, .5f, "GJ_button_06.png", [this] {
            Mod::get()->setSavedValue("changes", matjson::Value::array());
            this->later();
        });
    }

    void stats() {
        int counts[3] = {0, 0, 0};
        int attempts = 0;
        Entry const* hardest = nullptr;
        for (auto const& e : g_lists[g_current].levels) {
            counts[e.status]++;
            attempts += totalAttempts(e);
            if (e.status == 2 && e.pos && (!hardest || e.pos < hardest->pos)) hardest = &e;
        }
        centered(g_lists[g_current].name, H - 65.f, .7f, "bigFont.fnt");
        centered(fmt::format("Levels: {}", g_lists[g_current].levels.size()), H - 105.f, .55f);
        centered(fmt::format("Done: {}", counts[2]), H - 135.f, .55f);
        centered(fmt::format("Playing: {}   Want: {}", counts[1], counts[0]), H - 165.f, .55f);
        centered(fmt::format("Attempts: {}", attempts), H - 195.f, .55f);
        centered(hardest
            ? fmt::format("Hardest done: #{} {}", hardest->pos, hardest->name)
            : std::string("Hardest done: -"), H - 235.f, .55f, "bigFont.fnt");
    }

    void rename(CCMenu* menu) {
        m_newName = g_lists[g_current].name;
        centered("New name of the list", H - 80.f, .55f);
        auto input = TextInput::create(250.f, "Name");
        input->setCommonFilter(CommonFilter::Any);
        input->setMaxCharCount(24);
        input->setString(m_newName);
        input->setCallback([this](std::string const& text) { m_newName = text; });
        input->setPosition({W / 2, H - 125.f});
        m_content->addChild(input);
        button(menu, "SAVE", W / 2, H - 185.f, .7f, "GJ_button_01.png", [this] {
            if (!m_newName.empty()) {
                g_lists[g_current].name = m_newName;
                save();
            }
            this->open(m_listTab);
        });
    }

    // one level: progress, date, note
    void details(CCMenu* menu) {
        auto entry = findEntry(m_selected);
        if (!entry) {
            this->open(m_listTab);
            return;
        }
        int id = entry->id;
        std::string name = entry->name;
        auto progress = progressOf(id);

        addPicture(m_content, id, 40.f, H - 80.f, W - 80.f, 38.f);
        centered(entry->pos ? fmt::format("#{} {}", entry->pos, name) : name, H - 62.f, .8f, "bigFont.fnt");
        centered(fmt::format("ID {}   {}", id, STATUS[entry->status]), H - 90.f, .45f);
        int attempts = totalAttempts(*entry);
        centered(progress.known || attempts
            ? fmt::format("Best: {}%   Attempts: {}", progress.percent, attempts)
            : std::string("No progress yet"), H - 118.f, .5f);
        if (!entry->date.empty()) centered("Completed: " + entry->date, H - 143.f, .45f);

        centered("Note", H - 170.f, .45f, "bigFont.fnt");
        auto input = TextInput::create(W - 120.f, "Hard part at 57%...");
        input->setCommonFilter(CommonFilter::Any);
        input->setMaxCharCount(80);
        input->setString(entry->note);
        input->setCallback([id](std::string const& text) {
            if (auto e = findEntry(id)) {
                e->note = text;
                save();
            }
        });
        input->setPosition({W / 2, H - 200.f});
        m_content->addChild(input);

        int lists = static_cast<int>(g_lists.size());
        if (lists > 1) {
            if (m_moveTo >= lists || m_moveTo == g_current) m_moveTo = (g_current + 1) % lists;
            auto step = [this, lists](int dir) {
                do m_moveTo = (m_moveTo + dir + lists) % lists;
                while (m_moveTo == g_current);
                this->later();
            };
            button(menu, "<", W / 2 - 120.f, 82.f, .45f, "GJ_button_04.png", [step] { step(-1); });
            auto target = CCLabelBMFont::create(g_lists[m_moveTo].name.c_str(), "bigFont.fnt");
            target->limitLabelWidth(110.f, .5f, .1f);
            target->setPosition({W / 2 - 45.f, 82.f});
            m_content->addChild(target);
            button(menu, ">", W / 2 + 30.f, 82.f, .45f, "GJ_button_04.png", [step] { step(1); });
            button(menu, "MOVE", W / 2 + 100.f, 82.f, .5f, "GJ_button_02.png", [this, id] { this->moveLevel(id); });
        }

        button(menu, "PLAY", W / 2 - 115.f, 42.f, .65f, "GJ_button_01.png", [this, id] { this->play(id); });
        button(menu, "YOUTUBE", W / 2, 42.f, .65f, "GJ_button_06.png", [name] { openYouTube(name); });
        button(menu, "COPIES", W / 2 + 115.f, 42.f, .65f, "GJ_button_02.png", [this] { this->open(TAB_COPIES); });
    }

    void randomLevel() {
        std::vector<int> ids;
        for (auto const& e : g_lists[g_current].levels) {
            if (e.status == 0) ids.push_back(e.id);
        }
        if (ids.empty()) {
            Notification::create("Nothing in WANT", NotificationIcon::Info)->show();
            return;
        }
        static std::mt19937 rng{std::random_device{}()};
        this->openLevel(ids[rng() % ids.size()]);
    }

    // redraw on the next frame: never delete a button inside its own callback
    void later(bool animate = false) {
        Loader::get()->queueInMainThread([self = Ref(this), animate] {
            if (self->getParent()) self->refresh(animate);
        });
    }

    void header(std::string const& value) {
        this->label(m_content, value, 18.f, H - 24.f, .65f, W - 190.f);
    }

    // menu on the left
    void sidebar() {
        m_side->removeAllChildren();
        auto theme = THEMES[g_look.theme].color;
        auto lighter = [](GLubyte c) { return static_cast<GLubyte>(std::min(255, c + 9)); };
        m_side->addChild(CCLayerColor::create(
            {lighter(theme.r), lighter(theme.g), lighter(theme.b),
             static_cast<GLubyte>(g_look.opacity * 255 / 100)},
            SIDE, H
        ));
        auto menu = menuOn(m_side);

        bool inList = m_tab < TAB_ALL || m_tab == TAB_RENAME
            || ((m_tab == TAB_LEVEL || m_tab == TAB_COPIES) && m_listTab != TAB_ALL);
        bool inCatalog = m_tab == TAB_ALL
            || ((m_tab == TAB_LEVEL || m_tab == TAB_COPIES) && m_listTab == TAB_ALL);

        struct Item { char const* text; int tab; bool active; };
        Item const items[] = {
            {"Lists", 0, inList},
            {"Catalog", TAB_ALL, inCatalog},
            {"Next", TAB_NEXT, m_tab == TAB_NEXT},
            {"Career", TAB_CAREER, m_tab == TAB_CAREER},
            {"Changes", TAB_CHANGES, m_tab == TAB_CHANGES},
            {"Stats", TAB_STATS, m_tab == TAB_STATS},
            {"Settings", TAB_SETTINGS, m_tab == TAB_SETTINGS},
        };
        float y = H - 66.f;
        for (auto const& item : items) {
            auto box = flatBox(SIDE - 14.f, 27.f, item.active ? ACCENT : CARD);
            auto caption = CCLabelBMFont::create(item.text, "bigFont.fnt");
            caption->limitLabelWidth(SIDE - 26.f, .42f, .1f);
            caption->setPosition({(SIDE - 14.f) / 2, 14.f});
            box->addChild(caption, 1);
            int tab = item.tab;
            auto entry = CCMenuItemExt::createSpriteExtra(box, [this, tab](CCMenuItemSpriteExtra*) {
                this->open(tab);
            });
            entry->setPosition({SIDE / 2, y});
            menu->addChild(entry);
            y -= 34.f;
        }
    }

    void refresh(bool animate) {
        m_content->removeAllChildren();
        m_content->stopAllActions();
        m_content->setPosition({SIDE, 0.f});
        if (animate && g_look.anim) {
            m_content->setPosition({SIDE + 30.f, 0.f});
            m_content->runAction(CCEaseExponentialOut::create(CCMoveTo::create(.35f, {SIDE, 0.f})));
        }
        this->sidebar();
        auto menu = menuOn(m_content);

        bool sub = m_tab >= TAB_SETTINGS;
        if (!sub) m_listTab = m_tab;
        m_search->setVisible(!sub);
        m_search->setEnabled(!sub);
        if (sub) {
            if (m_tab == TAB_RENAME || m_tab == TAB_LEVEL || m_tab == TAB_COPIES) {
                button(menu, "BACK", W - 50.f, H - 24.f, .5f, "GJ_button_04.png",
                    [this] { this->open(m_tab == TAB_COPIES ? TAB_LEVEL : m_listTab); });
            }
            if (m_tab == TAB_SETTINGS) {
                this->header("Settings");
                this->settings(menu);
            }
            else if (m_tab == TAB_CHANGES) {
                this->header("Changes");
                this->changes(menu);
            }
            else if (m_tab == TAB_NEXT) {
                this->header("Next level");
                this->next(menu);
            }
            else if (m_tab == TAB_CAREER) {
                this->header("Career");
                this->career(menu);
            }
            else if (m_tab == TAB_STATS) {
                this->header("Stats");
                this->stats();
            }
            else if (m_tab == TAB_RENAME) this->rename(menu);
            else if (m_tab == TAB_COPIES) this->copies(menu);
            else this->details(menu);
            return;
        }

        if (m_tab == TAB_ALL) {
            this->header("All extremes");
            m_levelInfo = levelInfo();
            this->filterBar(menu);
        } else {
            this->header(g_lists[g_current].name);
            char const* tabs[] = {"WANT", "PLAYING", "DONE"};
            for (int i = 0; i < 3; i++) {
                button(menu, tabs[i], 55.f + i * 78.f, H - 56.f, .52f,
                    i == m_tab ? "GJ_button_01.png" : "GJ_button_04.png",
                    [this, i] { m_tab = i; m_page = 0; this->later(true); });
            }
        }

        auto rows = this->visible();
        int pages = std::max(1, (static_cast<int>(rows.size()) + PER_PAGE - 1) / PER_PAGE);
        m_page = std::clamp(m_page, 0, pages - 1);

        // list area
        float const listW = W - 40.f;
        float const listH = H - 134.f;
        float const rowH = 42.f;
        int first = m_page * PER_PAGE;
        int count = std::min(PER_PAGE, static_cast<int>(rows.size()) - first);

        auto scroll = ScrollLayer::create({listW, listH});
        scroll->setPosition({20.f, 62.f});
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
                m_tab == TAB_ALL && g_catalog.empty() ? "Press LOAD to get the list" : "Nothing here yet",
                "bigFont.fnt");
            empty->setScale(.45f);
            empty->setPosition({W / 2, 62.f + listH / 2});
            m_content->addChild(empty);
        }

        // bottom bar
        if (m_tab == TAB_ALL) {
            button(menu, "<", 35.f, 40.f, .6f, "GJ_button_01.png", [this] { m_page--; this->later(true); });
            auto page = CCLabelBMFont::create(fmt::format("{} / {}", m_page + 1, pages).c_str(), "bigFont.fnt");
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
            if (m_tab == 0) {
                button(menu, "RANDOM", 140.f, 40.f, .5f, "GJ_button_02.png", [this] { this->randomLevel(); });
            }
        }

        // list switcher
        button(menu, "<", W / 2 - 70.f, 18.f, .45f, "GJ_button_04.png", [this] { this->switchList(-1); });
        auto name = CCLabelBMFont::create(g_lists[g_current].name.c_str(), "bigFont.fnt");
        name->limitLabelWidth(110.f, .55f, .1f);
        name->setPosition({W / 2, 18.f});
        m_content->addChild(name);
        button(menu, ">", W / 2 + 70.f, 18.f, .45f, "GJ_button_04.png", [this] { this->switchList(1); });

        if (m_tab != TAB_ALL) {
            button(menu, "RENAME", 55.f, 15.f, .45f, "GJ_button_04.png", [this] { this->open(TAB_RENAME); });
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
        if (auto play = PlayLayer::get(); play && play->m_level && play->m_level->m_levelID.value() > 0) {
            auto level = play->m_level;
            int id = level->m_levelID.value();
            std::string levelName = level->m_levelName;
            auto have = findEntry(id);
            auto text = have ? fmt::format("IN LIST: {}", STATUS[have->status]) : std::string("+ THIS LEVEL");
            button(menu, text.c_str(), W / 2, 44.f, .45f, "GJ_button_02.png",
                [this, id, levelName] {
                    if (findEntry(id)) return;
                    int pos = 0;
                    for (auto const& e : g_catalog) {
                        if (e.id == id) { pos = e.pos; break; }
                    }
                    g_lists[g_current].levels.push_back({id, pos, 1, levelName, "", ""});
                    save();
                    this->later();
                });
        }
    }

    CCNode* makeRow(Entry const& e, float width, float height) {
        auto row = CCNode::create();
        row->setContentSize({width, height});
        bool const catalog = m_tab == TAB_ALL || m_tab == TAB_NEXT;

        auto alpha = static_cast<GLubyte>(80 + g_look.opacity * 17 / 10);
        row->addChild(CCLayerColor::create({32, 32, 42, alpha}, width, height));

        addPicture(row, e.id, 0.f, 0.f, width, height);

        // frame and a stripe in the colour of the position
        auto color = rankColor(e.pos);
        auto stripe = CCLayerColor::create({color.r, color.g, color.b, 255}, 4.f, height);
        row->addChild(stripe);
        for (float y : {0.f, height - 1.f}) {
            auto line = CCLayerColor::create({color.r, color.g, color.b, 110}, width, 1.f);
            line->setPosition({0.f, y});
            row->addChild(line);
        }

        bool done = !catalog && e.status == 2;
        auto icon = CCSprite::createWithSpriteFrameName(done ? "GJ_completesIcon_001.png" : "GJ_starsIcon_001.png");
        if (icon) {
            icon->setScale(.7f);
            icon->setPosition({18.f, height / 2});
            if (g_look.anim && !done) icon->runAction(CCRepeatForever::create(CCRotateBy::create(4.f, 360.f)));
            row->addChild(icon);
        }

        // date of completion, or the best percent and attempts from the game
        std::string info = e.date;
        if (info.empty()) {
            int attempts = totalAttempts(e);
            if (attempts > 0) {
                info = fmt::format("{}%  {} att", progressOf(e.id).percent, attempts);
            }
        }

        auto const key = std::to_string(e.id);
        if (catalog && (m_tab == TAB_NEXT || info.empty()) && m_levelInfo.contains(key)) {
            info = infoText(m_levelInfo[key]);
        }

        float x = 34.f;
        float const top = info.empty() ? height / 2 : height * .66f;
        float const right = catalog ? 192.f : 230.f;
        if (e.pos) {
            auto rank = this->label(row, fmt::format("#{}", e.pos), x, top, .42f, 55.f);
            rank->setColor(color);
            x += rank->getScaledContentSize().width + 7.f;
        }
        this->label(row, e.name, x, top, .42f, width - right - x);
        if (!info.empty()) {
            this->label(row, info, 34.f, height * .24f, .28f, width - right - 34.f)->setColor({170, 170, 190});
        }

        auto menu = menuOn(row);
        int id = e.id;
        std::string name = e.name;

        float const playX = catalog ? width - 165.f : width - 200.f;
        float const ytX = catalog ? width - 112.f : width - 158.f;
        button(menu, "PLAY", playX, height / 2, .42f, "GJ_button_01.png", [this, id] { this->play(id); });
        button(menu, "YT", ytX, height / 2, .42f, "GJ_button_06.png", [name] { openYouTube(name); });

        if (catalog) {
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
            button(menu, "INFO", width - 118.f, height / 2, .4f,
                e.note.empty() ? "GJ_button_04.png" : "GJ_button_02.png",
                [this, id] { this->openLevel(id); });
            // tap the status to move WANT -> PLAYING -> DONE
            button(menu, STATUS[e.status], width - 62.f, height / 2, .38f, "GJ_button_01.png", [this, id] {
                if (auto entry = findEntry(id)) {
                    entry->status = (entry->status + 1) % 3;
                    if (entry->status != 2) entry->date.clear();
                }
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
                auto extra = matjson::Value::object();
                for (auto const& v : data) {
                    Entry e;
                    e.id = static_cast<int>(v["level_id"].asInt().unwrapOr(0));
                    e.pos = static_cast<int>(v["position"].asInt().unwrapOr(0));
                    e.name = v["name"].asString().unwrapOr("");
                    if (!e.id || !e.pos || e.name.empty()) continue;
                    rows.push_back(e);

                    // for the Next screen: main list, one player levels only
                    if (v["status"].asString().unwrapOr("") == "Legacy") continue;
                    if (v["two_player"].asBool().unwrapOr(false)) continue;
                    auto info = matjson::Value::object();
                    info["enjoy"] = static_cast<int>(v["edel_enjoyment"].asDouble().unwrapOr(-1.0));
                    info["tier"] = static_cast<int>(v["gddl_tier"].asDouble().unwrapOr(0.0) + .5);
                    auto tags = matjson::Value::array();
                    for (auto const& tag : v["tags"]) {
                        if (tag.isString()) tags.push(tag);
                    }
                    info["tags"] = tags;
                    info["points"] = static_cast<int>(v["points"].asInt().unwrapOr(0));
                    extra[std::to_string(e.id)] = info;
                }
                if (rows.empty()) return;
                g_catalog = std::move(rows);
                Mod::get()->setSavedValue("level-info", extra);
                saveCatalog();
                std::unordered_map<int, int> positions;
                for (auto const& e : g_catalog) positions.try_emplace(e.id, e.pos);
                auto moved = matjson::Value::array();
                std::vector<int> seen;
                for (auto& list : g_lists) {
                    for (auto& e : list.levels) {
                        auto it = positions.find(e.id);
                        if (it == positions.end()) continue;
                        bool fresh = std::find(seen.begin(), seen.end(), e.id) == seen.end();
                        if (fresh && e.pos && e.pos != it->second) {
                            auto item = matjson::Value::object();
                            item["name"] = e.name;
                            item["from"] = e.pos;
                            item["to"] = it->second;
                            item["day"] = today();
                            moved.push(item);
                            seen.push_back(e.id);
                        }
                        e.pos = it->second;
                    }
                }
                // newest first, only the last 60
                auto history = Mod::get()->getSavedValue<matjson::Value>("changes", matjson::Value::array());
                for (auto const& item : history) {
                    if (moved.size() >= 60) break;
                    moved.push(item);
                }
                Mod::get()->setSavedValue("changes", moved);
                Mod::get()->setSavedValue<std::string>("checked-day", today());
                save();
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
static void openJournal() {
    auto scene = CCDirector::get()->getRunningScene();
    if (!scene || scene->getChildByID("popup"_spr)) return;
    auto popup = JournalPopup::create();
    popup->setID("popup"_spr);
    popup->m_noElasticity = true;
    popup->show();
    popup->applyLayout();
}

static CCMenuItemSpriteExtra* journalButton(float scale) {
    auto sprite = CircleButtonSprite::createWithSpriteFrameName("GJ_starsIcon_001.png", 1.f);
    sprite->setScale(scale);
    return CCMenuItemExt::createSpriteExtra(sprite, [](CCMenuItemSpriteExtra*) { openJournal(); });
}

// hotkey: works on every screen; a running level is paused first
$execute {
    listenForKeybindSettingPresses("open-journal", [](Keybind const&, bool down, bool repeat, double) {
        if (!down || repeat) return;
        auto scene = CCDirector::get()->getRunningScene();
        // not during a screen change or while the game is starting
        if (!scene || typeinfo_cast<CCTransitionScene*>(scene) || scene->getChildByType<LoadingLayer>(0)) return;
        if (scene->getChildByID("popup"_spr)) return;
        auto play = PlayLayer::get();
        if (play && !play->m_hasCompletedLevel && !scene->getChildByType<PauseLayer>(0)) {
            play->pauseGame(false);
        }
        openJournal();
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

// what the journal knows about the level being played
struct CardData { int pos = 0; int attempts = 0; int best = 0; int points = 0; std::string name, note; };

static bool cardData(GJGameLevel* level, CardData& out) {
    load();
    int const id = level->m_levelID.value();
    Entry const* found = nullptr;
    for (auto const& list : g_lists) {
        for (auto const& e : list.levels) {
            bool same = id > 0 && e.id == id;
            for (auto const& c : e.copies) same = same || isCopy(c, level);
            if (same && (!found || found->note.empty())) found = &e;
        }
    }
    if (!found) {
        for (auto const& e : g_catalog) {
            if (id > 0 && e.id == id) { found = &e; break; }
        }
    }
    if (!found) return false;

    bool const original = found->id == id;
    out.pos = found->pos;
    out.name = found->name;
    out.note = found->note;
    out.attempts = totalAttempts(*found);
    if (original) {
        // the open level knows more than the saved copy
        out.attempts += std::max(0, level->m_attempts.value() - progressOf(id).attempts);
        out.best = level->m_normalPercent.value();
    } else {
        out.best = progressOf(found->id).percent;
    }
    auto info = levelInfo();
    auto key = std::to_string(found->id);
    if (info.contains(key)) out.points = static_cast<int>(info[key]["points"].asInt().unwrapOr(0));
    return true;
}

static CCNode* infoCard(float width, std::vector<std::string> const& lines) {
    float const height = 10.f + lines.size() * 13.f;
    auto box = flatBox(width, height, CARD);
    float y = height - 11.5f;
    for (size_t i = 0; i < lines.size(); i++) {
        auto l = CCLabelBMFont::create(lines[i].c_str(), "bigFont.fnt");
        l->limitLabelWidth(width - 12.f, i ? .3f : .38f, .1f);
        l->setAnchorPoint({0.f, .5f});
        l->setPosition({6.f, y});
        if (i) l->setColor({190, 190, 210});
        box->addChild(l, 1);
        y -= 13.f;
    }
    return box;
}

class $modify(JournalEndLevelLayer, EndLevelLayer) {
    void customSetup() {
        EndLevelLayer::customSetup();
        auto play = PlayLayer::get();
        if (!play || !play->m_level || play->m_isPracticeMode || play->m_isTestMode) return;
        if (!Mod::get()->getSavedValue<bool>("ui-win-card", true)) return;
        CardData data;
        if (!cardData(play->m_level, data)) return;

        std::vector<std::string> lines;
        lines.push_back(data.pos ? fmt::format("#{} in AREDL", data.pos) : data.name);
        lines.push_back(fmt::format("{} attempts", data.attempts));
        if (data.points) lines.push_back(fmt::format("{:.1f} points", data.points / 10.0));

        auto card = infoCard(92.f, lines);
        card->setPosition({6.f, CCDirector::get()->getWinSize().height / 2 - card->getContentSize().height / 2});
        card->setID("win-card"_spr);
        m_mainLayer->addChild(card, 20);
    }
};

// dark sky and ground in the main menu, the icon stays as it is
class $modify(JournalMenuGameLayer, MenuGameLayer) {
    void update(float dt) {
        MenuGameLayer::update(dt);
        if (!Mod::get()->getSavedValue<bool>("ui-dark-menu", true)) return;
        auto paint = [](CCSprite* sprite, ccColor3B color) {
            if (!sprite) return;
            sprite->setColor(color);
            for (auto child : CCArrayExt<CCNode*>(sprite->getChildren())) {
                if (auto tile = typeinfo_cast<CCSprite*>(child)) tile->setColor(color);
            }
        };
        paint(m_backgroundSprite, {26, 26, 36});
        if (m_groundLayer) {
            paint(m_groundLayer->m_ground1Sprite, {38, 36, 56});
            paint(m_groundLayer->m_ground2Sprite, {52, 48, 80});
        }
    }
};

class $modify(JournalPlayLayer, PlayLayer) {
    void resetLevel() {
        PlayLayer::resetLevel();
        if (!m_isPracticeMode && m_level) countAttempt(m_level);
    }

    void levelComplete() {
        // practice mode and start positions do not count
        bool counts = !m_isPracticeMode && !m_isTestMode;
        int id = m_level ? m_level->m_levelID.value() : 0;
        PlayLayer::levelComplete();
        if (counts && id > 0 && markDone(id)) celebrate();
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

        auto play = PlayLayer::get();
        if (!play || !play->m_level) return;
        if (!Mod::get()->getSavedValue<bool>("ui-pause-card", true)) return;
        CardData data;
        if (!cardData(play->m_level, data)) return;

        std::vector<std::string> lines;
        lines.push_back(data.pos ? fmt::format("#{} {}", data.pos, data.name) : data.name);
        lines.push_back(fmt::format("Best {}%   {} att", data.best, data.attempts));
        if (!data.note.empty()) lines.push_back(data.note);

        auto card = CCNode::create();
        float y = 9.f;
        for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
            auto l = CCLabelBMFont::create(it->c_str(), "bigFont.fnt");
            l->limitLabelWidth(150.f, .28f, .1f);
            l->setAnchorPoint({0.f, .5f});
            l->setPosition({7.f, y});
            l->setOpacity(120);
            card->addChild(l);
            y += 10.f;
        }
        card->setID("pause-card"_spr);
        this->addChild(card, 20);
    }
};
