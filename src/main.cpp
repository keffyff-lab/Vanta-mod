#include <Geode/ui/TextInput.hpp>
#include <chrono>
#include <unordered_map>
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
        result.setSpeed(Mod::get()->getSavedValue<double>("multiplier",
            Mod::get()->getSavedValue<int>("speed", 10) / 10.));
        result.hazard = std::clamp(Mod::get()->getSavedValue<int>("hazard",100),25,200);
        result.fps = std::max(-1, Mod::get()->getSavedValue<int>("target-fps", -1));
        result.safe = Mod::get()->getSavedValue<bool>("safe", false);
        result.tabs = Mod::get()->getSavedValue<bool>("show-tabs", true);
        result.showFPS = Mod::get()->getSavedValue<bool>("show-fps", false);
        result.showTaps = Mod::get()->getSavedValue<bool>("show-taps", false);
        result.showBest = Mod::get()->getSavedValue<bool>("show-best", false);
        result.showTime = Mod::get()->getSavedValue<bool>("show-time", true);
        result.hud = Mod::get()->getSavedValue<bool>("hud", false);
        result.noShake = Mod::get()->getSavedValue<bool>("no-shake", false);
        result.noFlash = Mod::get()->getSavedValue<bool>("no-flash", false);
        result.small = Mod::get()->getSavedValue<bool>("small", false);
        result.showHits = Mod::get()->getSavedValue<bool>("hits", true);
        result.cps = std::clamp(Mod::get()->getSavedValue<int>("cps", 6), 2, 15);
        auto mod = Mod::get();
        result.ldm = mod->getSavedValue<bool>("ldm", false);
        result.layout = mod->getSavedValue<bool>("layout", false);
        result.accuracy = mod->getSavedValue<bool>("accuracy", false);
        result.practiceFix = mod->getSavedValue<bool>("fix", false);
        result.hitboxes = mod->getSavedValue<bool>("boxes", false);
        result.deathBoxes = mod->getSavedValue<bool>("death-boxes", false);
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
        struct Shape {
            Ref<GameObject> object;
            float width, height, radius;
            void apply(float factor) const {
                object->m_width = width * factor;
                object->m_height = height * factor;
                object->m_objectRadius = radius * factor;
                object->dirtifyObjectRect();
            }
        };
        std::vector<Shape> shapes;
        int scale = 100;
        bool stepping = false;
        float smoothedFPS = 0;
        float tapTime = 0;
        double stepRemainder = 0;
        unsigned restarts = 0;
        int contacts = 0;
        int damagedTicks = 0;
        int damageTick = -1;
        int firstTick = -1;
        bool debugOverride = false;
        bool oldDebug = false, oldDeath = false;
        std::array<bool,2> held{};
        std::unordered_map<int,std::array<bool,2>> checkpoints;
        std::vector<GameObject*> hidden;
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

    void scaleHazards(int scale) {
        auto& f = *m_fields.self();
        if (f.scale == scale || !m_objects) return;
        if (scale == 100) {
            for (auto const& shape : f.shapes) shape.apply(1.f);
            f.shapes.clear();
        } else {
            if (f.shapes.empty()) {
                for (auto obj : CCArrayExt<GameObject*>(m_objects)) {
                    if (!obj || obj == m_anticheatSpike) continue;
                    if (obj->m_objectType != GameObjectType::Hazard &&
                        obj->m_objectType != GameObjectType::AnimatedHazard) continue;
                    f.shapes.push_back({obj,obj->m_width,obj->m_height,obj->m_objectRadius});
                }
            }
            for (auto const& shape : f.shapes) shape.apply(scale / 100.f);
        }
        f.scale = scale;
    }

    void beforeFrame(float dt) {
        auto& f = *m_fields.self();
        if (!practice() || m_isPaused) f.stepRemainder = 0;
        scaleHazards(options().hazard != 100 && active() ? options().hazard : 100);
        bool boxes = (options().hitboxes || options().deathBoxes) && active();
        if (boxes && !f.debugOverride) {
            f.oldDebug = m_isDebugDrawEnabled;
            f.oldDeath = m_hitboxesOnDeath;
            f.debugOverride = true;
        }
        if (boxes) {
            m_isDebugDrawEnabled = options().hitboxes || f.oldDebug;
            m_hitboxesOnDeath = options().deathBoxes || f.oldDeath;
        } else if (f.debugOverride) {
            m_isDebugDrawEnabled = f.oldDebug;
            m_hitboxesOnDeath = f.oldDeath;
            f.debugOverride = false;
            if (m_debugDrawNode && !shouldDebugDraw()) m_debugDrawNode->clear();
        }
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
        if (f.firstTick < 0) f.firstTick = tick();
        f.best = std::max(f.best, getCurrentPercent());
        auto& opt = options();
        if (dt > 0) f.smoothedFPS = f.smoothedFPS > 0 ? .9f*f.smoothedFPS + .1f/dt : 1.f/dt;
        f.tapTime = std::max(0.f,f.tapTime-dt);
        f.hud->setVisible(opt.hud || opt.showFPS || opt.showTaps || opt.showBest || opt.accuracy);
        f.refresh -= dt;
        if (f.refresh > 0 || !f.hud->isVisible()) return;
        f.refresh = .1f;
        const char* mode = f.mode == Mode::play ? "PLAY" : f.mode == Mode::record ? "REC" :
            f.mode == Mode::taps ? "TAP" : "V";
        std::string text;
        if (opt.hud) {
            text = fmt::format("{}   {:.1f}%   {} taps   {:.3g}x", mode, getCurrentPercent(), f.clicks, opt.speed);
            if (opt.showTime) text += fmt::format("   {:.2f}s",m_gameState.m_levelTime);
            if (opt.showHits) text += fmt::format("   {} hits", f.hits.count);
        }
        if (opt.accuracy) {
            auto total = std::max(1, tick()-f.firstTick+1);
            text += fmt::format("   ACC {:.2f}%",100. * std::max(0,total-f.damagedTicks)/total);
        }
        if (opt.showFPS) text += fmt::format("   {:.0f} FPS",f.smoothedFPS);
        if (opt.showBest) text += fmt::format("   Best {:.1f}%",f.best);
        if (opt.showTaps && f.tapTime > 0) text += "   TAP";
        f.hud->setString(text.c_str());
        f.hud->limitLabelWidth(CCDirector::get()->getWinSize().width*.81f,.3f,.12f);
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

    void storeCheckpoint(CheckpointObject* cp) {
        PlayLayer::storeCheckpoint(cp);
        if (cp && practice()) m_fields->checkpoints[cp->m_uniqueID] = m_fields->held;
    }

    void loadFromCheckpoint(CheckpointObject* cp) {
        PlayLayer::loadFromCheckpoint(cp);
        if (!cp || !options().practiceFix || !active()) return;
        auto& f = *m_fields.self();
        auto saved = f.checkpoints.find(cp->m_uniqueID);
        if (saved == f.checkpoints.end()) return;
        for (int i = 0; i < 2; ++i) {
            if (saved->second[i] || f.held[i]) inject(saved->second[i],bool(i));
        }
    }

    void resetLevel() {
        stopBot();
        ++m_fields->restarts;
        m_fields->stepRemainder = 0;
        m_fields->clicks = 0;
        m_fields->hits = {};
        m_fields->firstTick = m_fields->damageTick = -1;
        m_fields->damagedTicks = 0;
        m_fields->held = {};
        PlayLayer::resetLevel();
    }

    void onQuit() {
        scaleHazards(100);
        stopBot();
        PlayLayer::onQuit();
    }

    void destroyPlayer(PlayerObject* player, GameObject* cause) {
        // Preserve solid surfaces, slope response, portals and all non-death physics.
        if (vanta::preventCollisionDeath(options().noclip, cause != nullptr,
            m_fields->contacts > 0, cause && cause == m_anticheatSpike) && active()) {
            if (m_fields->damageTick != tick()) {
                m_fields->damageTick = tick();
                ++m_fields->damagedTicks;
            }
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
            if (!run->m_isPaused && dt > 0 && run->active() &&
                (options().speed != 1. || options().fps >= 0)) {
                Ref<PlayLayer> keepAlive = run;
                auto& f = *run->m_fields.self();
                auto generation = f.restarts;
                double remaining = dt * options().speed + f.stepRemainder;
                const double step = options().fps > 0 ? 1. / options().fps : 1. / 60.;
                const bool fixed = options().fps > 0;
                f.stepRemainder = 0;
                // Give control back to Android even for extreme multipliers.
                using Clock = std::chrono::steady_clock;
                auto deadline = Clock::now() + std::chrono::milliseconds(8);
                while (remaining > 0 && (!fixed || remaining >= step)) {
                    double slice = std::min(step,remaining);
                    f.stepping = options().fps >= 0;
                    GJBaseGameLayer::update(static_cast<float>(slice));
                    f.stepping = false;
                    remaining -= slice;
                    if (run != VantaRun::current() || f.restarts != generation ||
                        run->m_isPaused || !run->practice() || run->m_levelEndAnimationStarted) return;
                    if (Clock::now() >= deadline) break;
                }
                if (fixed && remaining < step) f.stepRemainder = remaining;
                return;
            }
        }
        GJBaseGameLayer::update(dt);
    }

    double getModifiedDelta(float dt) {
        auto run = runForLayer();
        if (run && run->m_fields->stepping && run->practice() && run->restricted() &&
            m_gameState.m_timeWarp == 1.f && dt > 0) return dt;
        return GJBaseGameLayer::getModifiedDelta(dt);
    }

    int checkCollisions(PlayerObject* player, float dt, bool ignoreDamage) {
        auto run = runForLayer();
        if (!run || !options().noclip || !run->active())
            return GJBaseGameLayer::checkCollisions(player,dt,ignoreDamage);
        ++run->m_fields->contacts;
        int result = GJBaseGameLayer::checkCollisions(player,dt,ignoreDamage);
        --run->m_fields->contacts;
        return result;
    }

    void visit() {
        auto run = runForLayer();
        auto& opt = options();
        if (!run || !(opt.layout || opt.ldm) || !run->active()) {
            GJBaseGameLayer::visit();
            return;
        }
        // Only suppress rendering. Restore visibility immediately after this draw pass.
        auto& hidden = run->m_fields->hidden;
        auto hide = [&](auto const& objects, int count) {
            int n = std::min(count,static_cast<int>(objects.size()));
            for (int i = 0; i < n; ++i) {
                auto obj = objects[i];
                if (!obj || !obj->isVisible()) continue;
                if ((opt.ldm && obj->m_isHighDetail) ||
                    (opt.layout && (obj->m_isDecoration || obj->m_objectType == GameObjectType::Decoration))) {
                    hidden.push_back(obj);
                    obj->CCSprite::setVisible(false);
                }
            }
        };
        hide(m_visibleObjects,m_visibleObjectsCount);
        hide(m_visibleObjects2,m_visibleObjects2Count);
        GJBaseGameLayer::visit();
        for (auto obj : hidden) obj->CCSprite::setVisible(true);
        hidden.clear();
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
            f.held[first] = down;
            if (down) { ++f.clicks; f.tapTime = .16f; }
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
    // Triangulate explicit circles. Some Android renderers draw drawDot as a quad.
    auto disk = [&](float radius, ccColor4F color) {
        std::array<CCPoint,64> rim;
        for (size_t i = 0; i < rim.size(); ++i) {
            float angle = 6.283185307f * i / rim.size();
            rim[i] = CCPoint{radius * std::cos(angle),radius * std::sin(angle)};
        }
        art->drawPolygon(rim.data(),rim.size(),color,0,none);
    };
    disk(18,{.85f,.52f,1,1});
    disk(17.1f,{.18f,.01f,.28f,1});
        CCPoint left[] = {{-12,9},{-6,7.6f},{1,-7.3f},{0,-14}};
        CCPoint bolt[] = {{0,-14},{8.9f,1},{3.1f,-1.5f},{-.6f,-12.5f}};
        CCPoint tip[] = {{0,-2.5f},{6,7.6f},{12,9},{6,.2f}};
        CCPoint gem[] = {{0,7.5f},{2.25f,5.3f},{0,3.1f},{-2.25f,5.3f}};
        art->drawPolygon(left,4,{.77f,.44f,1,1},0,none);
        art->drawPolygon(bolt,4,white,0,none);
        art->drawPolygon(tip,4,white,0,none);
        art->drawPolygon(gem,4,{.12f,.96f,1,1},0,none);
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
        Noclip, Safe, Tabs, Apply, Unlock, DefaultFPS, Reset,
        Record, Play, Stop, Auto, CpsLess, CpsMore,
        Prev, Next, New, Save, Load, Delete,
        Shake, Flash, Stats, Hits, ShowFPS, ShowTaps, Best, Timer,
        Size, Restore, Expand, LDM, Layout, Accuracy, Fix, Boxes, DeathBoxes, ScaleReset, DefaultSize, Close
    };
    Ref<FloatingV> source;
    int page = 0;
    int slot = 0;
    int confirmation = -1;
    std::vector<int> slots;
    static constexpr std::array<char const*,7> names{"Global","Bot","Replays","Visuals","HUD","Level","More"};
    std::array<CCMenu*,7> groups{};
    std::array<CCNode*,7> captions{};
    std::array<NineSlice*,7> tabs{};
    std::array<CCLabelBMFont*,Close+1> values{};
    CCMenuItemSpriteExtra* expand;
    CCLabelBMFont *status, *botInfo, *rate, *slotNumber, *levelName, *slotDetails, *summary, *heading;
    TextInput *speed, *target;
    Slider* slider;
    CCLabelBMFont* scaleText;

    CCMenuItemSpriteExtra* item(CCMenu* menu, CCPoint pos, float width, int tag,
                                SEL_MenuHandler fn, char const* title, ccColor3B tint) {
        auto bg = panel(width,fn == menu_selector(VantaPopup::choose) ? 22 : 26,tint);
        if (title) label(bg,title,{width/2,bg->getContentHeight()/2},.345f);
        auto node = CCMenuItemSpriteExtra::create(bg,this,fn);
        node->setTag(tag);
        node->setPosition(pos);
        menu->addChild(node);
        return node;
    }

    void row(int group, int index, Action action, char const* title, char const* value) {
        auto entry = item(groups[group],{220,181.f-index*(group == 5 ? 24 : 28)},207,action,
                          menu_selector(VantaPopup::click),nullptr,{43,37,61});
        if (group == 5) entry->setScale(.88f);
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
        heading = label(m_mainLayer,"",{202,211},.34f,{190,180,215});
        item(m_buttonMenu,{309,211},30,Close,menu_selector(VantaPopup::click),"X",surface);
        expand = item(m_buttonMenu,{59,170},90,Expand,menu_selector(VantaPopup::click),"Tabs",accent);
        for (int i = 0; i < 7; ++i) {
            auto tab = item(m_buttonMenu,{59,182.f-i*24},90,i,menu_selector(VantaPopup::choose),names[i],surface);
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
        row(0,1,Safe,"Safe Mode","");
        row(0,2,Tabs,"Show Tabs","");
        auto field = [&](char const* title, float y, char const* filter) {
            label(captions[0],title,{119,y},.26f)->setAnchorPoint({0,.5f});
            auto input = TextInput::create(116,"Default");
            input->setFilter(filter);
            input->setMaxCharCount(12);
            input->setScale(.67f);
            input->setPosition({283,y});
            captions[0]->addChild(input);
            return input;
        };
        speed = field("Speedhack",94,"0123456789.,");
        target = field("Physics Bypass",66,"0123456789");
        syncInputs();
        auto small = [&](int group, Action a, float x, float y, float width, char const* title) {
            item(groups[group],{x,y},width,a,menu_selector(VantaPopup::click),title,
                 a == Apply || a == Save || a == Record ? accent : surface);
        };
        small(0,Apply,148,37,62,"Apply");
        small(0,Unlock,219,37,70,"Free");
        small(0,DefaultFPS,291,37,65,"Reset");

        botInfo = label(captions[1],"",{220,189},.3f,violet);
        small(1,Stop,220,163,205,"Disable");
        small(1,Record,167,133,98,"Record");
        small(1,Play,274,133,99,"Playback");
        small(1,Auto,220,103,205,"Auto tap");
        rate = stepper(1,72,CpsLess,CpsMore);
        label(captions[1],"Resume to start",{220,39},.3f,violet);

        slots = Mod::get()->getSavedValue<std::vector<int>>("library");
        slotNumber = stepper(2,175,Prev,Next);
        levelName = label(captions[2],"",{220,145},.41f);
        slotDetails = label(captions[2],"",{220,124},.29f,violet);
        small(2,New,167,94,98,"New");
        small(2,Save,274,94,99,"Save");
        small(2,Load,167,63,98,"Load");
        small(2,Delete,274,63,99,"Delete");
        label(captions[2],"Select with - and +",{220,35},.27f,violet);

        row(3,0,Shake,"No camera shake","");
        row(3,1,Flash,"Reduce flashes","");
        row(3,2,ShowFPS,"Show FPS","");
        row(3,3,ShowTaps,"Show taps","");
        row(5,6,DeathBoxes,"Hitboxes on death","");
        row(3,4,Stats,"Show HUD","");

        row(4,0,Timer,"Timer on HUD","");
        row(4,1,Hits,"Hits on HUD","");
        row(4,2,Best,"Session best","");
        summary = label(captions[4],"",{220,84},.3f,violet);
        small(4,Reset,220,45,205,"Reset tools");

        row(5,0,LDM,"Auto LDM","");
        row(5,1,Layout,"Layout mode","");
        row(5,2,Fix,"Practice fix","");
        row(5,3,Boxes,"Show hitboxes","");
        row(5,4,Accuracy,"Accuracy","");
        row(5,5,ScaleReset,"Hazard size","100%");

        row(6,0,Size,"Icon size","");
        row(6,1,Restore,"Position","Reset");
        scaleText = label(captions[6],"",{220,117},.33f,violet);
        slider = Slider::create(this,menu_selector(VantaPopup::dragScale),.80f);
        slider->setPosition({220,87});
        captions[6]->addChild(slider);
        small(6,DefaultSize,220,48,180,"Restore 100%");
        syncScale();

        status = label(m_mainLayer,"",{169,15},.3f,violet);
        page = std::clamp(Mod::get()->getSavedValue<int>("section4",0),0,6);
        refresh();
        return true;
    }

    void syncInputs() {
        auto number = fmt::format("{:.12f}",options().speed);
        while (number.back() == '0') number.pop_back();
        if (number.back() == '.') number.pop_back();
        speed->setString(number.c_str());
        target->setString(options().fps < 0 ? "" : std::to_string(options().fps).c_str());
    }

    void message(std::string const& msg) {
        status->setString(msg.c_str());
        status->limitLabelWidth(310,.30f,.1f);
    }

    std::string slotKey() const { return fmt::format("replay-{}-",slots.at(slot)); }

    void refresh() {
        auto const& opt = options();
        heading->setString(names[page]);
        expand->setVisible(!opt.tabs);
        for (int i = 0; i < 7; ++i) {
            tabs[i]->getParent()->setVisible(opt.tabs);
            tabs[i]->setColor(page == i ? accent : ccColor3B{45,39,63});
            captions[i]->setVisible(page == i);
            groups[i]->setVisible(page == i);
            groups[i]->setTouchEnabled(page == i);
        }
        slider->m_touchLogic->setTouchEnabled(page == 6);
        speed->setEnabled(page == 0);
        target->setEnabled(page == 0);
        auto toggle = [&](Action a, bool enabled) {
            values[a]->setString(enabled ? "ON" : "OFF");
            values[a]->setColor(enabled ? ccColor3B{113,240,211} : ccColor3B{181,171,199});
        };
        auto run = VantaRun::current();
        toggle(Noclip,opt.noclip);
        toggle(Safe,opt.safe);
        if (run && run->restricted()) {
            values[Safe]->setString("LOCKED");
            values[Safe]->setColor({113,240,211});
        }
        toggle(Tabs,opt.tabs);
        toggle(Shake,opt.noShake);
        toggle(Flash,opt.noFlash);
        toggle(Stats,opt.hud);
        toggle(Hits,opt.showHits);
        toggle(ShowFPS,opt.showFPS);
        toggle(ShowTaps,opt.showTaps);
        toggle(Best,opt.showBest);
        toggle(Timer,opt.showTime);
        toggle(Accuracy,opt.accuracy);
        toggle(LDM,opt.ldm);
        toggle(Layout,opt.layout);
        toggle(Fix,opt.practiceFix);
        toggle(Boxes,opt.hitboxes);
        toggle(DeathBoxes,opt.deathBoxes);
        values[ScaleReset]->setString(fmt::format("{}%",opt.hazard).c_str());
        values[Size]->setString(opt.small ? "Small" : "Normal");
        rate->setString(fmt::format("{} CPS",opt.cps).c_str());
        auto mod = Mod::get();
        if (slots.empty()) {
            slotNumber->setString("Empty");
            levelName->setString("No replays");
            slotDetails->setString("Record, then tap New");
        } else {
            slot = std::clamp(slot,0,static_cast<int>(slots.size())-1);
            auto key = slotKey();
            slotNumber->setString(fmt::format("{} / {}",slot+1,slots.size()).c_str());
            levelName->setString(mod->getSavedValue<std::string>(key+"name").c_str());
            levelName->limitLabelWidth(198,.41f,.15f);
            slotDetails->setString(fmt::format("Take {}   /   {} inputs",slots[slot],
                mod->getSavedValue<int>(key+"count")).c_str());
        }
        message(!guardsReady() ? "Protection unavailable - tools locked" :
            !run || !run->practice() ? "Use Practice Mode in a classic level" :
            run->restricted() ? "No score - exit level for normal play" : "Practice only - no score");
        if (!run) return;
        auto& f = *run->m_fields.self();
        auto mode = f.pending != Mode::idle ? f.pending : f.mode;
        auto desc = mode == Mode::play ? "Playback" : mode == Mode::record ? "Recording" :
                    mode == Mode::taps ? "Auto tap" : "Disabled";
        botInfo->setString(fmt::format("{}  /  {} inputs",desc,f.tape.data.size()).c_str());
        botInfo->limitLabelWidth(200,.3f,.1f);
        if (f.pending != Mode::idle) message(mode == Mode::taps ?
            "Resume to start auto tap" : "Resume to restart from zero");
        summary->setString(fmt::format("{} taps   {} hits   {:.1f}s",f.clicks,f.hits.count,
                           run->m_gameState.m_levelTime).c_str());
        summary->limitLabelWidth(203,.33f,.1f);
    }
    void syncScale() {
        slider->setValue((options().hazard-25)/175.f);
        slider->updateBar();
        scaleText->setString(fmt::format("Hazards   {}%",options().hazard).c_str());
    }

    void dragScale(CCObject*) {
        if (page != 6) return;
        auto& value = options().hazard;
        value = std::clamp(int(std::round(25 + 175 * slider->getValue())),25,200);
        Mod::get()->setSavedValue("hazard",value);
        scaleText->setString(fmt::format("Hazards   {}%",value).c_str());
    }

    void switchPage(int i) {
        speed->defocus();
        target->defocus();
        page = i;
        confirmation = -1;
        Mod::get()->setSavedValue("section4",page);
        refresh();
    }
    void choose(CCObject* sender) { switchPage(static_cast<CCNode*>(sender)->getTag()); }

    void manage(Action action, VantaRun* run) {
        if (!run || run->m_fields->key.empty()) return;
        auto& f = *run->m_fields.self();
        auto mod = Mod::get();
        if (action == Prev || action == Next) {
            if (slots.empty()) return;
            int n = static_cast<int>(slots.size());
            slot = (slot + n + (action == Prev ? -1 : 1)) % n;
            refresh();
            return;
        }
        if (action != New && slots.empty()) { message("Tap New to create a replay first"); return; }
        if (f.mode != Mode::idle || f.pending != Mode::idle) {
            message("Choose Bot - Disable before managing replays");
            return;
        }
        if ((action == Save || action == New) && !f.tape.valid()) {
            message("Record an attempt before saving");
            return;
        }
        if ((action == Save || action == Load) &&
            mod->getSavedValue<std::string>(slotKey()+"level") != f.key) {
            message("Open this level or choose New");
            return;
        }
        if ((action == Save || action == Delete) && confirmation != action) {
            confirmation = action;
            message(action == Save ? "Tap Save again to overwrite" : "Tap Delete again to confirm");
            return;
        }
        confirmation = -1;
        if (action == New) {
            int id = mod->getSavedValue<int>("last-take",0)+1;
            mod->setSavedValue("last-take",id);
            slot = static_cast<int>(slots.size());
            slots.push_back(id);
        }
        auto key = slotKey();
        if (action == Delete) {
            for (auto part : {"name","level","count","data"}) mod->getSaveContainer().erase(key+part);
            slots.erase(slots.begin()+slot);
        } else if (action == Load) {
            vanta::Tape tmp;
            tmp.data = mod->getSavedValue<std::vector<int>>(key+"data");
            if (!tmp.valid()) { message("Invalid recording"); return; }
            f.tape = std::move(tmp);
            mod->setSavedValue(f.key,f.tape.data);
        } else {
            mod->setSavedValue(key+"name",std::string(run->m_level->m_levelName.c_str()));
            mod->setSavedValue(key+"level",f.key);
            mod->setSavedValue(key+"count",int(f.tape.data.size()));
            mod->setSavedValue(key+"data",f.tape.data);
        }
        mod->setSavedValue("library",slots);
        refresh();
        message(action == Delete ? "Replay deleted" : action == Load ?
                "Loaded - choose Bot - Playback" : "Replay saved");
    }

    void click(CCObject* sender) {
        auto action = static_cast<Action>(static_cast<CCNode*>(sender)->getTag());
        if (action == Close) { onClose(sender); return; }
        auto& opt = options();
        auto run = VantaRun::current();
        auto mod = Mod::get();
        if (action != confirmation) confirmation = -1;
        switch (action) {
            case Noclip: opt.noclip = !opt.noclip; break;
            case Safe:
                if (run && run->restricted()) { message("Exit the level to unlock Safe Mode"); return; }
                opt.safe = !opt.safe;
                break;
            case Tabs: case Expand: opt.tabs = !opt.tabs; break;
            case Reset: {
                if (run) run->stopBot();
                bool small = opt.small;
                opt = {};
                opt.small = small;
                syncInputs();
                syncScale();
                break;
            }
            case Apply: {
                double mult = vanta::positiveNumber(speed->getString().c_str());
                std::string input(target->getString().c_str());
                double hz = vanta::positiveNumber(input);
                if (mult <= 0 || (!input.empty() && input != "0" && (hz < 1 || hz > 2147483647.))) {
                    message("Enter a positive speed and valid TPS");
                    return;
                }
                opt.setSpeed(mult);
                opt.fps = input.empty() ? -1 : static_cast<int>(hz);
                speed->defocus();
                target->defocus();
                break;
            }
            case Unlock: opt.fps = 0; target->setString("0"); break;
            case DefaultFPS: opt.fps = -1; opt.speed = 1; syncInputs(); break;
            case Prev: case Next: case New: case Save: case Load: case Delete:
                manage(action,run);
                return;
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
            case ShowFPS: opt.showFPS = !opt.showFPS; break;
            case ShowTaps: opt.showTaps = !opt.showTaps; break;
            case Best: opt.showBest = !opt.showBest; break;
            case Timer: opt.showTime = !opt.showTime; break;
            case Accuracy: opt.accuracy = !opt.accuracy; break;
            case Fix: opt.practiceFix = !opt.practiceFix; break;
            case Layout: opt.layout = !opt.layout; break;
            case LDM: opt.ldm = !opt.ldm; break;
            case Boxes: opt.hitboxes = !opt.hitboxes; break;
            case DeathBoxes: opt.deathBoxes = !opt.deathBoxes; break;
            case ScaleReset: switchPage(6); return;
            case DefaultSize: opt.hazard = 100; syncScale(); break;
            case Size: opt.small = !opt.small; source->redraw(); break;
            case Restore:
                mod->setSavedValue("icon-x",.09f);
                mod->setSavedValue("icon-y",.72f);
                source->restore();
                break;
            default: break;
        }
        mod->setSavedValue("noclip",opt.noclip);
        mod->setSavedValue("multiplier",opt.speed);
        mod->setSavedValue("target-fps",opt.fps);
        mod->setSavedValue("safe",opt.safe);
        mod->setSavedValue("show-tabs",opt.tabs);
        mod->setSavedValue("show-fps",opt.showFPS);
        mod->setSavedValue("show-taps",opt.showTaps);
        mod->setSavedValue("show-time",opt.showTime);
        mod->setSavedValue("show-best",opt.showBest);
        mod->setSavedValue("hud",opt.hud);
        mod->setSavedValue("cps",opt.cps);
        mod->setSavedValue("no-shake",opt.noShake);
        mod->setSavedValue("no-flash",opt.noFlash);
        mod->setSavedValue("small",opt.small);
        mod->setSavedValue("hits",opt.showHits);
        mod->setSavedValue("ldm",opt.ldm);
        mod->setSavedValue("layout",opt.layout);
        mod->setSavedValue("accuracy",opt.accuracy);
        mod->setSavedValue("fix",opt.practiceFix);
        mod->setSavedValue("boxes",opt.hitboxes);
        mod->setSavedValue("death-boxes",opt.deathBoxes);
        mod->setSavedValue("hazard",opt.hazard);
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
