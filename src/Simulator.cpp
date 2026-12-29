#include "Simulator.hpp"
#include <cmath>

namespace {
    Simulator* g_running = nullptr;
    struct Running {
        Simulator* prev = g_running;
        explicit Running(Simulator* s) { g_running = s; }
        ~Running() { g_running = prev; }
    };

    // На время проверки столкновений подменяет потолок/пол на те, что были бы после портала
    struct BoundsGuard {
        GJGameState& g;
        bool freeMode, dualMode, dualStatic;
        CCPoint staticCam, offset;
        float height, target, zoom;

        BoundsGuard(GJGameState& s, bool dual, bool active, bool free, float floor, float h)
            : g(s), freeMode(s.m_isFreeMode), dualMode(s.m_isDualMode),
              dualStatic(s.m_dualStaticCamera), staticCam(s.m_staticCameraActive),
              offset(s.m_cameraOffset), height(s.m_lastModeHeight),
              target(s.m_flyCameraTargetY), zoom(s.m_cameraZoom) {
            g.m_isDualMode = dual;
            if (!active) return;
            g.m_isFreeMode = free;
            g.m_dualStaticCamera = false;
            g.m_staticCameraActive = {0.f, 0.f};
            g.m_cameraOffset = {0.f, 0.f};
            g.m_lastModeHeight = h;
            g.m_flyCameraTargetY = floor + h / 2.f;
            g.m_cameraZoom = 1.f;
        }
        ~BoundsGuard() {
            g.m_isFreeMode = freeMode;
            g.m_isDualMode = dualMode;
            g.m_dualStaticCamera = dualStatic;
            g.m_staticCameraActive = staticCam;
            g.m_cameraOffset = offset;
            g.m_lastModeHeight = height;
            g.m_flyCameraTargetY = target;
            g.m_cameraZoom = zoom;
        }
    };

    void dirty(PlayerObject* p) {
        p->m_isObjectRectDirty = true;
        p->m_isOrientedBoxDirty = true;
    }
}

void PlayerData::capture(PlayerObject* p) {
#define X(f) f = p->f;
#include "PlayerFields.inc"
#undef X
    pos = p->getPosition();
    rotation = p->getRotation();
    scaleX = p->getScaleX();
    scaleY = p->getScaleY();
    rings.clear();
    if (p->m_touchingRings) {
        for (unsigned i = 0; i < p->m_touchingRings->count(); ++i)
            rings.push_back(static_cast<RingObject*>(p->m_touchingRings->objectAtIndex(i)));
    }
}

void PlayerData::apply(PlayerObject* p) const {
    // сначала режим (он меняет хитбокс), потом поля
    if (p->m_isShip != m_isShip) p->toggleFlyMode(m_isShip, true);
    if (p->m_isBird != m_isBird) p->toggleBirdMode(m_isBird, true);
    if (p->m_isBall != m_isBall) p->toggleRollMode(m_isBall, true);
    if (p->m_isDart != m_isDart) p->toggleDartMode(m_isDart, true);
    if (p->m_isRobot != m_isRobot) p->toggleRobotMode(m_isRobot, true);
    if (p->m_isSpider != m_isSpider) p->toggleSpiderMode(m_isSpider, true);
    if (p->m_isSwing != m_isSwing) p->toggleSwingMode(m_isSwing, true);
    if (p->m_vehicleSize != m_vehicleSize) p->togglePlayerScale(m_vehicleSize < 1.f, true);
#define X(f) p->f = f;
#include "PlayerFields.inc"
#undef X
    p->setPosition(pos);
    p->m_position = m_position;
    p->setRotation(rotation);
    p->setScaleX(scaleX);
    p->setScaleY(scaleY);
    p->m_playEffects = false;
    dirty(p);
    if (p->m_touchingRings) {
        p->m_touchingRings->removeAllObjects();
        for (auto ring : rings) p->m_touchingRings->addObject(ring);
    }
}

Simulator* Simulator::running() { return g_running; }

Simulator::Simulator(PlayLayer* layer) : m_layer(layer) {
    for (auto& fake : m_fake) {
        fake = PlayerObject::create(1, 1, layer, layer, true);
        fake->setVisible(false);
        fake->m_playEffects = false;
        layer->m_objectLayer->addChild(fake);
    }
    m_fake[1]->m_isSecondPlayer = true;
}

PlayerObject* Simulator::real(int i) const {
    if (i == 1 && m_layer->m_gameState.m_isDualMode && m_layer->m_player2) return m_layer->m_player2;
    return m_layer->m_player1;
}

void Simulator::restart() {
    Running r(this);
    m_world = World{};
    m_world.dual = m_layer->m_gameState.m_isDualMode;
    m_twoPlayer = m_layer->m_levelSettings->m_twoPlayerMode;
    for (int i = 0; i < 2; ++i) {
        PlayerData d;
        d.capture(real(i));
        m_fake[i]->copyAttributes(real(i));
        d.apply(m_fake[i]);
        auto held = d.m_holdingButtons.find(1);
        m_world.held[i] = held != d.m_holdingButtons.end() && held->second;
    }
}

void Simulator::save(size_t slot) {
    if (slot >= m_slots.size()) m_slots.resize(slot + 1);
    auto& s = m_slots[slot];
    s.p[0].capture(m_fake[0]);
    if (m_world.dual) s.p[1].capture(m_fake[1]);
    s.w = m_world;
}

void Simulator::load(size_t slot) {
    Running r(this);
    auto& s = m_slots[slot];
    s.p[0].apply(m_fake[0]);
    if (s.w.dual) s.p[1].apply(m_fake[1]);
    m_world = s.w;
}

bool Simulator::step(pf::Action a) {
    Running r(this);
    if (m_world.dead) return false;
    int players = m_world.dual ? 2 : 1;

    // порядок тот же, что в игре: ввод -> физика -> столкновения
    for (int i = 0; i < players; ++i) {
        bool want = (a >> (m_twoPlayer ? i : 0)) & 1;
        if (want == m_world.held[i]) continue;
        if (want) m_fake[i]->pushButton(PlayerButton::Jump);
        else m_fake[i]->releaseButton(PlayerButton::Jump);
        m_world.held[i] = want;
    }
    for (int i = 0; i < players; ++i) {
        if (i == 1 && !m_world.dual) break;
        auto p = m_fake[i];
        p->resetTouchedRings(false);
        p->resetCollisionLog(false);
        p->update(dt);
        {
            BoundsGuard guard(m_layer->m_gameState, m_world.dual, m_world.bounds,
                              m_world.freeMode, m_world.floor, m_world.height);
            m_layer->checkCollisions(p, dt, false);
        }
        if (m_world.dead) return false;
        p->updateRotation(dt);
    }
    if (m_layer->m_levelLength > 0 && m_fake[0]->getPositionX() > m_layer->m_levelLength)
        m_world.done = true;
    return true;
}

bool Simulator::isContinuous() const { return m_fake[0]->m_isShip || m_fake[0]->m_isDart; }

pf::Pos Simulator::position() const {
    auto p = m_fake[0]->getPosition();
    return {p.x, p.y};
}

uint64_t Simulator::key() const {
    uint64_t h = 1469598103934665603ull;
    auto add = [&](int64_t v) { h = (h ^ static_cast<uint64_t>(v)) * 1099511628211ull; };
    bool cont = isContinuous();
    for (int i = 0; i < (m_world.dual ? 2 : 1); ++i) {
        auto p = m_fake[i];
        add(std::lround(p->getPositionX()));
        add(std::lround(p->getPositionY() * (cont ? 1 : 2)));
        add(std::lround(p->m_yVelocity * (cont ? 4 : 16)));
        add(p->m_isUpsideDown | p->m_isOnGround << 1 | p->m_jumpBuffered << 2 | p->m_isDashing << 3 |
            p->m_isShip << 4 | p->m_isBird << 5 | p->m_isBall << 6 | p->m_isDart << 7 |
            p->m_isRobot << 8 | p->m_isSpider << 9 | p->m_isSwing << 10 | m_world.held[i] << 11);
        add(std::lround(p->m_vehicleSize * 10));
        add(std::lround(p->m_playerSpeed * 10));
        for (int id : m_world.used[i]) add(id);
        add(p->m_touchingRings ? p->m_touchingRings->count() : 0);
    }
    add(std::lround(m_world.floor));
    return h;
}

bool Simulator::wasUsed(PlayerObject* p, GameObject* o) {
    for (int id : m_world.used[index(p)])
        if (id == o->m_uniqueID) return true;
    return o->hasBeenActivatedByPlayer(real(index(p))); // настоящий игрок: хук пропустит
}

void Simulator::markUsed(PlayerObject* p, GameObject* o) {
    m_world.used[index(p)].push_back(o->m_uniqueID);
}

bool Simulator::touches(PlayerObject* p, GameObject* o) const {
    if (o->m_objectRadius > 0.f) return m_layer->playerCircleCollision(p, o);
    auto objectRect = o->getObjectRect();
    if (!p->getObjectRect().intersectsRect(objectRect)) return false;
    if (!o->m_shouldUseOuterOb) return true;
    o->updateOrientedBox();
    p->updateOrientedBox();
    auto a = o->getOrientedBox();
    auto b = p->getOrientedBox();
    return !a || !b || (a->overlaps1Way(b) && b->overlaps1Way(a));
}

void Simulator::collide(PlayerObject* p, gd::vector<GameObject*>* objects, int count) {
    for (int i = 0; i < count; ++i) {
        GameObject* o = (*objects)[i];
        if (!o || o->m_isGroupDisabled || o->m_isDisabled2) continue;
        switch (o->m_objectType) {
            case GameObjectType::Solid:
            case GameObjectType::Hazard:
            case GameObjectType::AnimatedHazard:
            case GameObjectType::Slope:
            case GameObjectType::Breakable:
            case GameObjectType::Decoration:
            case GameObjectType::CollisionObject:
                continue; // геометрию уже обработала сама игра
            default:
                if (touches(p, o)) activate(p, o);
        }
    }
}

void Simulator::activate(PlayerObject* p, GameObject* o) {
    float speed = 0.f;
    switch (o->m_objectID) {
        case 200: speed = 0.7f; break;
        case 201: speed = 0.9f; break;
        case 202: speed = 1.1f; break;
        case 203: speed = 1.3f; break;
        case 1334: speed = 1.6f; break;
    }
    if (speed > 0.f) {
        for (int i = 0; i < (m_world.dual ? 2 : 1); ++i) m_fake[i]->updateTimeMod(speed, true);
        return;
    }
    auto type = o->m_objectType;
    if (type == GameObjectType::Special) {
        p->touchedObject(o);
        return;
    }
    if (wasUsed(p, o)) return;

    switch (type) {
        case GameObjectType::InverseGravityPortal: setGravity(p, true); break;
        case GameObjectType::NormalGravityPortal: setGravity(p, false); break;
        case GameObjectType::GravityTogglePortal: setGravity(p, !p->m_isUpsideDown); break;
        case GameObjectType::CubePortal:
        case GameObjectType::ShipPortal:
        case GameObjectType::BallPortal:
        case GameObjectType::UfoPortal:
        case GameObjectType::WavePortal:
        case GameObjectType::RobotPortal:
        case GameObjectType::SpiderPortal:
        case GameObjectType::SwingPortal: setMode(p, type, o); break;
        case GameObjectType::RegularSizePortal:
        case GameObjectType::MiniSizePortal:
            p->togglePlayerScale(type == GameObjectType::MiniSizePortal, true);
            p->updatePlayerScale();
            dirty(p);
            break;
        case GameObjectType::DualPortal: setDual(p, true); break;
        case GameObjectType::SoloPortal: setDual(p, false); break;
        case GameObjectType::TeleportPortal:
            teleport(p, static_cast<TeleportPortalObject*>(o));
            break;
        case GameObjectType::YellowJumpPad:
        case GameObjectType::PinkJumpPad:
        case GameObjectType::RedJumpPad:
        case GameObjectType::SpiderPad: {
            int t = static_cast<int>(type);
            p->bumpPlayer(m_layer->getBumpMod(p, t), t, true, o);
            break;
        }
        case GameObjectType::GravityPad: {
            bool inverted = o->isFlipY() != (std::fabs(std::fabs(o->getRotation()) - 180.f) < 1.f);
            if (p->m_isUpsideDown != inverted) return;
            p->propellPlayer(0.8f, true, static_cast<int>(type));
            setGravity(p, !p->m_isUpsideDown);
            break;
        }
        case GameObjectType::YellowJumpRing:
        case GameObjectType::PinkJumpRing:
        case GameObjectType::RedJumpRing:
        case GameObjectType::GravityRing:
        case GameObjectType::GreenRing:
        case GameObjectType::DropRing:
        case GameObjectType::DashRing:
        case GameObjectType::GravityDashRing:
        case GameObjectType::SpiderOrb: {
            auto ring = static_cast<RingObject*>(o);
            p->addToTouchedRings(ring);
            if (!p->isFlying() && !ring->m_claimTouch) p->ringJump(ring, false);
            return; // «использован» отметит хук activatedByPlayer
        }
        default: return; // триггеры, монеты, зеркала: на физику в симуляции не влияют
    }
    markUsed(p, o);
}

void Simulator::setGravity(PlayerObject* p, bool upsideDown) {
    if (p->m_isUpsideDown == upsideDown) return;
    p->flipGravity(upsideDown, true);
    if (m_world.dual) m_fake[1 - index(p)]->flipGravity(!upsideDown, true);
}

void Simulator::setMode(PlayerObject* p, GameObjectType mode, GameObject* portal) {
    using T = GameObjectType;
    if (p->m_isShip && mode != T::ShipPortal) p->toggleFlyMode(false, true);
    if (p->m_isBird && mode != T::UfoPortal) p->toggleBirdMode(false, true);
    if (p->m_isBall && mode != T::BallPortal) p->toggleRollMode(false, true);
    if (p->m_isDart && mode != T::WavePortal) p->toggleDartMode(false, true);
    if (p->m_isRobot && mode != T::RobotPortal) p->toggleRobotMode(false, true);
    if (p->m_isSpider && mode != T::SpiderPortal) p->toggleSpiderMode(false, true);
    if (p->m_isSwing && mode != T::SwingPortal) p->toggleSwingMode(false, true);

    float height = 0.f;
    switch (mode) {
        case T::ShipPortal: if (!p->m_isShip) p->toggleFlyMode(true, true); height = 300; break;
        case T::UfoPortal: if (!p->m_isBird) p->toggleBirdMode(true, true); height = 300; break;
        case T::WavePortal: if (!p->m_isDart) p->toggleDartMode(true, true); height = 300; break;
        case T::SwingPortal: if (!p->m_isSwing) p->toggleSwingMode(true, true); height = 300; break;
        case T::BallPortal: if (!p->m_isBall) p->toggleRollMode(true, true); height = 240; break;
        case T::SpiderPortal: if (!p->m_isSpider) p->toggleSpiderMode(true, true); height = 270; break;
        case T::RobotPortal: if (!p->m_isRobot) p->toggleRobotMode(true, true); break;
        default: break;
    }
    dirty(p);
    if (m_world.dual && height == 0.f) height = 270;

    auto effect = static_cast<EffectGameObject*>(portal);
    m_world.bounds = height > 0.f;
    if (!m_world.bounds) return;
    m_world.freeMode = effect->m_cameraIsFreeMode;
    m_world.height = height;
    float floor = m_layer->getTargetFlyCameraY(portal) - height / 2.f;
    if (!effect->m_cameraDisableGridSnap) floor = std::floor(floor / 30.f) * 30.f;
    m_world.floor = std::max(floor, 90.f);
}

void Simulator::setDual(PlayerObject* p, bool dual) {
    if (dual == m_world.dual) return;
    int i = index(p);
    PlayerData data;
    data.capture(p);
    if (dual) {
        auto other = m_fake[1 - i];
        data.apply(other);
        other->flipGravity(!p->m_isUpsideDown, true);
        m_world.held[1 - i] = m_world.held[i];
        m_world.used[1 - i] = m_world.used[i];
    } else if (i == 1) {
        data.apply(m_fake[0]);
        m_world.held[0] = m_world.held[1];
        m_world.used[0] = m_world.used[1];
    }
    m_world.dual = dual;
}

void Simulator::teleport(PlayerObject* p, TeleportPortalObject* portal) {
    GameObject* target = portal->m_orangePortal;
    if (!target && portal->m_targetGroupID > 0) {
        // берём первый объект группы и не трогаем генератор случайных чисел игры
        auto group = m_layer->getGroup(portal->m_targetGroupID);
        if (group && group->count()) target = static_cast<GameObject*>(group->objectAtIndex(0));
    }
    auto to = m_layer->getPortalTargetPos(portal, target, p);
    p->setPosition(to);
    p->m_position = to;
    dirty(p);
    if (target) markUsed(p, target);
}
