#pragma once
// Обучение на смертях: перебор с возвратом уже на настоящей игре (между попытками).
#include "Planner.hpp"
#include <map>
#include <sstream>
#include <string>

namespace pf {

class Memory : public Bias {
public:
    std::vector<Action> tape; // лучшая запись ввода: tape[тик] = кнопки
    int frontier = 0;         // самая дальняя точка
    int stuck = 0;            // смертей подряд без продвижения
    bool solved = false;      // уровень пройден, tape = макрос

    int rewind() const {
        int k = std::max(1, stuck);
        return std::min(1500, k <= 8 ? 30 * k : 240 + 90 * (k - 8));
    }
    // до этого тика повторяем запись точь-в-точь, дальше думаем
    int replayUntil() const {
        if (solved) return (int)tape.size();
        return std::max(0, std::min((int)tape.size(), frontier - rewind()));
    }

    void onDeath(int tick, std::vector<Action> const& run) {
        solved = false;
        if (tick + 8 < replayUntil()) { // повтор разошёлся с игрой
            frontier = tick;
            ++stuck;
        } else if (tick > frontier + 8) {
            frontier = tick;
            tape = run;
            stuck = 1;
        } else {
            ++stuck;
            if (tick > frontier) { frontier = tick; tape = run; }
        }
        for (int t = std::max(1, tick - 48); t < std::min(tick, (int)run.size()); ++t)
            if (run[t] != run[t - 1]) ++m_taboo[{t, run[t]}];
    }

    int penalty(int tick, Action a) const override {
        int c = 0;
        for (int t = tick - 1; t <= tick + 1; ++t) {
            auto it = m_taboo.find({t, a});
            if (it != m_taboo.end()) c += it->second;
        }
        return c >= 3 ? 2 : (c > 0 ? 1 : 0);
    }
    // если симуляция ошибается (движущиеся объекты и т.п.), пробуем иначе
    Action explore(int tick, Action preferred) const override {
        if (!suspicious(tick)) return preferred;
        uint32_t h = (uint32_t)(tick / 6) * 2654435761u ^ (uint32_t)stuck * 40503u;
        h ^= h >> 13;
        h *= 0x5bd1e995u;
        h ^= h >> 15;
        return (h % 6 == 0) ? Action(preferred ^ 1) : preferred;
    }
    bool suspicious(int tick) const override {
        return stuck >= 3 && tick >= replayUntil() && tick <= frontier + 8;
    }

    std::string serialize() const {
        std::ostringstream o;
        o << "PFB1 " << frontier << ' ' << stuck << ' ' << (solved ? 1 : 0) << ' ';
        for (auto a : tape) o << char('0' + a);
        o << '\n';
        return o.str();
    }
    bool deserialize(std::string const& s) {
        std::istringstream in(s);
        std::string magic, data;
        int f = 0, k = 0, ok = 0;
        if (!(in >> magic >> f >> k >> ok) || magic != "PFB1") return false;
        in >> data;
        std::vector<Action> t;
        for (char c : data) {
            if (c < '0' || c > '3') return false;
            t.push_back(Action(c - '0'));
        }
        tape = std::move(t);
        frontier = f;
        stuck = k;
        solved = ok != 0;
        return true;
    }
    void clear() { *this = Memory{}; }

private:
    std::map<std::pair<int, int>, int> m_taboo;
};

} // namespace pf
