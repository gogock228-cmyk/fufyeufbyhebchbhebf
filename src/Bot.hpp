#pragma once
#include <Geode/Geode.hpp>
#include "Memory.hpp"
#include "Simulator.hpp"

class Bot {
public:
    using SavePath = std::remove_cvref_t<decltype(std::declval<geode::Mod&>().getSaveDir())>;
    static Bot* current();

    explicit Bot(PlayLayer* layer);
    ~Bot();

    PlayLayer* layer() const { return m_layer; }
    Simulator& sim() { return m_sim; }
    bool active() const;
    bool sending() const { return m_sending; }
    bool usedThisAttempt() const { return m_used; }

    void newAttempt();
    bool beforeUpdate(); // false = заморозить игру на этот кадр (бот думает)
    void onTick();       // перед каждым физическим тиком
    void onDeath();
    void onComplete();

private:
    int tick() const { return static_cast<int>(m_layer->m_gameState.m_currentProgress); }
    void syncEnabled();
    void beginSearch(int t);
    void finishSearch();
    bool drifted(int t) const;
    void press(pf::Action a);
    void store() const;
    SavePath file() const;
    void updateHud(char const* state);
    void drawPath();

    PlayLayer* m_layer;
    Simulator m_sim;
    pf::Planner m_planner;
    pf::Memory m_memory;
    pf::Plan m_plan;
    std::vector<pf::Action> m_run; // ввод текущей попытки
    pf::Action m_held = 0;
    int m_replay = 0, m_deaths = 0;
    float m_searchMs = 0;
    bool m_wasOn = false, m_sending = false, m_used = false;
    bool m_learn = false, m_dead = false;
    CCLabelBMFont* m_hud = nullptr;
    CCDrawNode* m_draw = nullptr;
};
