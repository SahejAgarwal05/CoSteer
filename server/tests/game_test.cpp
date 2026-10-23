#include "../game.hpp"
#include <cassert>
#include <iostream>

using namespace robot;
using namespace std::chrono_literals;

template<class F> void fails(int code, F action) {
    try { action(); assert(false && "Expected ApiError"); }
    catch (const ApiError& e) { assert(e.status == code); }
}
int main() {
    Game game;
    auto t = Clock::now();
    json sample = {{"name", "Test car"}, {"boot_id", "boot-1"},
                   {"digital_pin", 27}, {"digital_value", 1}};
    auto reply = game.telemetry("car-1", sample, t);
    assert(reply["left"] == 0 && reply["ttl_ms"] == 0);
    auto token = game.start("car-1", t)["session_token"].get<std::string>();
    fails(409, [&] { game.start("car-1", t); });
    fails(403, [&] { game.control("car-1", "wrong", {{"left", 1}, {"seq", 0}}, t); });
    fails(400, [&] { game.control("car-1", token, {{"left", 1}, {"right", 1}, {"seq", 0}}, t); });
    fails(400, [&] { game.control("car-1", token, {{"left", 0.5}, {"seq", 0}}, t); });
    game.control("car-1", token, {{"left", 1}, {"seq", 0}}, t);
    reply = game.telemetry("car-1", sample, t + 100ms);
    assert(reply["left"] == 1 && reply["ttl_ms"] == 300);
    fails(409, [&] { game.control("car-1", token, {{"left", -1}, {"seq", 0}}, t + 101ms); });
    reply = game.telemetry("car-1", sample, t + 550ms);
    assert(reply["ttl_ms"] == 50);
    reply = game.telemetry("car-1", sample, t + 600ms);
    assert(reply["left"] == 0 && reply["ttl_ms"] == 0 && reply["game_active"] == true);
    game.control("car-1", token, {{"left", -1}, {"seq", 1}}, t + 700ms);
    assert(game.telemetry("car-1", sample, t + 701ms)["left"] == -1);
    // Reboot invalidates the old player's reservation and returns neutral.
    sample["boot_id"] = "boot-2";
    reply = game.telemetry("car-1", sample, t + 702ms);
    assert(reply["left"] == 0 && reply["game_active"] == false);
    fails(403, [&] { game.stop("car-1", token, t + 703ms); });
    token = game.start("car-1", t + 703ms)["session_token"];
    // Losing telemetry releases the session BEFORE a reconnect is accepted.
    reply = game.telemetry("car-1", sample, t + 3s);
    assert(reply["game_active"] == false);
    fails(403, [&] { game.control("car-1", token, {{"left", 1}, {"seq", 2}}, t + 3s); });
    token = game.start("car-1", t + 3s)["session_token"];
    // Keep the car online while the browser disappears.
    game.telemetry("car-1", sample, t + 4s);
    game.telemetry("car-1", sample, t + 5s);
    reply = game.telemetry("car-1", sample, t + 6s);
    assert(reply["game_active"] == false);
    token = game.start("car-1", t + 6s)["session_token"];
    // Continuous activity cannot extend the two-minute game deadline.
    for (int i = 1; i < 120; ++i) {
        auto now = t + 6s + std::chrono::seconds(i);
        game.telemetry("car-1", sample, now);
        game.control("car-1", token, {{"left", 1}, {"seq", i}}, now);
    }
    reply = game.telemetry("car-1", sample, t + 126s);
    assert(reply["left"] == 0 && reply["game_active"] == false);
    auto bad = sample; bad["digital_value"] = 2;
    fails(400, [&] { game.telemetry("car-1", bad, t + 126s); });
    bad = sample; bad["digital_value"] = 0.5;
    fails(400, [&] { game.telemetry("car-1", bad, t + 126s); });
    bad = sample; bad["digital_pin"] = 49;
    fails(400, [&] { game.telemetry("car-1", bad, t + 126s); });
    bad = sample; bad.erase("digital_value");
    fails(400, [&] { game.telemetry("car-1", bad, t + 126s); });
    sample["digital_value"] = 0;
    game.telemetry("car-1", sample, t + 126s);
    auto car = game.list(t + 126s)["cars"][0];
    assert(car["digital_pin"] == 27 && car["digital_value"] == 0);
    fails(409, [&] { game.start("car-1", t + 128s); });
    fails(404, [&] { game.start("missing", t); });
    std::cout << "Game state tests passed\n";
}
