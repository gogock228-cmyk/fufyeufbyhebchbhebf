#include "Bot.hpp"
#include <chrono>
#include <cmath>

namespace {
    Bot* g_bot = nullptr;
    bool flag(char const* key) { return Mod::get()->getSettingValue<bool>(key); }
    int number(char const* key) {
        return static_cast<int>(Mod::get()->getSettingValue<int64_t>(key));
    }
}

Bot* Bot::current() { return g_bot; }

Bot::Bot(PlayLayer* layer) : m_layer(layer), m_sim(layer) {
    g_bot = this;
    auto size = CCDirector::get()->getWinSize();
    m_hud = CCLabelBMFont::create("", "chatFont.fnt");
    m_hud->setAnchorPoint({0.f, 1.f});
    m_hud->setPosition({6.f, size.height - 6.f});
    m_hud->setScale(0.6f);
    m_layer->addChild(m_hud, 1000);
    m_draw = CCDrawNode::create();
    m_layer->m_objectLayer->addChild(m_draw, 10000);

    if (flag("keep-progress")) {
        auto text = utils::file::readString(file());
        if (text && !m_memory.deserialize(text.unwrap()))
            log::warn("Saved bot data is damaged, ignoring");
    }
}

Bot::~Bot() {
    if (g_bot == this) g_bot = nullptr;
}

bool Bot::active() const { return flag("enabled") && !m_layer->m_isPlatformer; }

Bot::SavePath Bot::file() const {
    auto level = m_layer->m_level;
    int id = level->m_levelID.value();
    std::string name = std::to_string(id);
    if (id == 0) { // уровень из редактора
        name = "local_";
        for (unsigned char c : std::string(level->m_levelName))
            name += std::isalnum(c) ? static_cast<char>(c) : '_';
    }
    name += "_v" + std::to_string(level->m_levelVersion) + ".pfb";
    return Mod::get()->getSaveDir() / name;
}

void Bot::store() const {
    if (!flag("keep-progress")) return;
    auto result = utils::file::writeStringSafe(file(), m_memory.serialize());
    if (!result) log::warn("Could not save bot data");
}

void Bot::newAttempt() {
    m_wasOn = active();
    m_used = m_wasOn;
    m_learn = m_wasOn && !m_layer->m_isPracticeMode && !m_layer->m_isTestMode;
    m_replay = m_learn ? m_memory.replayUntil() : 0;
    m_dead = false;
    m_run.clear();
    m_plan = pf::Plan{};
    m_planner.forget();
    m_draw->clear();
    m_held = 0;
    if (m_wasOn) {
        m_sending = true;
        m_layer->handleButton(false, 1, true);
        m_layer->handleButton(false, 1, false);
        m_sending = false;
    }
    updateHud("ready");
}

void Bot::syncEnabled() {
    bool on = active();
    if (on == m_wasOn) return;
    m_wasOn = on;
    m_learn = false; // включили/выключили посреди попытки: не учимся на ней
    m_replay = 0;
    m_plan = pf::Plan{};
    m_planner.forget();
    if (on) m_used = true;
    else {
        press(0);
        m_draw->clear();
        m_hud->setString("");
    }
}

void Bot::beginSearch(int t) {
    pf::Settings set;
    set.variants = number("variants");
    set.horizon = number("horizon");
    set.step = number("decision-step");
    set.center = number("timing-window");
    bool two = m_layer->m_levelSettings->m_twoPlayerMode && m_layer->m_gameState.m_isDualMode;
    m_searchMs = 0;
    m_planner.begin(m_sim, t, m_held, two ? 4 : 2, set, m_plan,
                    m_learn ? &m_memory : nullptr);
}

void Bot::finishSearch() {
    m_plan = m_planner.result();
    drawPath();
}

bool Bot::beforeUpdate() {
    syncEnabled();
    if (!active() || m_dead || m_layer->m_player1->m_isDead) return true;
    int t = tick();
    if (t < m_replay) {
        updateHud("replay");
        return true;
    }
    bool need = !m_plan.covers(t) || t - m_plan.start >= number("recheck");
    if (!m_planner.busy() && !need) return true;
    if (!m_planner.busy()) beginSearch(t);

    bool freeze = flag("freeze-while-thinking");
    auto t0 = std::chrono::steady_clock::now();
    bool done = m_planner.run(freeze ? number("frame-budget") : 0);
    m_searchMs += std::chrono::duration<float, std::milli>(
                      std::chrono::steady_clock::now() - t0).count();
    if (!done) {
        updateHud("thinking");
        return false;
    }
    finishSearch();
    updateHud(m_plan.complete ? "safe" : "DANGER");
    return true;
}

// реальность разошлась с предсказанием (движущиеся объекты, триггеры)
bool Bot::drifted(int t) const {
    int i = t - m_plan.start;
    if (i <= 0 || i > static_cast<int>(m_plan.path.size())) return false;
    auto pos = m_layer->m_player1->getPosition();
    auto const& expect = m_plan.path[i - 1];
    return std::fabs(pos.x - expect.x) > 1.5f || std::fabs(pos.y - expect.y) > 1.5f;
}

void Bot::onTick() {
    syncEnabled();
    if (!active() || m_dead || m_layer->m_player1->m_isDead) return;
    int t = tick();
    pf::Action a = m_held;
    if (t < m_replay && t < static_cast<int>(m_memory.tape.size())) {
        a = m_memory.tape[t];
    } else {
        if (!m_plan.covers(t) || drifted(t)) {
            beginSearch(t);
            m_planner.run(0);
            finishSearch();
        }
        if (m_plan.covers(t)) a = m_plan.at(t);
    }
    press(a);
    if (m_run.empty() && t > 2) m_learn = false; // старт не с начала уровня
    m_run.resize(t + 1, a);
    m_run[t] = a;
}

void Bot::press(pf::Action a) {
    if (a == m_held) return;
    bool two = m_layer->m_levelSettings->m_twoPlayerMode && m_layer->m_gameState.m_isDualMode;
    m_sending = true;
    if ((a ^ m_held) & 1) m_layer->handleButton(a & 1, 1, true);
    if (two && ((a ^ m_held) & 2)) m_layer->handleButton(a & 2, 1, false);
    m_sending = false;
    m_held = a;
}

void Bot::onDeath() {
    if (m_dead || !active()) return;
    m_dead = true;
    ++m_deaths;
    m_planner.cancel();
    if (!m_learn) return;
    m_memory.onDeath(tick(), m_run);
    store();
}

void Bot::onComplete() {
    if (!m_learn || !active()) return;
    m_memory.solved = true;
    m_memory.tape = m_run;
    m_memory.frontier = static_cast<int>(m_run.size());
    store();
    m_dead = true; // уровень закончен, больше не думаем
    Notification::create("Pathfinder: macro saved", NotificationIcon::Success)->show();
}

void Bot::updateHud(char const* state) {
    if (!flag("show-hud")) {
        m_hud->setString("");
        return;
    }
    auto text = fmt::format(
        "PATHFINDER [{}]\nvariants {}/{}   {:.1f} ms\nahead {} ticks\ndeaths {}   replay to {}",
        state, m_plan.variants, number("variants"), m_searchMs, m_plan.actions.size(),
        m_deaths, m_replay);
    m_hud->setString(text.c_str());
}

void Bot::drawPath() {
    m_draw->clear();
    if (!flag("show-path")) return;
    auto color = m_plan.complete ? ccc4f(0.2f, 1.f, 0.3f, 0.9f) : ccc4f(1.f, 0.25f, 0.2f, 0.9f);
    for (size_t i = 4; i < m_plan.path.size(); i += 4) {
        auto const& a = m_plan.path[i - 4];
        auto const& b = m_plan.path[i];
        m_draw->drawSegment({a.x, a.y}, {b.x, b.y}, 0.8f, color);
    }
}
