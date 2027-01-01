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
        result.hud = Mod::get()->getSavedValue<bool>("hud", false);
        result.noShake = Mod::get()->getSavedValue<bool>("no-shake", false);
        result.noFlash = Mod::get()->getSavedValue<bool>("no-flash", false);
        result.moon = Mod::get()->getSavedValue<bool>("moon", false);
        result.small = Mod::get()->getSavedValue<bool>("small", false);
        result.showHits = Mod::get()->getSavedValue<bool>("hits", true);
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
        vanta::Hits hits;
        float best = 0.f;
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
        if (!f.hud || !practice()) {
            if (f.hud) f.hud->setVisible(false);
            return;
        }
        f.best = std::max(f.best, getCurrentPercent());
        f.hud->setVisible(options().hud);
        f.refresh -= dt;
        if (f.refresh > 0 || !f.hud->isVisible()) return;
        f.refresh = .1f;
        const char* mode = f.mode == Mode::play ? "PLAY" : f.mode == Mode::record ? "REC" :
            f.mode == Mode::taps ? "TAP" : "V";
        auto text = fmt::format("{}   {:.1f}%   {:.2f}s   {} taps   {:.1f}x",
            mode, getCurrentPercent(), m_gameState.m_levelTime, f.clicks, options().speed / 10.f);
        if (options().showHits) text += fmt::format("   {} hits", f.hits.count);
        f.hud->setString(text.c_str());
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
        m_fields->hits = {};
        PlayLayer::resetLevel();
    }

    void onQuit() {
        stopBot();
        PlayLayer::onQuit();
    }

    void destroyPlayer(PlayerObject* player, GameObject* cause) {
        // Preserve solid surfaces, slope response, portals and all non-death physics.
        if (cause && cause != m_anticheatSpike && options().noclip && active()) {
            m_fields->hits.contact(tick());
            return;
        }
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

    void applyShake(CCPoint& point) {
        auto run = runForLayer();
        if (run && options().noShake && run->active()) return;
        GJBaseGameLayer::applyShake(point);
    }

    void playFlashEffect(float duration, int flashes, float unknown) {
        auto run = runForLayer();
        if (run && options().noFlash && run->active()) return;
        GJBaseGameLayer::playFlashEffect(duration, flashes, unknown);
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

CCDrawNode* emblem() {
    auto art = CCDrawNode::create();
    const ccColor4F none{0,0,0,0}, white{1,1,1,1};
    if (options().moon) {
        art->drawDot({0,0},18,{.61f,.1f,1,1});
        const ccColor4F dark{.09f,.02f,.14f,1};
        art->drawDot({0,0},17,dark);
        art->drawDot({-1,-1},12,{.71f,.27f,1,1});
        art->drawDot({3.7f,3.7f},10.8f,dark);
        CCPoint star[] = {{7,11},{8,7},{11,6},{8,5},{7,1},{6,5},{3,6},{6,7}};
        for (int i = 0; i < 8; ++i) {
            CCPoint tri[] = {{7,6},star[i],star[(i+1)%8]};
            art->drawPolygon(tri,3,white,0,none);
        }
    } else {
        art->drawDot({0,0},18,{.85f,.52f,1,1});
        art->drawDot({0,0},17.35f,{.18f,.01f,.28f,1});
        CCPoint left[] = {{-12,9},{-6,7.6f},{1,-7.3f},{0,-14}};
        CCPoint bolt[] = {{0,-14},{8.9f,1},{3.1f,-1.5f},{-.6f,-12.5f}};
        CCPoint tip[] = {{0,-2.5f},{6,7.6f},{12,9},{6,.2f}};
        CCPoint gem[] = {{0,7.5f},{2.25f,5.3f},{0,3.1f},{-2.25f,5.3f}};
        art->drawPolygon(left,4,{.77f,.44f,1,1},0,none);
        art->drawPolygon(bolt,4,white,0,none);
        art->drawPolygon(tip,4,white,0,none);
        art->drawPolygon(gem,4,{.12f,.96f,1,1},0,none);
    }
    return art;
}

class FloatingV;
void showMenu(FloatingV* source);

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
    float scale() const { return options().small ? .78f : 1.f; }
public:
    bool modal = false;
    void redraw() {
        auto pos = icon->getPosition();
        icon->removeFromParent();
        icon = emblem();
        icon->setScale(scale());
        addChild(icon);
        place(pos);
    }
    bool init() override {
        if (!CCLayer::init()) return false;
        setID("float"_spr);
        icon = emblem();
        icon->setScale(scale());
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
        if (!run || modal || finger >= 0 || !isVisible()) return false;
        origin = convertToNodeSpace(touch->getLocation());
        initial = icon->getPosition();
        if (origin.getDistance(initial) > 22) return false;
        finger = touch->getID();
        dragged = false;
        icon->setScale(.91f * scale());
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
        icon->setScale(scale());
        if (dragged) {
            auto s = CCDirector::get()->getWinSize();
            Mod::get()->setSavedValue("icon-x", icon->getPositionX() / s.width);
            Mod::get()->setSavedValue("icon-y", icon->getPositionY() / s.height);
        } else {
            showMenu(this);
        }
    }
    void ccTouchCancelled(CCTouch* touch, CCEvent*) override {
        if (touch->getID() == finger) {
            finger = -1;
            icon->setScale(scale());
            place(initial);
        }
    }
};

class VantaPopup final : public Popup {
    enum Action {
        Noclip, Reset, Slow, Fast, Half, Normal, Double,
        Record, Play, Stop, Auto, CpsLess, CpsMore,
        Shake, Flash, Stats, Hits, Style, Size, Restore, Close
    };
    Ref<FloatingV> source;
    int page = 0;
    std::array<CCMenu*,6> groups{};
    std::array<CCNode*,6> captions{};
    std::array<NineSlice*,6> tabs{};
    std::array<CCLabelBMFont*,Close+1> values{};
    CCLabelBMFont *status, *botInfo, *speed, *rate, *summary, *recordBest;

    CCMenuItemSpriteExtra* item(CCMenu* menu, CCPoint pos, float width, int tag,
                                SEL_MenuHandler fn, char const* title, ccColor3B tint) {
        auto bg = panel(width,26,tint);
        if (title) label(bg,title,{width/2,13},.345f);
        auto node = CCMenuItemSpriteExtra::create(bg,this,fn);
        node->setTag(tag);
        node->setPosition(pos);
        menu->addChild(node);
        return node;
    }

    void row(int group, int index, Action action, char const* title, char const* value) {
        auto entry = item(groups[group],{220,166.f-index*32},207,action,
                          menu_selector(VantaPopup::click),nullptr,{43,37,61});
        auto bg = entry->getNormalImage();
        label(bg,title,{10,13},.34f)->setAnchorPoint({0,.5f});
        auto right = label(bg,value,{197,13},.32f,violet);
        right->setAnchorPoint({1,.5f});
        values[action] = right;
    }

    CCLabelBMFont* stepper(int group, float y, Action minus, Action plus) {
        item(groups[group],{136,y},38,minus,menu_selector(VantaPopup::click),"-",surface);
        item(groups[group],{304,y},38,plus,menu_selector(VantaPopup::click),"+",surface);
        return label(captions[group],"",{220,y},.43f,violet);
    }

    bool setup(FloatingV* owner) {
        if (!Popup::init(338,232)) return false;
        source = owner;
        m_noElasticity = true;
        m_closeBtn->setVisible(false);
        m_bgSprite->setColor(ink);
        label(m_mainLayer,"VANTA",{55,211},.46f,violet);
        label(m_mainLayer,"PRACTICE   /   0.3",{202,211},.29f,{190,180,215});
        item(m_buttonMenu,{309,211},30,Close,menu_selector(VantaPopup::click),"X",surface);
        const char* names[] = {"Game","Speed","Bot","Visuals","Stats","Icon"};
        for (int i = 0; i < 6; ++i) {
            auto tab = item(m_buttonMenu,{59,179.f-i*29},90,i,menu_selector(VantaPopup::choose),names[i],surface);
            tabs[i] = static_cast<NineSlice*>(tab->getNormalImage());
            auto menu = CCMenu::create();
            menu->ignoreAnchorPointForPosition(false);
            menu->setContentSize(m_size);
            menu->setPosition(m_size / 2);
            m_mainLayer->addChild(menu,10);
            groups[i] = menu;
            captions[i] = CCNode::create();
            m_mainLayer->addChild(captions[i],11);
        }

        row(0,0,Noclip,"Noclip","");
        label(captions[0],"Solid blocks stay solid",{220,133},.31f,violet);
        label(captions[0],"Collision deaths are ignored",{220,114},.29f);
        row(0,3,Reset,"Reset tools","Reset");
        label(captions[0],"Keeps saved recording",{220,42},.28f,violet);
        speed = stepper(1,166,Slow,Fast);
        row(1,1,Half,"Slow practice","0.5x");
        row(1,2,Normal,"Normal","1.0x");
        row(1,3,Double,"Fast","2.0x");
        label(captions[1],"Range 0.3x to 2.0x",{220,38},.29f,violet);

        botInfo = label(captions[2],"",{220,185},.3f,violet);
        item(groups[2],{166,156},98,Record,menu_selector(VantaPopup::click),"Record",accent);
        item(groups[2],{274,156},98,Play,menu_selector(VantaPopup::click),"Play",surface);
        item(groups[2],{166,124},98,Auto,menu_selector(VantaPopup::click),"Auto tap",surface);
        item(groups[2],{274,124},98,Stop,menu_selector(VantaPopup::click),"Stop",surface);
        rate = stepper(2,89,CpsLess,CpsMore);
        label(captions[2],"Record and Play restart",{220,56},.29f,violet);
        label(captions[2],"from the beginning",{220,40},.29f,violet);

        row(3,0,Shake,"No camera shake","");
        row(3,1,Flash,"Reduce flashes","");
        row(3,2,Stats,"Show HUD","");
        row(3,3,Hits,"Hits on HUD","");
        label(captions[3],"Practice only",{220,38},.29f,violet);

        label(captions[4],"This attempt",{220,168},.34f,violet);
        summary = label(captions[4],"",{220,137},.33f);
        label(captions[4],"Best this practice",{220,96},.34f,violet);
        recordBest = label(captions[4],"",{220,64},.52f);
        label(captions[4],"Hits count prevented deaths",{220,36},.27f,violet);

        row(5,0,Style,"Icon style","");
        row(5,1,Size,"Icon size","");
        row(5,2,Restore,"Position","Reset");
        label(captions[5],"Drag the circle on pause",{220,64},.3f,violet);
        label(captions[5],"Tap to open Vanta",{220,43},.29f);

        status = label(m_mainLayer,"",{169,15},.3f,violet);
        page = std::clamp(Mod::get()->getSavedValue<int>("section",0),0,5);
        refresh();
        return true;
    }

    void refresh() {
        for (int i = 0; i < 6; ++i) {
            tabs[i]->setColor(page == i ? accent : ccColor3B{45,39,63});
            captions[i]->setVisible(page == i);
            groups[i]->setVisible(page == i);
            groups[i]->setTouchEnabled(page == i);
        }
        auto const& opt = options();
        auto toggle = [&](Action a, bool enabled) {
            values[a]->setString(enabled ? "ON" : "OFF");
            values[a]->setColor(enabled ? ccColor3B{113,240,211} : ccColor3B{181,171,199});
        };
        toggle(Noclip,opt.noclip);
        toggle(Shake,opt.noShake);
        toggle(Flash,opt.noFlash);
        toggle(Stats,opt.hud);
        toggle(Hits,opt.showHits);
        values[Style]->setString(opt.moon ? "Moon" : "V");
        values[Size]->setString(opt.small ? "Small" : "Normal");
        speed->setString(fmt::format("{:.1f}x",opt.speed/10.f).c_str());
        rate->setString(fmt::format("{} CPS",opt.cps).c_str());
        auto run = VantaRun::current();
        auto msg = !guardsReady() ? "Protection unavailable - tools locked" :
            !run || !run->practice() ? "Use Practice Mode in a classic level" :
            run->restricted() ? "No score - exit level for normal play" : "Practice only - no score";
        status->setString(msg);
        status->limitLabelWidth(310,.3f,.1f);
        if (!run) return;
        auto& f = *run->m_fields.self();
        auto mode = f.pending != Mode::idle ? f.pending : f.mode;
        auto desc = mode == Mode::play ? "Playback" : mode == Mode::record ? "Recording" :
                    mode == Mode::taps ? "Auto tap" : "Saved";
        botInfo->setString(fmt::format("{}  /  {} inputs",desc,f.tape.data.size()).c_str());
        botInfo->limitLabelWidth(200,.3f,.1f);
        if (f.pending != Mode::idle) status->setString(mode == Mode::taps ?
            "Resume to start auto tap" : "Resume to restart from zero");
        summary->setString(fmt::format("{} taps   {} hits   {:.1f}s",f.clicks,f.hits.count,
                           run->m_gameState.m_levelTime).c_str());
        summary->limitLabelWidth(203,.33f,.1f);
        recordBest->setString(fmt::format("{:.2f}%",f.best).c_str());
    }

    void choose(CCObject* sender) {
        page = static_cast<CCNode*>(sender)->getTag();
        Mod::get()->setSavedValue("section",page);
        refresh();
    }
    void click(CCObject* sender) {
        auto action = static_cast<Action>(static_cast<CCNode*>(sender)->getTag());
        if (action == Close) { onClose(sender); return; }
        auto& opt = options();
        auto run = VantaRun::current();
        auto mod = Mod::get();
        switch (action) {
            case Noclip: opt.noclip = !opt.noclip; break;
            case Reset: {
                if (run) run->stopBot();
                bool moon = opt.moon, small = opt.small;
                opt = {};
                opt.moon = moon;
                opt.small = small;
                break;
            }
            case Slow: opt.setSpeed(opt.speed-1); break;
            case Fast: opt.setSpeed(opt.speed+1); break;
            case Half: opt.setSpeed(5); break;
            case Normal: opt.setSpeed(10); break;
            case Double: opt.setSpeed(20); break;
            case CpsLess: opt.cps = std::max(2,opt.cps-1); break;
            case CpsMore: opt.cps = std::min(15,opt.cps+1); break;
            case Record: case Play: case Stop: case Auto:
                if (!run) return;
                if (action == Play && run->m_fields->tape.data.empty()) {
                    botInfo->setString("Record a run first");
                    return;
                }
                run->request(action == Record ? Mode::record : action == Play ? Mode::play :
                             action == Auto ? Mode::taps : Mode::idle);
                break;
            case Shake: opt.noShake = !opt.noShake; break;
            case Flash: opt.noFlash = !opt.noFlash; break;
            case Stats: opt.hud = !opt.hud; break;
            case Hits: opt.showHits = !opt.showHits; break;
            case Style: opt.moon = !opt.moon; source->redraw(); break;
            case Size: opt.small = !opt.small; source->redraw(); break;
            case Restore:
                mod->setSavedValue("icon-x",.09f);
                mod->setSavedValue("icon-y",.72f);
                source->restore();
                break;
            default: break;
        }
        mod->setSavedValue("noclip",opt.noclip);
        mod->setSavedValue("speed",opt.speed);
        mod->setSavedValue("hud",opt.hud);
        mod->setSavedValue("cps",opt.cps);
        mod->setSavedValue("no-shake",opt.noShake);
        mod->setSavedValue("no-flash",opt.noFlash);
        mod->setSavedValue("moon",opt.moon);
        mod->setSavedValue("small",opt.small);
        mod->setSavedValue("hits",opt.showHits);
        refresh();
    }
    void onClose(CCObject* sender) override {
        source->modal = false;
        Popup::onClose(sender);
    }
public:
    static void open(FloatingV* owner) {
        auto popup = new VantaPopup();
        if (!popup->setup(owner)) {
            delete popup;
            return;
        }
        owner->modal = true;
        popup->autorelease();
        popup->show();
        popup->m_mainLayer->setScale(.94f);
        popup->m_mainLayer->runAction(CCEaseSineOut::create(CCScaleTo::create(.15f,1.f)));
    }
};

void showMenu(FloatingV* source) { VantaPopup::open(source); }
}

void installOverlay(PlayLayer* layer) {
    auto run = static_cast<VantaRun*>(layer);
    auto s = CCDirector::get()->getWinSize();
    auto hud = label(layer,"",{s.width/2,24},.3f,violet);
    hud->setZOrder(200);
    hud->setVisible(false);
    run->m_fields->hud = hud;
}

class $modify(VantaPause, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        if (auto icon = FloatingV::create()) addChild(icon,100);
    }

    void onNormalMode(CCObject* sender) {
        auto run = VantaRun::current();
        if (run && run->restricted()) {
            FLAlertLayer::create("VANTA", "Exit and reopen the level to play in Normal Mode.", "OK")->show();
            return;
        }
        PauseLayer::onNormalMode(sender);
    }
};
