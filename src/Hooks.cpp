#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/EffectGameObject.hpp>
#include <Geode/modify/EnhancedGameObject.hpp>
#include <Geode/modify/GameObject.hpp>
#include <Geode/modify/HardStreak.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <memory>
#include "Bot.hpp"

namespace {
    Simulator* simFor(PlayerObject* p) {
        auto s = Simulator::running();
        return s && s->owns(p) ? s : nullptr;
    }
    Bot* botFor(GJBaseGameLayer* layer) {
        auto b = Bot::current();
        return b && static_cast<GJBaseGameLayer*>(b->layer()) == layer ? b : nullptr;
    }
    bool safeMode(Bot* b) {
        return b && b->usedThisAttempt() && Mod::get()->getSettingValue<bool>("safe-mode");
    }
    void toggleBot() {
        bool on = !Mod::get()->getSettingValue<bool>("enabled");
        Mod::get()->setSettingValue("enabled", on);
        Notification::create(on ? "Pathfinder ON" : "Pathfinder OFF")->show();
    }
}

$on_mod(Loaded) {
    listenForKeybindSettingPresses("toggle-key",
        [](Keybind const&, bool down, bool repeat, double) {
            if (down && !repeat && PlayLayer::get()) toggleBot();
        });
}

class $modify(PFPlayLayer, PlayLayer) {
    struct Fields {
        std::unique_ptr<Bot> bot;
    };

    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        m_fields->bot = std::make_unique<Bot>(this);
        m_fields->bot->newAttempt();
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        if (m_fields->bot) m_fields->bot->newAttempt();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (auto s = Simulator::running()) { // смерть копии внутри симуляции
            s->kill();
            return;
        }
        if (object == m_anticheatSpike) return PlayLayer::destroyPlayer(player, object);
        auto bot = m_fields->bot.get();
        bool wasTest = m_isTestMode;
        if (safeMode(bot)) m_isTestMode = true; // прогресс не записывается
        PlayLayer::destroyPlayer(player, object);
        m_isTestMode = wasTest;
        if (bot && player->m_isDead) bot->onDeath();
    }

    void levelComplete() {
        auto bot = m_fields->bot.get();
        bool wasTest = m_isTestMode;
        if (bot) bot->onComplete();
        if (safeMode(bot)) m_isTestMode = true;
        PlayLayer::levelComplete();
        m_isTestMode = wasTest;
    }

    void playEndAnimationToPos(CCPoint pos) {
        if (!Simulator::running()) PlayLayer::playEndAnimationToPos(pos);
    }
};

class $modify(PFGameLayer, GJBaseGameLayer) {
    void update(float dt) {
        if (auto bot = botFor(this); bot && bot->active()) {
            m_clickBetweenSteps = false; // ради повторяемости
            m_clickOnSteps = false;
            if (!bot->beforeUpdate()) return;
            dt = std::min(dt, 1.f / 30.f); // после лага не догонять пачкой тиков
        }
        GJBaseGameLayer::update(dt);
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        if (auto bot = botFor(this); bot && !isHalfTick) bot->onTick();
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        auto bot = botFor(this);
        if (bot && bot->active() && !bot->sending() && button == 1 &&
            Mod::get()->getSettingValue<bool>("block-input"))
            return;
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    void collisionCheckObjects(PlayerObject* p, gd::vector<GameObject*>* objects, int count, float dt) {
        auto s = simFor(p);
        if (!s) return GJBaseGameLayer::collisionCheckObjects(p, objects, count, dt);
        gd::vector<GameObject*> solid;
        for (int i = 0; i < count; ++i) {
            auto o = (*objects)[i];
            if (!o) continue;
            auto t = o->m_objectType;
            if (t == GameObjectType::Solid || t == GameObjectType::Hazard ||
                t == GameObjectType::AnimatedHazard || t == GameObjectType::Slope ||
                t == GameObjectType::Breakable)
                solid.push_back(o);
        }
        GJBaseGameLayer::collisionCheckObjects(p, &solid, static_cast<int>(solid.size()), dt);
        s->collide(p, objects, count);
    }

    // ниже: во время симуляции уровень не должен меняться
    void flipGravity(PlayerObject* p, bool flip, bool noEffects) {
        if (auto s = simFor(p)) return s->setGravity(p, flip);
        GJBaseGameLayer::flipGravity(p, flip, noEffects);
    }
    bool canBeActivatedByPlayer(PlayerObject* p, EffectGameObject* o) {
        if (simFor(p)) return false;
        return GJBaseGameLayer::canBeActivatedByPlayer(p, o);
    }
    void playerTouchedRing(PlayerObject* p, RingObject* o) {
        if (!simFor(p)) GJBaseGameLayer::playerTouchedRing(p, o);
    }
    void playerTouchedTrigger(PlayerObject* p, EffectGameObject* o) {
        if (!simFor(p)) GJBaseGameLayer::playerTouchedTrigger(p, o);
    }
    void gameEventTriggered(GJGameEvent event, int material, int playerID) {
        if (!Simulator::running()) GJBaseGameLayer::gameEventTriggered(event, material, playerID);
    }
    void destroyObject(GameObject* o) {
        if (!Simulator::running()) GJBaseGameLayer::destroyObject(o);
    }
};

class $modify(PFEnhanced, EnhancedGameObject) {
    void activatedByPlayer(PlayerObject* p) {
        if (auto s = simFor(p)) return s->markUsed(p, this);
        EnhancedGameObject::activatedByPlayer(p);
    }
    bool hasBeenActivatedByPlayer(PlayerObject* p) {
        if (auto s = simFor(p)) return s->wasUsed(p, this);
        return EnhancedGameObject::hasBeenActivatedByPlayer(p);
    }
};

class $modify(PFEffect, EffectGameObject) {
    void triggerObject(GJBaseGameLayer* layer, int id, gd::vector<int> const* keys) {
        if (!Simulator::running()) EffectGameObject::triggerObject(layer, id, keys);
    }
    void playTriggerEffect() {
        if (!Simulator::running()) EffectGameObject::playTriggerEffect();
    }
};

class $modify(PFObject, GameObject) {
    void playShineEffect() {
        if (!Simulator::running()) GameObject::playShineEffect();
    }
};

class $modify(PFStreak, HardStreak) {
    void addPoint(CCPoint point) {
        if (!Simulator::running()) HardStreak::addPoint(point);
    }
};

class $modify(PFPlayer, PlayerObject) {
    void update(float dt) {
        auto bot = Bot::current(); // узнаём настоящий шаг физики
        if (bot && !Simulator::running() && this == bot->layer()->m_player1) bot->sim().dt = dt;
        PlayerObject::update(dt);
    }
    void incrementJumps() {
        if (!simFor(this)) PlayerObject::incrementJumps();
    }
    void playSpiderDashEffect(CCPoint from, CCPoint to) {
        if (!simFor(this)) PlayerObject::playSpiderDashEffect(from, to);
    }
    void spawnCircle() {
        if (!simFor(this)) PlayerObject::spawnCircle();
    }
    void spawnDualCircle() {
        if (!simFor(this)) PlayerObject::spawnDualCircle();
    }
    void spawnScaleCircle() {
        if (!simFor(this)) PlayerObject::spawnScaleCircle();
    }
    void spawnPortalCircle(ccColor3B color, float radius) {
        if (!simFor(this)) PlayerObject::spawnPortalCircle(color, radius);
    }
    void playBumpEffect(int type, GameObject* object) {
        if (!simFor(this)) PlayerObject::playBumpEffect(type, object);
    }
};

class $modify(PFPause, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        if (!PlayLayer::get()) return;
        auto button = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Bot"), this, menu_selector(PFPause::onBot));
        if (auto menu = this->getChildByID("left-button-menu")) {
            menu->addChild(button);
            menu->updateLayout();
        } else {
            auto own = CCMenu::create();
            own->setPosition({32.f, 32.f});
            own->addChild(button);
            this->addChild(own, 10);
        }
    }
    void onBot(CCObject*) { toggleBot(); }
};
