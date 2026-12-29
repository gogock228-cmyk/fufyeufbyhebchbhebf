#pragma once
// Чистый C++ без зависимостей от игры: поиск безопасной последовательности нажатий.
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include <vector>

namespace pf {

using Action = uint8_t; // бит 0: игрок 1 держит кнопку, бит 1: игрок 2 (только режим 2P)

struct Pos { float x = 0, y = 0; };

struct ISim {
    virtual ~ISim() = default;
    virtual void restart() = 0;          // скопировать текущее состояние игры
    virtual void save(size_t slot) = 0;
    virtual void load(size_t slot) = 0;
    virtual bool step(Action a) = 0;     // один физический тик; false = смерть
    virtual uint64_t key() const = 0;    // квантованный отпечаток состояния
    virtual bool finished() const = 0;
    virtual bool isContinuous() const = 0; // корабль/волна: выгодно не менять кнопку
    virtual Pos position() const = 0;
};

struct Bias { // знания о прошлых смертях
    virtual ~Bias() = default;
    virtual int penalty(int tick, Action a) const = 0; // 0 норма, 1 пробовать последним, 2 запрет
    virtual Action explore(int tick, Action preferred) const = 0;
    virtual bool suspicious(int tick) const = 0;
};

struct Settings {
    int variants = 500; // бюджет тупиков/вариантов на один поиск
    int horizon = 240;  // на сколько тиков вперёд (240 = 1 секунда)
    int step = 4;       // шаг принятия решений
    int center = 10;    // ширина окна центрирования тайминга
};

struct Plan {
    int start = 0;
    std::vector<Action> actions;
    std::vector<Pos> path;
    bool complete = false;
    int variants = 0;
    long simTicks = 0;
    bool covers(int t) const { return t >= start && t < start + (int)actions.size(); }
    Action at(int t) const { return actions[t - start]; }
};

class Planner {
public:
    void begin(ISim& sim, int tick, Action held, int actionCount, Settings set,
               Plan warm, Bias const* bias) {
        m_sim = &sim;
        m_set = set;
        m_set.step = std::max(1, m_set.step);
        m_held = held;
        m_count = actionCount;
        m_warm = std::move(warm);
        m_bias = bias;
        m_best = Plan{};
        m_best.start = tick;
        m_fine = false;
        m_busy = true;
        m_sim->restart();
        m_sim->save(0);
        resetTree();
    }

    // false: вышло время кадра, вызвать ещё раз. true: план готов.
    bool run(double budgetMs) {
        if (!m_busy) return true;
        auto t0 = std::chrono::steady_clock::now();
        unsigned iter = 0;
        while (true) {
            // сначала грубый шаг (2/3 бюджета), затем точный шаг в 1 тик
            int limit = (m_fine || m_set.step == 1) ? m_set.variants
                                                    : std::max(1, m_set.variants * 2 / 3);
            while (!m_stack.empty() && !m_best.complete && m_best.variants < limit) {
                if (budgetMs > 0 && (++iter & 3) == 0) {
                    std::chrono::duration<double, std::milli> d =
                        std::chrono::steady_clock::now() - t0;
                    if (d.count() > budgetMs) return false;
                }
                expand();
            }
            if (m_best.complete || m_fine || m_set.step == 1 || m_best.variants >= m_set.variants)
                break;
            m_fine = true;
            m_set.step = 1;
            resetTree();
        }
        if (m_best.complete) center();
        m_busy = false;
        return true;
    }

    bool busy() const { return m_busy; }
    void cancel() { m_busy = false; }
    void forget() { m_busy = false; m_locked.clear(); }
    Plan const& result() const { return m_best; }

private:
    struct Node {
        int len;
        uint64_t key;
        Action order[4];
        int count, next;
    };

    static uint64_t mix(uint64_t k, int len, Action a) {
        k ^= (uint64_t)len * 0x9E3779B97F4A7C15ull + a * 0xC2B2AE3D27D4EB4Full;
        k ^= k >> 29;
        return k * 0xBF58476D1CE4E5B9ull;
    }

    void resetTree() {
        m_stack.clear();
        m_dead.clear();
        m_cur.clear();
        m_pos.clear();
        m_sim->load(0);
        push(0, m_held);
    }

    void push(int len, Action prev) {
        int tick = m_best.start + len;
        Action first = m_sim->isContinuous() ? prev : Action(0);
        if (m_warm.covers(tick)) first = m_warm.at(tick);
        if (m_bias) first = m_bias->explore(tick, first);
        if (first >= m_count) first = 0;

        Node n{len, mix(m_sim->key(), len, prev), {0, 0, 0, 0}, 0, 0};
        n.order[n.count++] = first;
        for (int a = 0; a < m_count; ++a)
            if (a != first) n.order[n.count++] = Action(a);

        if (m_bias) {
            auto pen = [&](Action a) { return m_bias->penalty(tick, a); };
            std::stable_sort(n.order, n.order + n.count,
                             [&](Action a, Action b) { return pen(a) < pen(b); });
            int allowed = 0;
            while (allowed < n.count && pen(n.order[allowed]) < 2) ++allowed;
            if (allowed > 0) n.count = allowed;
        }
        m_stack.push_back(n);
        m_sim->save(m_stack.size() - 1);
    }

    void keepBest() {
        if (m_cur.size() > m_best.actions.size()) {
            m_best.actions = m_cur;
            m_best.path = m_pos;
        }
    }

    void expand() {
        Node& n = m_stack.back();
        if (n.next >= n.count) {
            m_dead.insert(n.key);
            m_stack.pop_back();
            return;
        }
        Action a = n.order[n.next++];
        int len = n.len;
        m_sim->load(m_stack.size() - 1);
        m_cur.resize(len);
        m_pos.resize(len);

        int tick = m_best.start + len;
        int end = std::min(m_set.horizon, (tick / m_set.step + 1) * m_set.step - m_best.start);
        bool alive = true, done = false;
        while (len < end) {
            ++m_best.simTicks;
            if (!m_sim->step(a)) { alive = false; break; }
            m_cur.push_back(a);
            m_pos.push_back(m_sim->position());
            ++len;
            if (m_sim->finished()) { done = true; break; }
        }
        keepBest();
        if (!alive) { ++m_best.variants; return; }
        if (done || len >= m_set.horizon) {
            m_best.actions = m_cur;
            m_best.path = m_pos;
            m_best.complete = true;
            ++m_best.variants;
            return;
        }
        if (m_dead.count(mix(m_sim->key(), len, a))) { ++m_best.variants; return; }
        push(len, a); // после этого ссылка n недействительна
    }

    // Ставит переключение кнопки в середину безопасного окна (запас по таймингу).
    void center() {
        if (m_set.center <= 0) return;
        auto& a = m_best.actions;
        int n = (int)a.size();
        Action before = m_held;
        for (int i = 0; i < n; before = a[i], ++i) {
            if (a[i] == before) continue;
            int tick = m_best.start + i;
            if (m_locked.count(tick)) continue;
            // нужен запас проверенного пути после переключения
            if (i + m_set.center + 60 > n) return;
            if (m_bias && m_bias->suspicious(tick)) return;
            centerToggle(i, before);
            return;
        }
    }

    void centerToggle(int i, Action before) {
        auto& a = m_best.actions;
        int n = (int)a.size();
        Action after = a[i];
        int next = i + 1;
        while (next < n && a[next] == after) ++next;
        int lo = std::max(-m_set.center, -i);
        int hi = std::min(m_set.center, next - i - 1);
        int base = i + lo;
        size_t slot = (size_t)m_set.horizon + 8;

        m_sim->load(0);
        for (int t = 0; t < base; ++t)
            if (!m_sim->step(a[t])) return;
        m_sim->save(slot);

        auto shifted = [&](int t, int s) -> Action {
            if (t >= i && t < i + s) return before;
            if (t >= i + s && t < i) return after;
            return a[t];
        };
        auto works = [&](int s) {
            ++m_best.variants;
            m_sim->load(slot);
            for (int t = base; t < n; ++t) {
                ++m_best.simTicks;
                if (!m_sim->step(shifted(t, s))) return false;
                if (m_sim->finished()) break;
            }
            return true;
        };
        int okLo = 0, okHi = 0;
        while (okHi < hi && works(okHi + 1)) ++okHi;
        while (okLo > lo && works(okLo - 1)) --okLo;
        int mid = (okLo + okHi) / 2;
        m_locked.insert(m_best.start + i + mid);
        if (mid == 0) return;

        std::vector<Action> moved = a;
        for (int t = base; t < n; ++t) moved[t] = shifted(t, mid);
        a = std::move(moved);
        m_sim->load(slot);
        for (int t = base; t < n; ++t) {
            if (!m_sim->step(a[t])) break;
            m_best.path[t] = m_sim->position();
        }
    }

    ISim* m_sim = nullptr;
    Bias const* m_bias = nullptr;
    Settings m_set;
    Plan m_best, m_warm;
    Action m_held = 0;
    int m_count = 2;
    bool m_busy = false, m_fine = false;
    std::vector<Node> m_stack;
    std::vector<Action> m_cur;
    std::vector<Pos> m_pos;
    std::unordered_set<uint64_t> m_dead;
    std::unordered_set<int> m_locked;
};

} // namespace pf
