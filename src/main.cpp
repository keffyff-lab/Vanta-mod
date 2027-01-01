#include "Replay.hpp"
#include "Practice.hpp"
#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/GJGameLevel.hpp>
#include <Geode/modify/GameLevelManager.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/ui/Popup.hpp>

using namespace geode::prelude;

namespace {
vanta::Options& options() {
    static auto value = [] {
        vanta::Options result;
        result.noclip = Mod::get()->getSavedValue<bool>("noclip", false);
        result.setSpeed(Mod::get()->getSavedValue<int>("speed", 10));
        result.hud = Mod::get()->getSavedValue<bool>("hud", true);
        result.cps = std::clamp(Mod::get()->getSavedValue<int>("cps", 6), 2, 15);
        return result;
    }();
    return value;
}

bool guardsReady() {
    auto hooks = Mod::get()->getHooks();
    for (std::string_view required : {
        "PlayLayer::levelComplete", "GJGameLevel::savePercentage",
        "GameLevelManager::updateUserScore", "PauseLayer::onNormalMode",
        "GameLevelManager::getLevelLeaderboard"
    }) {
        if (std::none_of(hooks.begin(), hooks.end(), [required](auto hook) {
            return hook->getDisplayName() == required && hook->isEnabled();
        })) return false;
    }
    return true;
}
}

using vanta::Mode;
void installOverlay(PlayLayer* layer);

class $modify(VantaRun, PlayLayer) {
    struct Fields {
        vanta::Session session;
        bool checked = false;
        bool safe = false;
        Mode mode = Mode::idle;
        Mode pending = Mode::idle;
        bool sending = false;
        vanta::Tape tape;
        std::string key;
        CCLabelBMFont* hud = nullptr;
        float refresh = 0;
        int clicks = 0;
        int nextTap = 0;
    };

    static VantaRun* current() {
        return static_cast<VantaRun*>(PlayLayer::get());
    }

    bool init(GJGameLevel* level, bool replay, bool skip) {
        if (!PlayLayer::init(level, replay, skip)) return false;
        if (!replay && !skip) {
            // Differentiate local levels with the same ID and edited copies.
            uint64_t hash = 14695981039346656037ull;
            for (unsigned char ch : std::string_view(level->m_levelString.c_str())) hash = (hash ^ ch) * 1099511628211ull;
            for (unsigned char ch : std::string_view(level->m_levelName.c_str())) hash = (hash ^ ch) * 1099511628211ull;
            m_fields->key = fmt::format("tape-{}-{}-{}", level->m_levelID.value(), level->m_levelVersion, hash);
            m_fields->tape.data = Mod::get()->getSavedValue<std::vector<int>>(m_fields->key);
            if (!m_fields->tape.valid()) m_fields->tape.data.clear();
            installOverlay(this);
        }
        return true;
    }

    bool restricted() { return m_fields->session.restricted; }
    bool practice() { return m_isPracticeMode && !m_isPlatformer && !m_fields->key.empty(); }
    int tick() { return static_cast<int>(m_gameState.m_currentProgress); }

    bool active() {
        if (!options().enabled() || !practice()) return false;
        if (!m_fields->checked) {
            m_fields->safe = guardsReady();
            m_fields->checked = true;
        }
        return m_fields->safe && m_fields->session.activate(options(), true, false);
    }

    void inject(bool down, bool first) {
        m_fields->sending = true;
        handleButton(down, 1, first);
        m_fields->sending = false;
    }

    void stopBot() {
        auto& f = *m_fields.self();
        auto previous = f.mode;
        f.mode = f.pending = Mode::idle;
        if (previous == Mode::record) {
            if (f.tape.valid()) Mod::get()->setSavedValue(f.key, f.tape.data);
            else {
                f.tape.data = Mod::get()->getSavedValue<std::vector<int>>(f.key);
                if (!f.tape.valid()) f.tape.data.clear();
            }
        }
        f.tape.release([&](bool down, bool first) { inject(down, first); });
    }

    void request(Mode mode) {
        stopBot();
        if (mode == Mode::idle || !practice() || !guardsReady()) return;
        if (mode == Mode::play && !m_fields->tape.valid()) return;
        m_fields->pending = mode;
    }

    void beforeFrame(float dt) {
        auto& f = *m_fields.self();
        if (!practice()) {
            if (f.mode != Mode::idle || f.pending != Mode::idle) stopBot();
        } else if (f.pending != Mode::idle && !m_isPaused) {
            auto mode = f.pending;
            f.pending = Mode::idle;
            if (!guardsReady()) return;
            f.session.restricted = true;
            if (mode != Mode::taps) resetLevelFromStart();
            if (!practice()) return;
            if (mode == Mode::record) f.tape.data.clear();
            f.nextTap = tick();
            f.mode = mode;
        }
        if (!f.hud) return;
        f.hud->setVisible((options().hud && practice()) || f.mode != Mode::idle);
        f.refresh -= dt;
        if (f.refresh > 0 || !f.hud->isVisible()) return;
        f.refresh = .1f;
        const char* mode = f.mode == Mode::play ? "PLAY" : f.mode == Mode::record ? "REC" :
            f.mode == Mode::taps ? "TAP" : "V";
        f.hud->setString(fmt::format("{}   {:.1f}%   {:.2f}s   {} taps   {:.1f}x",
            mode, getCurrentPercent(), m_gameState.m_levelTime, f.clicks, options().speed / 10.f).c_str());
    }

    void botStep() {
        auto& f = *m_fields.self();
        if (f.mode == Mode::idle || m_isPaused) return;
        if (!practice() || !restricted()) { stopBot(); return; }
        if (f.mode == Mode::play) {
            if (!f.tape.advance(tick(), [&](bool down, bool first) { inject(down, first); })) stopBot();
        } else if (f.mode == Mode::taps && tick() >= f.nextTap) {
            f.tape.held[1] = !f.tape.held[1];
            inject(f.tape.held[1], true);
            f.nextTap = tick() + 120 / options().cps;
        }
    }

    void resetLevel() {
        stopBot();
        m_fields->clicks = 0;
        PlayLayer::resetLevel();
    }

    void onQuit() {
        stopBot();
        PlayLayer::onQuit();
    }

    void destroyPlayer(PlayerObject* player, GameObject* cause) {
        if (cause && cause != m_anticheatSpike && options().noclip && active()) return;
        PlayLayer::destroyPlayer(player, cause);
    }

    void levelComplete() {
        if (restricted()) {
            stopBot();
            resetLevelFromStart();
            return;
        }
        PlayLayer::levelComplete();
    }
};

class $modify(VantaClock, GJBaseGameLayer) {
    VantaRun* runForLayer() {
        auto run = VantaRun::current();
        return run && static_cast<GJBaseGameLayer*>(run) == this ? run : nullptr;
    }

    void update(float dt) {
        if (auto run = runForLayer()) {
            run->beforeFrame(dt);
            if (run->active()) dt *= options().speed / 10.f;
        }
        GJBaseGameLayer::update(dt);
    }

    void processCommands(float dt, bool half, bool last) {
        if (auto run = runForLayer()) run->botStep();
        GJBaseGameLayer::processCommands(dt, half, last);
    }

    void handleButton(bool down, int button, bool first) {
        if (auto run = runForLayer(); run && button == 1 && run->practice()) {
            auto& f = *run->m_fields.self();
            if (!f.sending && (f.mode == Mode::play || f.mode == Mode::taps)) return;
            if (!f.sending && f.mode == Mode::record && !f.tape.append(run->tick(), down, first))
                run->stopBot();
            if (down) ++f.clicks;
        }
        GJBaseGameLayer::handleButton(down, button, first);
    }

    void collisionCheckObjects(PlayerObject* player, gd::vector<GameObject*>* objects, int count, float dt) {
        auto run = runForLayer();
        if (!run || !options().noclip || !objects || count <= 0 ||
            static_cast<size_t>(count) > objects->size() || !run->active()) {
            GJBaseGameLayer::collisionCheckObjects(player, objects, count, dt);
            return;
        }
        // Filter this collision pass only. The level's own object list stays intact.
        gd::vector<GameObject*> kept;
        kept.reserve(count);
        for (int i = 0; i < count; ++i) {
            auto obj = (*objects)[i];
            if (!obj) continue;
            auto type = obj->m_objectType;
            if (obj != m_anticheatSpike && (type == GameObjectType::Solid ||
                type == GameObjectType::Slope || type == GameObjectType::Breakable ||
                type == GameObjectType::Hazard || type == GameObjectType::AnimatedHazard)) continue;
            kept.push_back(obj);
        }
        if (!kept.empty()) GJBaseGameLayer::collisionCheckObjects(player, &kept, int(kept.size()), dt);
    }
};

class $modify(VantaProgress, GJGameLevel) {
    void savePercentage(int percent, bool practice, int clicks, int attempts, bool valid) {
        auto run = VantaRun::current();
        if (run && run->m_level == this && run->restricted()) return;
        GJGameLevel::savePercentage(percent, practice, clicks, attempts, valid);
    }
};

class $modify(VantaScores, GameLevelManager) {
    // Level leaderboard requests can carry local progress as well.
    void getLevelLeaderboard(GJGameLevel* level, LevelLeaderboardType type, LevelLeaderboardMode mode) {
        auto run = VantaRun::current();
        if (run && run->restricted()) return;
        GameLevelManager::getLevelLeaderboard(level, type, mode);
    }

    void updateUserScore() {
        auto run = VantaRun::current();
        if (run && run->restricted()) return;
        GameLevelManager::updateUserScore();
    }
};

namespace {
constexpr ccColor3B violet{182, 149, 255};
constexpr ccColor3B ink{24, 21, 36};
constexpr ccColor3B surface{59, 52, 80};
constexpr ccColor3B accent{119, 68, 229};

CCLabelBMFont* label(CCNode* parent, char const* text, CCPoint pos, float scale,
                     ccColor3B color = {255, 255, 255}) {
    auto node = CCLabelBMFont::create(text, "bigFont.fnt");
    node->setScale(scale);
    node->setColor(color);
    node->setPosition(pos);
    parent->addChild(node, 1);
    return node;
}

NineSlice* panel(float width, float height, ccColor3B color) {
    auto node = NineSlice::create("GJ_square01.png");
    node->setScaleMultiplier(.32f);
    node->setContentSize({width, height});
    node->setColor(color);
    return node;
}

CCMenuItemSpriteExtra* button(CCMenu* menu, CCObject* target, SEL_MenuHandler action,
                              CCPoint pos, float width, char const* title, ccColor3B color) {
    auto bg = panel(width, 38, color);
    label(bg, title, {width / 2, 19}, .46f);
    auto item = CCMenuItemSpriteExtra::create(bg, target, action);
    item->setPosition(pos);
    menu->addChild(item);
    return item;
}

CCDrawNode* emblem() {
    auto art = CCDrawNode::create();
    art->drawDot({0, -1}, 20, {.1f,.04f,.25f,.42f});
    art->drawDot({0, 0}, 18, {.72f,.55f,1,1});
    art->drawDot({0, 0}, 16.7f, {.13f,.08f,.24f,1});
    art->drawDot({0, 0}, 14.5f, {.24f,.12f,.46f,1});
    CCPoint left[] = {{-11,7}, {-5,7}, {3,-9}, {-2,-9}};
    CCPoint right[] = {{-2,-9}, {3,-9}, {12,9}, {6,9}};
    art->drawPolygon(left, 4, {.7f,.44f,1,1}, 0, {0,0,0,0});
    art->drawPolygon(right, 4, {.98f,.95f,1,1}, 0, {0,0,0,0});
    art->drawDot({0,7}, 1.65f, {.5f,1,.95f,1});
    return art;
}

class VantaPopup final : public Popup {
    std::array<CCMenu*,4> pages{};
    std::array<CCNode*,4> captions{};
    std::array<NineSlice*,4> tabs{};
    CCLabelBMFont *speed, *noclip, *hud, *status, *bot, *cps, *placement;
    NineSlice *clipBG, *hudBG;
    int page = 0;

    CCLabelBMFont* toggle(CCMenu* menu, NineSlice*& bg, SEL_MenuHandler action) {
        bg = panel(92, 38, surface);
        auto text = label(bg, "", {46,19}, .46f);
        auto item = CCMenuItemSpriteExtra::create(bg, this, action);
        item->setPosition({318,154});
        menu->addChild(item);
        return text;
    }

    bool setup() {
        if (!Popup::init(388, 252)) return false;
        m_noElasticity = true;
        m_bgSprite->setColor(ink);
        m_closeBtn->setVisible(false);
        auto mark = emblem();
        mark->setScale(.84f);
        mark->setPosition({32,224});
        m_mainLayer->addChild(mark, 2);
        label(m_mainLayer, "VANTA", {101,224}, .57f, violet);
        label(m_mainLayer, "LOCAL   /   0.2", {266,224}, .31f, violet);
        button(m_buttonMenu, this, menu_selector(VantaPopup::close), {360,224}, 38, "X", surface);

        const char* names[] = {"Game", "Speed", "Bot", "Display"};
        for (int i = 0; i < 4; ++i) {
            auto tab = button(m_buttonMenu, this, menu_selector(VantaPopup::choose),
                              {67,175.f - 44*i}, 100, names[i], surface);
            tab->setTag(i);
            tabs[i] = static_cast<NineSlice*>(tab->getNormalImage());
            auto menu = CCMenu::create();
            menu->ignoreAnchorPointForPosition(false);
            menu->setContentSize(m_size);
            menu->setPosition(m_size / 2);
            m_mainLayer->addChild(menu, 10);
            pages[i] = menu;
            // CCMenu accepts only menu items. Keep captions in a sibling node.
            captions[i] = CCNode::create();
            m_mainLayer->addChild(captions[i], 11);
        }
        auto game = pages[0];
        label(captions[0], "Noclip", {195,154}, .51f);
        noclip = toggle(game, clipBG, menu_selector(VantaPopup::flip));
        label(captions[0], "Blocks, slopes and hazards", {250,111}, .33f, violet);
        button(game, this, menu_selector(VantaPopup::reset), {250,63}, 185, "Reset tools", surface);

        auto clock = pages[1];
        button(clock, this, menu_selector(VantaPopup::adjust), {164,149}, 46, "-", surface)->setTag(-1);
        speed = label(captions[1], "", {250,149}, .62f, violet);
        button(clock, this, menu_selector(VantaPopup::adjust), {336,149}, 46, "+", surface)->setTag(1);
        for (int i = 0; i < 3; ++i) {
            const char* presets[] = {"0.5x", "1x", "2x"};
            button(clock, this, menu_selector(VantaPopup::preset), {172.f+78*i,88}, 69,
                   presets[i], i == 1 ? accent : surface)->setTag(5 << i);
        }
        label(captions[1], "Simulation speed", {250,49}, .33f, violet);

        auto controls = pages[2];
        bot = label(captions[2], "", {250,184}, .32f, violet);
        button(controls, this, menu_selector(VantaPopup::record), {192,148}, 106, "Record", accent);
        button(controls, this, menu_selector(VantaPopup::play), {309,148}, 106, "Play", surface);
        button(controls, this, menu_selector(VantaPopup::taps), {192,103}, 106, "Auto tap", surface);
        button(controls, this, menu_selector(VantaPopup::stop), {309,103}, 106, "Stop", surface);
        button(controls, this, menu_selector(VantaPopup::rate), {162,58}, 45, "-", surface)->setTag(-1);
        cps = label(captions[2], "", {250,58}, .41f, violet);
        button(controls, this, menu_selector(VantaPopup::rate), {339,58}, 45, "+", surface)->setTag(1);

        auto display = pages[3];
        label(captions[3], "Stats", {195,154}, .51f);
        hud = toggle(display, hudBG, menu_selector(VantaPopup::stats));
        button(display, this, menu_selector(VantaPopup::restore), {250,101}, 200, "Reset icon", surface);
        placement = label(captions[3], "Drag V during play", {250,57}, .36f, violet);
        status = label(m_mainLayer, "", {194,18}, .34f, violet);
        page = std::clamp(Mod::get()->getSavedValue<int>("tab", 0), 0, 3);
        refresh();
        return true;
    }

    void refresh() {
        for (int i = 0; i < 4; ++i) {
            tabs[i]->setColor(page == i ? accent : surface);
            captions[i]->setVisible(page == i);
            pages[i]->setVisible(page == i);
            pages[i]->setTouchEnabled(page == i);
        }
        auto const& opt = options();
        noclip->setString(opt.noclip ? "ON" : "OFF");
        clipBG->setColor(opt.noclip ? accent : surface);
        hud->setString(opt.hud ? "ON" : "OFF");
        hudBG->setColor(opt.hud ? accent : surface);
        speed->setString(fmt::format("{:.1f}x", opt.speed / 10.f).c_str());
        cps->setString(fmt::format("{} CPS", opt.cps).c_str());
        auto run = VantaRun::current();
        auto msg = !guardsReady() ? "Protection unavailable - tools locked" :
            !run || !run->practice() ? "Use Practice Mode in a classic level" :
            run->restricted() ? "No score - exit level for normal play" : "Practice only - no score";
        status->setString(msg);
        status->limitLabelWidth(354, .34f, .1f);
        if (!run) return;
        auto& f = *run->m_fields.self();
        auto mode = f.pending != Mode::idle ? f.pending : f.mode;
        auto desc = mode == Mode::play ? "Playback" : mode == Mode::record ? "Recording" :
                    mode == Mode::taps ? "Auto tap" : "Saved";
        bot->setString(fmt::format("{}  /  {} inputs", desc, f.tape.data.size()).c_str());
        bot->limitLabelWidth(220, .32f, .1f);
        if (f.pending != Mode::idle) status->setString(mode == Mode::taps ?
            "Resume to start auto tap" : "Resume to restart from zero");
    }

    void save() {
        Mod::get()->setSavedValue("noclip", options().noclip);
        Mod::get()->setSavedValue("speed", options().speed);
        Mod::get()->setSavedValue("hud", options().hud);
        Mod::get()->setSavedValue("cps", options().cps);
        refresh();
    }
    void choose(CCObject* sender) {
        page = static_cast<CCNode*>(sender)->getTag();
        Mod::get()->setSavedValue("tab", page);
        refresh();
    }
    void close(CCObject* sender) { onClose(sender); }
    void flip(CCObject*) { options().noclip = !options().noclip; save(); }
    void stats(CCObject*) { options().hud = !options().hud; save(); }
    void adjust(CCObject* sender) { options().setSpeed(options().speed + static_cast<CCNode*>(sender)->getTag()); save(); }
    void preset(CCObject* sender) { options().setSpeed(static_cast<CCNode*>(sender)->getTag()); save(); }
    void rate(CCObject* sender) {
        options().cps = std::clamp(options().cps + static_cast<CCNode*>(sender)->getTag(), 2, 15);
        save();
    }
    void command(Mode mode) {
        auto run = VantaRun::current();
        if (!run) return;
        if (mode == Mode::play && run->m_fields->tape.data.empty()) {
            bot->setString("Record a run first");
            return;
        }
        run->request(mode);
        refresh();
    }
    void reset(CCObject*) { command(Mode::idle); options() = {}; save(); }
    void record(CCObject*) { command(Mode::record); }
    void play(CCObject*) { command(Mode::play); }
    void taps(CCObject*) { command(Mode::taps); }
    void stop(CCObject*) { command(Mode::idle); }
    void restore(CCObject*);

public:
    static void open() {
        auto popup = new VantaPopup();
        if (!popup->setup()) {
            delete popup;
            return;
        }
        popup->autorelease();
        popup->show();
        popup->m_mainLayer->setScale(.93f);
        popup->m_mainLayer->runAction(CCEaseSineOut::create(CCScaleTo::create(.18f, 1.f)));
    }
};

class FloatingV final : public CCLayer {
    CCDrawNode* icon = nullptr;
    int finger = -1;
    CCPoint origin, initial;
    bool dragged = false;

    void place(CCPoint p) {
        auto s = CCDirector::get()->getWinSize();
        icon->setPosition({std::clamp(p.x, 23.f, s.width - 23),
                           std::clamp(p.y, 23.f, s.height - 23)});
    }
public:
    bool init() override {
        if (!CCLayer::init()) return false;
        setID("float"_spr);
        icon = emblem();
        addChild(icon);
        auto s = CCDirector::get()->getWinSize();
        place({s.width * Mod::get()->getSavedValue<float>("icon-x", .09f),
               s.height * Mod::get()->getSavedValue<float>("icon-y", .72f)});
        setTouchEnabled(true);
        return true;
    }
    CREATE_FUNC(FloatingV);
    void restore() {
        auto s = CCDirector::get()->getWinSize();
        place({s.width * .09f, s.height * .72f});
    }
    void registerWithTouchDispatcher() override {
        CCTouchDispatcher::get()->addTargetedDelegate(this, -300, true);
    }
    bool ccTouchBegan(CCTouch* touch, CCEvent*) override {
        auto run = PlayLayer::get();
        if (!run || run->m_isPaused || run->m_levelEndAnimationStarted || finger >= 0) return false;
        origin = convertToNodeSpace(touch->getLocation());
        initial = icon->getPosition();
        if (origin.getDistance(initial) > 22) return false;
        finger = touch->getID();
        dragged = false;
        icon->setScale(.91f);
        return true;
    }
    void ccTouchMoved(CCTouch* touch, CCEvent*) override {
        if (touch->getID() != finger) return;
        auto delta = convertToNodeSpace(touch->getLocation()) - origin;
        if (delta.getLength() > 5) dragged = true;
        if (dragged) place(initial + delta);
    }
    void ccTouchEnded(CCTouch* touch, CCEvent* event) override {
        if (touch->getID() != finger) return;
        ccTouchMoved(touch, event);
        finger = -1;
        icon->setScale(1);
        if (dragged) {
            auto s = CCDirector::get()->getWinSize();
            Mod::get()->setSavedValue("icon-x", icon->getPositionX() / s.width);
            Mod::get()->setSavedValue("icon-y", icon->getPositionY() / s.height);
        } else {
            auto run = PlayLayer::get();
            if (run && !run->m_isPaused) {
                run->pauseGame(false);
                if (run->m_isPaused) VantaPopup::open();
            }
        }
    }
    void ccTouchCancelled(CCTouch* touch, CCEvent*) override {
        if (touch->getID() == finger) {
            finger = -1;
            icon->setScale(1);
            place(initial);
        }
    }
};

void VantaPopup::restore(CCObject*) {
    Mod::get()->setSavedValue("icon-x", .09f);
    Mod::get()->setSavedValue("icon-y", .72f);
    if (auto run = PlayLayer::get()) {
        if (auto node = run->getChildByID("float"_spr)) static_cast<FloatingV*>(node)->restore();
    }
    placement->setString("Position reset");
}
}

void installOverlay(PlayLayer* layer) {
    auto run = static_cast<VantaRun*>(layer);
    auto overlay = FloatingV::create();
    if (!overlay) return;
    layer->addChild(overlay, 200);
    auto s = CCDirector::get()->getWinSize();
    auto hud = label(overlay, "", {s.width / 2, 24}, .31f, violet);
    hud->setVisible(false);
    run->m_fields->hud = hud;
}
class $modify(VantaPause, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto menu = CCMenu::create();
        menu->setID("tools-menu"_spr);
        menu->setPosition({0, 0});
        addChild(menu, 100);
        auto size = CCDirector::get()->getWinSize();
        button(menu, this, menu_selector(VantaPause::openTools),
               {size.width - 61, size.height - 32}, 94, "VANTA", accent);
    }

    void openTools(CCObject*) { VantaPopup::open(); }

    void onNormalMode(CCObject* sender) {
        auto run = VantaRun::current();
        if (run && run->restricted()) {
            FLAlertLayer::create("VANTA", "Exit and reopen the level to play in Normal Mode.", "OK")->show();
            return;
        }
        PauseLayer::onNormalMode(sender);
    }
};
