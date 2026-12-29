#pragma once
#include <Geode/Geode.hpp>
#include <vector>
#include "Planner.hpp"

using namespace geode::prelude;

// Полная копия физического состояния игрока
struct PlayerData {
#define X(f) std::remove_cvref_t<decltype(std::declval<PlayerObject&>().f)> f{};
#include "PlayerFields.inc"
#undef X
    CCPoint pos;
    float rotation = 0, scaleX = 1, scaleY = 1;
    std::vector<RingObject*> rings;

    void capture(PlayerObject* p);
    void apply(PlayerObject* p) const;
};

// Симуляция на скрытых копиях игрока. Физика и столкновения - родные, из игры.
class Simulator : public pf::ISim {
public:
    explicit Simulator(PlayLayer* layer);
    static Simulator* running(); // не nullptr только во время симуляции

    float dt = 0.25f; // шаг физики, берётся из настоящей игры

    void restart() override;
    void save(size_t slot) override;
    void load(size_t slot) override;
    bool step(pf::Action a) override;
    uint64_t key() const override;
    bool finished() const override { return m_world.done; }
    bool isContinuous() const override;
    pf::Pos position() const override;

    // вызываются из хуков
    bool owns(PlayerObject* p) const { return p && (p == m_fake[0] || p == m_fake[1]); }
    void kill() { m_world.dead = true; }
    bool wasUsed(PlayerObject* p, GameObject* o);
    void markUsed(PlayerObject* p, GameObject* o);
    void collide(PlayerObject* p, gd::vector<GameObject*>* objects, int count);
    void setGravity(PlayerObject* p, bool upsideDown);

private:
    struct World {
        bool dual = false, dead = false, done = false;
        bool bounds = false, freeMode = false;
        float floor = 0, height = 0;
        bool held[2] = {false, false};
        std::vector<int> used[2];
    };
    struct Slot {
        PlayerData p[2];
        World w;
    };

    int index(PlayerObject* p) const { return p == m_fake[1] ? 1 : 0; }
    PlayerObject* real(int i) const;
    bool touches(PlayerObject* p, GameObject* o) const;
    void activate(PlayerObject* p, GameObject* o);
    void setMode(PlayerObject* p, GameObjectType mode, GameObject* portal);
    void setDual(PlayerObject* p, bool dual);
    void teleport(PlayerObject* p, TeleportPortalObject* portal);

    PlayLayer* m_layer;
    PlayerObject* m_fake[2] = {nullptr, nullptr};
    World m_world;
    std::vector<Slot> m_slots;
    bool m_twoPlayer = false;
};
