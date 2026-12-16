#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/ui/Notification.hpp>
#include <cmath>
#include <cctype>

#ifdef GEODE_IS_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

using namespace geode::prelude;

// ---------------------------------------------------------------------------
// Shared state
// ---------------------------------------------------------------------------
namespace {
    struct OrbState {
        PlayLayer* owner = nullptr;
        std::vector<GameObject*> orbs;
        bool pressed = false;           // we are currently holding a click
        GameObject* lastTarget = nullptr;
        float lastOrbY = 0.f;
        bool prevMenuKey = false;
        bool prevToggleKey = false;
    };
    OrbState g;

#ifdef GEODE_IS_WINDOWS
    // turn the "toggle-key" setting ("K", "F6", "=", ...) into a Windows virtual-key code
    int parseKey(std::string s) {
        for (auto& c : s) c = (char)std::toupper((unsigned char)c);
        if (s.size() == 1) {
            char c = s[0];
            if (std::isalnum((unsigned char)c)) return c;
            if (c == '=') return VK_OEM_PLUS;
            if (c == '-') return VK_OEM_MINUS;
            if (c == ',') return VK_OEM_COMMA;
            if (c == '.') return VK_OEM_PERIOD;
        }
        if (s.size() >= 2 && s[0] == 'F') {
            try {
                int n = std::stoi(s.substr(1));
                if (n >= 1 && n <= 12) return VK_F1 + (n - 1);
            } catch (...) {}
        }
        return 0;
    }
    bool keyHeld(int vk) {
        return vk != 0 && GetActiveWindow() && (GetAsyncKeyState(vk) & 0x8000);
    }
#endif

    // Send a click through the game's own input path so macro bots (xdBot etc.) see it.
    void sendClick(GJBaseGameLayer* gl, bool down) {
        gl->handleButton(down, 1, true);
    }

    void orbFollowStep(GJBaseGameLayer* gl, float dt) {
        auto pl = PlayLayer::get();
        if (!pl || g.owner != pl || static_cast<GJBaseGameLayer*>(pl) != gl) return;

        auto mod = Mod::get();
        if (!mod->getSettingValue<bool>("enabled")) {
            if (g.pressed) { sendClick(gl, false); g.pressed = false; }
            return;
        }

        auto p = gl->m_player1;
        if (!p || p->m_isDead) { g.pressed = false; return; }

        // a flap is a one-tick pulse: release what we pressed last tick
        bool justReleased = false;
        if (g.pressed) {
            sendClick(gl, false);
            g.pressed = false;
            justReleased = true;
        }
        if (!p->m_isBird) { g.lastTarget = nullptr; return; }

        float range = (float)mod->getSettingValue<int64_t>("range");
        float lockRadius = (float)mod->getSettingValue<int64_t>("lock-radius");
        float px = p->getPositionX();
        float py = p->getPositionY();

        GameObject* target = nullptr;
        float bestAbs = 1e9f, bestDx = 0.f;
        for (auto o : g.orbs) {
            float dx = o->getPositionX() - px;
            if (dx < -lockRadius || dx > range) continue;
            if (std::fabs(dx) < bestAbs) { bestAbs = std::fabs(dx); bestDx = dx; target = o; }
        }
        if (!target) { g.lastTarget = nullptr; return; }

        float orbY = target->getPositionY();
        float orbVy = 0.f;
        if (g.lastTarget == target && dt > 0.f) orbVy = (orbY - g.lastOrbY) / dt;
        g.lastTarget = target;
        g.lastOrbY = orbY;

        bool hitOrb = mod->getSettingValue<bool>("hit-orb");
        bool macroSafe = mod->getSettingValue<bool>("macro-safe");

        // hard lock (teleports the UFO; NOT recordable by a macro, so it is off in macro-safe mode)
        if (!macroSafe && mod->getSettingValue<bool>("lock-mode") && std::fabs(bestDx) <= lockRadius) {
            p->setPositionY(orbY);
            p->m_yVelocity = 0.0;
            if (hitOrb && !justReleased && std::fabs(bestDx) < 18.f) {
                sendClick(gl, true);
                g.pressed = true;
            }
            return;
        }

        // click-only steering: flap toward the orb's center, accounting for the orb's own motion
        if (justReleased) return;
        float dir = p->m_isUpsideDown ? -1.f : 1.f;
        float dy = (orbY - py) * dir;
        float vy = (float)p->m_yVelocity;
        float relVy = vy - orbVy * dir;

        bool flap = false;
        if (dy - relVy * 0.12f > 4.f) flap = true;
        if (hitOrb && std::fabs(bestDx) < 18.f && std::fabs(dy) < 12.f) flap = true;

        if (flap) {
            sendClick(gl, true);
            g.pressed = true;
        }
    }
}

// ---------------------------------------------------------------------------
// Input: run the bot right before each physics step, using real game clicks
// ---------------------------------------------------------------------------
class $modify(OrbFollowBase, GJBaseGameLayer) {
#if GEODE_COMP_GD_VERSION == 22074
    void processCommands(float dt) {
        orbFollowStep(this, dt);
        GJBaseGameLayer::processCommands(dt);
    }
#else
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        orbFollowStep(this, dt);
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
#endif
};

// ---------------------------------------------------------------------------
// Level setup + hotkeys
// ---------------------------------------------------------------------------
class $modify(UfoFollowLayer, PlayLayer) {
    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        g.owner = this;
        g.orbs.clear();
        g.pressed = false;
        g.lastTarget = nullptr;
        int id = (int)Mod::get()->getSettingValue<int64_t>("orb-id");
        for (auto obj : CCArrayExt<GameObject*>(m_objects)) {
            if (obj && obj->m_objectID == id) g.orbs.push_back(obj);
        }
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        g.pressed = false;
        g.lastTarget = nullptr;
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
#ifdef GEODE_IS_WINDOWS
        // "=" opens the menu (pauses the game; the panel is on the pause screen)
        bool menuKey = keyHeld(VK_OEM_PLUS);
        if (menuKey && !g.prevMenuKey) this->pauseGame(false);
        g.prevMenuKey = menuKey;

        // configurable key toggles the mod on/off
        int vk = parseKey(Mod::get()->getSettingValue<std::string>("toggle-key"));
        bool toggleKey = keyHeld(vk);
        if (toggleKey && !g.prevToggleKey) {
            bool now = !Mod::get()->getSettingValue<bool>("enabled");
            Mod::get()->setSettingValue<bool>("enabled", now);
            Notification::create(now ? "UFO Orb Follow: ON" : "UFO Orb Follow: OFF",
                                 now ? NotificationIcon::Success : NotificationIcon::Info, 0.8f)->show();
        }
        g.prevToggleKey = toggleKey;
#endif
    }
};

// ---------------------------------------------------------------------------
// Menu panel shown on the pause screen
// ---------------------------------------------------------------------------
class $modify(OrbFollowPause, PauseLayer) {
    void addOrbRow(CCMenu* menu, char const* text, SEL_MenuHandler cb, bool on, float x, float y, float width) {
        auto label = CCLabelBMFont::create(text, "bigFont.fnt");
        label->setScale(0.38f);
        label->setAnchorPoint({0.f, 0.5f});
        label->setPosition({x - width / 2 + 12.f, y});
        this->addChild(label, 101);

        auto toggler = CCMenuItemToggler::createWithStandardSprites(this, cb, 0.6f);
        toggler->toggle(on);
        toggler->setPosition({x + width / 2 - 24.f, y});
        menu->addChild(toggler);
    }

    void customSetup() {
        PauseLayer::customSetup();

        auto win = CCDirector::get()->getWinSize();
        float w = 230.f, h = 168.f;
        float cx = win.width - w / 2 - 10.f;
        float cy = win.height / 2.f;

        auto bg = CCScale9Sprite::create("square02b_001.png", {0, 0, 80, 80});
        bg->setColor({0, 0, 0});
        bg->setOpacity(140);
        bg->setContentSize({w, h});
        bg->setPosition({cx, cy});
        this->addChild(bg, 100);

        auto title = CCLabelBMFont::create("UFO Orb Follow", "goldFont.fnt");
        title->setScale(0.55f);
        title->setPosition({cx, cy + h / 2 - 16.f});
        this->addChild(title, 101);

        auto menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        this->addChild(menu, 102);

        auto mod = Mod::get();
        addOrbRow(menu, "Enabled", menu_selector(OrbFollowPause::onOrbEnabled),
                  mod->getSettingValue<bool>("enabled"), cx, cy + 36.f, w);
        addOrbRow(menu, "Clicks only (macro)", menu_selector(OrbFollowPause::onOrbMacro),
                  mod->getSettingValue<bool>("macro-safe"), cx, cy + 6.f, w);
        addOrbRow(menu, "Lock on orb", menu_selector(OrbFollowPause::onOrbLock),
                  mod->getSettingValue<bool>("lock-mode"), cx, cy - 24.f, w);
        addOrbRow(menu, "Click orb", menu_selector(OrbFollowPause::onOrbHit),
                  mod->getSettingValue<bool>("hit-orb"), cx, cy - 54.f, w);
    }

    // note: inside a toggler callback isToggled() still holds the state from BEFORE the click
    void onOrbEnabled(CCObject* s) {
        Mod::get()->setSettingValue<bool>("enabled", !static_cast<CCMenuItemToggler*>(s)->isToggled());
    }
    void onOrbMacro(CCObject* s) {
        Mod::get()->setSettingValue<bool>("macro-safe", !static_cast<CCMenuItemToggler*>(s)->isToggled());
    }
    void onOrbLock(CCObject* s) {
        Mod::get()->setSettingValue<bool>("lock-mode", !static_cast<CCMenuItemToggler*>(s)->isToggled());
    }
    void onOrbHit(CCObject* s) {
        Mod::get()->setSettingValue<bool>("hit-orb", !static_cast<CCMenuItemToggler*>(s)->isToggled());
    }
};
