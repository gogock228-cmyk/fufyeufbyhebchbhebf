// Проверка поиска на игрушечной физике: g++ -std=c++20 -O2 tests/test_core.cpp -o t && ./t
#include "../src/Memory.hpp"
#include <cmath>
#include <cstdio>
#include <map>

struct Toy : pf::ISim {
    struct S { int t = 0; float y = 0, v = 0; } s, origin;
    bool ship = false;
    std::map<size_t, S> slots;
    void restart() override { s = origin; }
    void save(size_t i) override { slots[i] = s; }
    void load(size_t i) override { s = slots.at(i); }
    bool step(pf::Action a) override {
        if (ship) {
            s.v += (a & 1) ? 0.08f : -0.08f;
            s.v = std::fmax(-2.f, std::fmin(2.f, s.v));
            s.y += s.v; ++s.t;
            float mid = 60 + 35 * std::sin(s.t / 70.f); // извилистый коридор
            return std::fabs(s.y - mid) < 32;
        }
        if (s.y == 0 && (a & 1)) s.v = 4.f;
        s.y += s.v; s.v -= 0.16f; ++s.t;
        if (s.y <= 0) { s.y = 0; s.v = 0; }
        for (int spike : {90, 160, 225, 420})   // шипы
            if (s.t >= spike && s.t < spike + 14 && s.y < 25) return false;
        return true;
    }
    uint64_t key() const override {
        return (uint64_t)(std::lround(s.y * 2) + 5000) << 20 ^ (uint64_t)(std::lround(s.v * 8) + 500);
    }
    bool finished() const override { return false; }
    bool isContinuous() const override { return ship; }
    pf::Pos position() const override { return {(float)s.t, s.y}; }
};

static bool play(bool ship, int length) {
    Toy game;
    game.ship = ship;
    if (ship) game.origin.y = 60;
    pf::Planner planner;
    pf::Plan plan;
    pf::Memory mem;
    Toy::S real = game.origin;
    pf::Action held = 0;
    long total = 0;
    for (int tick = 0; tick < length; ++tick) {
        if (tick % 4 == 0 || !plan.covers(tick)) {
            game.origin = real;
            planner.begin(game, tick, held, 2, {500, 240, 4, 10}, plan, &mem);
            planner.run(0);
            plan = planner.result();
            total += plan.simTicks;
        }
        if (!plan.covers(tick)) { std::printf("no plan at %d\n", tick); return false; }
        held = plan.at(tick);
        game.s = real;
        if (!game.step(held)) { std::printf("%s died at %d\n", ship ? "ship" : "cube", tick); return false; }
        real = game.s;
    }
    std::printf("%s: passed %d ticks, %ld simulated\n", ship ? "ship" : "cube", length, total);
    return true;
}

int main() {
    bool ok = play(false, 600);
    ok = play(true, 3000) && ok;
    pf::Memory m;
    std::vector<pf::Action> run(300, 0);
    for (int i = 200; i < 210; ++i) run[i] = 1;
    m.onDeath(230, run);
    pf::Memory copy;
    ok = copy.deserialize(m.serialize()) && copy.tape == run && copy.replayUntil() == 200 && ok;
    ok = m.penalty(200, 1) > 0 && ok;
    std::puts(ok ? "ALL OK" : "FAIL");
    return ok ? 0 : 1;
}
