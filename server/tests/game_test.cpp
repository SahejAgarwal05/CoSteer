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
    // The synchronized timer needs a fresh W command and GPIO 18 HIGH together.
    {
        Game sync;
        const auto t = Clock::now();
        json sample = {{"name", "Sync car"}, {"boot_id", "sync-1"},
                       {"digital_pin", 18}, {"digital_value", 1}};
        assert(!sync.telemetry("sync", sample, t)["timer_started"]);
        auto token = sync.start("sync", t)["session_token"].get<std::string>();
        assert(sync.list(t)["cars"][0]["remaining_ms"] == GAME_MS);
        sync.control("sync", token, {{"left", 1}, {"seq", 0}}, t);
        sample["digital_pin"] = 27;
        assert(!sync.telemetry("sync", sample, t + 10ms)["timer_started"]);
        sample["digital_pin"] = 18; sample["digital_value"] = 0;
        assert(!sync.telemetry("sync", sample, t + 20ms)["timer_started"]);
        sync.control("sync", token, {{"left", -1}, {"seq", 1}}, t + 30ms);
        sample["digital_value"] = 1;
        assert(!sync.telemetry("sync", sample, t + 40ms)["timer_started"]);
        sync.control("sync", token, {{"left", 1}, {"seq", 2}}, t + 50ms);
        assert(!sync.telemetry("sync", sample, t + 650ms)["timer_started"]);
        sync.control("sync", token, {{"left", 1}, {"seq", 3}}, t + 700ms);
        auto reply = sync.telemetry("sync", sample, t + 710ms);
        assert(reply["timer_started"] && reply["remaining_ms"] == GAME_MS);
        // Releasing W and lowering the pin do not pause or restart the countdown.
        sync.control("sync", token, {{"left", 0}, {"seq", 4}}, t + 800ms);
        sample["digital_value"] = 0;
        reply = sync.telemetry("sync", sample, t + 900ms);
        assert(reply["timer_started"] && reply["remaining_ms"] == GAME_MS - 190);
        assert(sync.list(t + 900ms)["cars"][0]["remaining_ms"] == reply["remaining_ms"]);
        sync.control("sync", token, {{"left", 1}, {"seq", 5}}, t + 950ms);
        sample["digital_value"] = 1;
        assert(sync.telemetry("sync", sample, t + 1000ms)["remaining_ms"] == GAME_MS - 290);
        sync.telemetry("other", sample, t + 1000ms);
        auto otherToken = sync.start("other", t + 1000ms)["session_token"].get<std::string>();
        assert(!sync.telemetry("other", sample, t + 1001ms)["timer_started"]);
        sync.stop("sync", token, t + 1100ms);
        assert(sync.telemetry("sync", sample, t + 1100ms)["remaining_ms"] == 0);
        token = sync.start("sync", t + 1100ms)["session_token"].get<std::string>();
        assert(!sync.telemetry("sync", sample, t + 1101ms)["timer_started"]);
        sync.control("sync", token, {{"left", 1}, {"seq", 0}}, t + 1102ms);
        assert(sync.telemetry("sync", sample, t + 1103ms)["timer_started"]);
        sample["boot_id"] = "sync-2";
        assert(!sync.telemetry("sync", sample, t + 1104ms)["timer_started"]);
    }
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
    // Continuous activity cannot extend the five-minute synchronized deadline.
    sample["digital_pin"] = 18;
    game.control("car-1", token, {{"left", 1}, {"seq", 0}}, t + 6s);
    assert(game.telemetry("car-1", sample, t + 6s)["timer_started"] == true);
    for (int i = 1; i < 300; ++i) {
        auto now = t + 6s + std::chrono::seconds(i);
        game.telemetry("car-1", sample, now);
        game.control("car-1", token, {{"left", 1}, {"seq", i}}, now);
    }
    reply = game.telemetry("car-1", sample, t + 306s);
    assert(reply["left"] == 0 && reply["game_active"] == false);
    auto bad = sample; bad["digital_value"] = 2;
    fails(400, [&] { game.telemetry("car-1", bad, t + 306s); });
    bad = sample; bad["digital_value"] = 0.5;
    fails(400, [&] { game.telemetry("car-1", bad, t + 306s); });
    bad = sample; bad["digital_pin"] = 49;
    fails(400, [&] { game.telemetry("car-1", bad, t + 306s); });
    bad = sample; bad.erase("digital_value");
    fails(400, [&] { game.telemetry("car-1", bad, t + 306s); });
    sample["digital_value"] = 0;
    game.telemetry("car-1", sample, t + 306s);
    auto car = game.list(t + 306s)["cars"][0];
    assert(car["digital_pin"] == 18 && car["digital_value"] == 0);
    fails(409, [&] { game.start("car-1", t + 308s); });
    fails(404, [&] { game.start("missing", t); });
    // Sensor-only telemetry, nullable readings, and robot-triggered game end.
    Game sensors;
    json sensor = {{"name", "Sensor car"}, {"boot_id", "s1"},
                   {"distance_cm", 12.5}, {"displacement_cm", 141.4}, {"bearing_deg", 90.5},
                   {"displacement_bearing_deg", 0}, {"game_ended", false}};
    sensors.telemetry("s", sensor, t);
    auto sensorToken = sensors.start("s", t)["session_token"].get<std::string>();
    sensors.control("s", sensorToken, {{"left", 1}, {"seq", 0}}, t);
    auto before = sensors.list(t);
    for (const auto& key : {"distance_cm", "displacement_cm", "bearing_deg",
                            "displacement_bearing_deg"}) {
        for (const json& invalid : {json(-1), json("12"), json(true), json(10000001)}) {
            auto badSensor = sensor; badSensor[key] = invalid;
            fails(400, [&] { sensors.telemetry("s", badSensor, t + 10ms); });
            assert(sensors.list(t) == before);
        }
    }
    auto badSensor = sensor; badSensor["game_ended"] = 1;
    fails(400, [&] { sensors.telemetry("s", badSensor, t); });
    sensor["game_ended"] = true;
    auto endedReply = sensors.telemetry("s", sensor, t + 20ms);
    assert(endedReply["left"] == 0 && endedReply["ttl_ms"] == 0 && !endedReply["game_active"]);
    auto sensorView = sensors.list(t + 20ms)["cars"][0];
    assert(sensorView["distance_cm"] == 12.5 && sensorView["displacement_cm"] == 141.4);
    assert(sensorView["bearing_deg"] == 90.5 && sensorView["displacement_bearing_deg"] == 0);
    assert(sensorView["game_ended"] == true);
    auto pastNorth = sensor; pastNorth["bearing_deg"] = 360.1;
    fails(400, [&] { sensors.telemetry("s", pastNorth, t + 10ms); });
    assert(sensorView["digital_pin"].is_null() && !sensorView["available"]);
    fails(403, [&] { sensors.control("s", sensorToken, {{"left", 1}, {"seq", 1}}, t + 20ms); });
    fails(409, [&] { sensors.start("s", t + 20ms); });
    sensor["game_ended"] = false; sensor["distance_cm"] = nullptr;
    sensors.telemetry("s", sensor, t + 30ms);
    assert(sensors.list(t + 30ms)["cars"][0]["distance_cm"].is_null());
    sensors.start("s", t + 30ms);
    std::cout << "Game state tests passed\n";
}
