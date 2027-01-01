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

class $modify(VantaRun, PlayLayer) {
    struct Fields {
        vanta::Session session;
        bool checked = false;
        bool safe = false;
    };

    static VantaRun* current() {
        return static_cast<VantaRun*>(PlayLayer::get());
    }

    bool restricted() { return m_fields->session.restricted; }

    bool active() {
        if (!options().enabled() || !m_isPracticeMode || m_isPlatformer) return false;
        if (!m_fields->checked) {
            m_fields->safe = guardsReady();
            m_fields->checked = true;
        }
        return m_fields->safe &&
            m_fields->session.activate(options(), m_isPracticeMode, m_isPlatformer);
    }

    void destroyPlayer(PlayerObject* player, GameObject* cause) {
        // Leave the game's integrity checks and non-collision resets intact.
        if (cause && cause != m_anticheatSpike && options().noclip && active()) return;
        PlayLayer::destroyPlayer(player, cause);
    }

    void levelComplete() {
        if (restricted()) {
            resetLevelFromStart();
            return;
        }
        PlayLayer::levelComplete();
    }
};

class $modify(VantaClock, GJBaseGameLayer) {
    void update(float dt) {
        auto run = VantaRun::current();
        if (run && static_cast<GJBaseGameLayer*>(run) == this && run->active()) dt *= options().speed / 10.f;
        GJBaseGameLayer::update(dt);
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

class VantaPopup final : public Popup {
    CCLabelBMFont* speed = nullptr;
    CCLabelBMFont* state = nullptr;
    NineSlice* toggle = nullptr;
    CCLabelBMFont* status = nullptr;

    bool setup() {
        if (!Popup::init(330, 224)) return false;
        m_noElasticity = true;
        m_bgSprite->setColor(ink);
        m_closeBtn->setVisible(false);
        label(m_mainLayer, "VANTA", {165, 196}, .75f, violet);
        button(m_buttonMenu, this, menu_selector(VantaPopup::close), {302, 196}, 38, "X", surface);
        label(m_mainLayer, "Noclip", {35, 147}, .51f)->setAnchorPoint({0, .5f});
        toggle = panel(92, 38, surface);
        state = label(toggle, "", {46, 19}, .48f);
        auto item = CCMenuItemSpriteExtra::create(toggle, this, menu_selector(VantaPopup::flip));
        item->setPosition({249, 147});
        m_buttonMenu->addChild(item);
        label(m_mainLayer, "Speed", {35, 98}, .51f)->setAnchorPoint({0, .5f});
        button(m_buttonMenu, this, menu_selector(VantaPopup::slower), {160, 98}, 40, "-", surface);
        speed = label(m_mainLayer, "", {218, 98}, .45f, violet);
        button(m_buttonMenu, this, menu_selector(VantaPopup::faster), {275, 98}, 40, "+", surface);
        button(m_buttonMenu, this, menu_selector(VantaPopup::reset), {165, 53}, 120, "Reset", surface);
        status = label(m_mainLayer, "", {165, 17}, .32f, violet);
        refresh();
        return true;
    }

    void refresh() {
        auto const& opt = options();
        state->setString(opt.noclip ? "ON" : "OFF");
        toggle->setColor(opt.noclip ? accent : surface);
        speed->setString(fmt::format("{:.1f}x", opt.speed / 10.f).c_str());
        auto run = VantaRun::current();
        auto message = !guardsReady() ? "Protection unavailable - tools locked" :
            run && run->restricted() ? "No score - exit level for normal play" :
            !run || run->m_isPlatformer ? "Classic levels only" :
            !run->m_isPracticeMode ? "Enter Practice Mode to use tools" :
            opt.enabled() ? "Practice only - no score" : "Practice Mode";
        status->setString(message);
        status->limitLabelWidth(300, .32f, .1f);
    }

    void save() {
        Mod::get()->setSavedValue("noclip", options().noclip);
        Mod::get()->setSavedValue("speed", options().speed);
        refresh();
    }
    void close(CCObject* sender) { onClose(sender); }
    void flip(CCObject*) { options().noclip = !options().noclip; save(); }
    void slower(CCObject*) { options().setSpeed(options().speed - 1); save(); }
    void faster(CCObject*) { options().setSpeed(options().speed + 1); save(); }
    void reset(CCObject*) { options() = {}; save(); }

public:
    static void open() {
        auto popup = new VantaPopup();
        if (!popup->setup()) {
            delete popup;
            return;
        }
        popup->autorelease();
        popup->show();
        popup->m_mainLayer->setScale(.9f);
        popup->m_mainLayer->runAction(CCEaseSineOut::create(CCScaleTo::create(.18f, 1.f)));
    }
};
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
