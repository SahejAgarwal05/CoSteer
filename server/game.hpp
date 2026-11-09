#pragma once

#include "vendor/json.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <random>
#include <stdexcept>
#include <string>

namespace robot {
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
constexpr int ONLINE_MS = 1500;
constexpr int COMMAND_MS = 600;
constexpr int SESSION_IDLE_MS = 3000;
constexpr int GAME_MS = 300000;
constexpr int DEVICE_LEASE_MS = 300;

struct ApiError : std::runtime_error {
    int status;
    ApiError(int code, const std::string& message) : std::runtime_error(message), status(code) {}
};
inline int64_t age(Time now, Time then) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(now - then).count();
}
inline std::string textField(const json& j, const char* key, size_t maxLength) {
    if (!j.contains(key) || !j[key].is_string()) throw ApiError(400, std::string(key) + " must be a string");
    auto value = j[key].get<std::string>();
    if (value.empty() || value.size() > maxLength) throw ApiError(400, std::string(key) + " has invalid length");
    return value;
}
inline double numberField(const json& j, const char* key, double low, double high) {
    if (!j.contains(key) || !j[key].is_number()) throw ApiError(400, std::string(key) + " must be a number");
    double value = j[key].get<double>();
    if (!std::isfinite(value) || value < low || value > high) throw ApiError(400, std::string(key) + " is out of range");
    return value;
}
inline std::string newToken() {
    std::random_device random;
    constexpr char hex[] = "0123456789abcdef";
    std::string token;
    for (int i = 0; i < 32; ++i) {
        unsigned byte = random() & 255U;
        token += hex[byte >> 4];
        token += hex[byte & 15];
    }
    return token;
}
struct Car {
    std::string id, name, bootId, session;
    json digitalPin = nullptr, digitalValue = nullptr;
    json distanceCm = nullptr, displacementCm = nullptr, bearingDeg = nullptr,
         displacementBearingDeg = nullptr, collided = nullptr, collisionCount = nullptr;
    bool gameEnded = false;
    bool timerStarted = false;
    Time seen{}, started{}, commandAt{};
    int left = 0;
    int64_t sequence = -1;
};

// Request handlers hold one mutex around these methods. Time is monotonic.
class Game {
    std::map<std::string, Car> cars_;
    static void release(Car& c) {
        c.session.clear();
        c.left = 0;
        c.sequence = -1;
        c.timerStarted = false;
    }
    static void expire(Car& c, Time now) {
        if (!c.session.empty() && (age(now, c.seen) >= ONLINE_MS ||
            (c.timerStarted && age(now, c.started) >= GAME_MS) || age(now, c.commandAt) >= SESSION_IDLE_MS)) release(c);
        if (age(now, c.commandAt) >= COMMAND_MS) c.left = 0;
    }
    Car& find(const std::string& id, Time now) {
        auto it = cars_.find(id);
        if (it == cars_.end()) throw ApiError(404, "Car not found");
        expire(it->second, now);
        return it->second;
    }
    static void authorize(const Car& c, const std::string& token) {
        if (token.empty() || c.session.empty() || c.session != token) throw ApiError(403, "Session ended or invalid session token");
    }
    static int64_t remaining(const Car& c, Time now) {
        if (c.session.empty()) return 0;
        return c.timerStarted ? std::max<int64_t>(0, GAME_MS - age(now, c.started)) : GAME_MS;
    }
    static json view(const Car& c, Time now) {
        bool online = age(now, c.seen) < ONLINE_MS;
        return {{"id", c.id}, {"name", c.name}, {"online", online},
                {"available", online && c.session.empty() && !c.gameEnded}, {"in_game", !c.session.empty()},
                {"digital_pin", c.digitalPin}, {"digital_value", c.digitalValue},
                {"distance_cm", c.distanceCm}, {"displacement_cm", c.displacementCm},
                {"bearing_deg", c.bearingDeg}, {"displacement_bearing_deg", c.displacementBearingDeg},
                {"collided", c.collided}, {"collision_count", c.collisionCount},
                {"game_ended", c.gameEnded},
                {"telemetry_age_ms", age(now, c.seen)}, {"left_command", c.left},
                {"timer_started", c.timerStarted}, {"remaining_ms", remaining(c, now)}};
    }
public:
    json list(Time now = Clock::now()) {
        json result = json::array();
        for (auto& entry : cars_) {
            expire(entry.second, now);
            result.push_back(view(entry.second, now));
        }
        return {{"cars", result}};
    }
    json telemetry(const std::string& id, const json& j, Time now = Clock::now()) {
        // Validate the complete sample before changing any state.
        auto name = textField(j, "name", 64);
        auto boot = textField(j, "boot_id", 64);
        json pin = nullptr, value = nullptr;
        if (j.contains("digital_pin") || j.contains("digital_value")) {
            if (!j.contains("digital_pin") || !j["digital_pin"].is_number_integer() ||
                !j.contains("digital_value") || !j["digital_value"].is_number_integer())
                throw ApiError(400, "digital_pin and digital_value must be integers");
            pin = static_cast<int>(numberField(j, "digital_pin", 0, 48));
            value = static_cast<int>(numberField(j, "digital_value", 0, 1));
        }
        // Missing/null means unavailable, never a fabricated zero measurement.
        auto reading = [&](const char* key, double high, double low = 0) -> json {
            if (!j.contains(key) || j[key].is_null()) return nullptr;
            return numberField(j, key, low, high);
        };
        auto distance = reading("distance_cm", 1000); // Ultrasonic range: never negative.
        // Angles are from the car's starting direction, positive clockwise.
        // Displacement is negative behind the start, with its direction
        // then measured along the line pointing back (-90..90).
        auto displacement = reading("displacement_cm", 1000000, -1000000);
        auto bearing = reading("bearing_deg", 180, -180);
        auto displacementBearing = reading("displacement_bearing_deg", 90, -90);
        // collided clears once the car recovers; the count only grows.
        json collided = nullptr, collisionCount = nullptr;
        if (j.contains("collided") && !j["collided"].is_null()) {
            if (!j["collided"].is_boolean()) throw ApiError(400, "collided must be a boolean");
            collided = j["collided"];
        }
        if (j.contains("collision_count") && !j["collision_count"].is_null()) {
            if (!j["collision_count"].is_number_integer())
                throw ApiError(400, "collision_count must be an integer");
            collisionCount = static_cast<int64_t>(numberField(j, "collision_count", 0, 1000000));
        }
        if (j.contains("game_ended") && !j["game_ended"].is_boolean())
            throw ApiError(400, "game_ended must be a boolean");
        const bool ended = j.value("game_ended", false);
        if (!cars_.count(id)) {
            // Forget long-offline devices, then bound registry memory use.
            for (auto it = cars_.begin(); it != cars_.end();) {
                if (age(now, it->second.seen) > 60000) it = cars_.erase(it); else ++it;
            }
            if (cars_.size() >= 128) throw ApiError(503, "Car registry full");
        }
        auto& c = cars_[id];
        expire(c, now); // A stale car must lose its session before becoming online again.
        if (c.bootId != boot) release(c);
        c.id = id; c.name = name; c.bootId = boot;
        c.digitalPin = pin; c.digitalValue = value; c.seen = now;
        c.distanceCm = distance; c.displacementCm = displacement;
        c.bearingDeg = bearing; c.displacementBearingDeg = displacementBearing;
        c.collided = collided; c.collisionCount = collisionCount;
        c.gameEnded = ended;
        if (ended) release(c);
        // Start once, using the current authenticated command and this fresh pin sample.
        if (!c.session.empty() && !c.timerStarted && c.left == 1 && pin == 18 && value == 1) {
            c.timerStarted = true;
            c.started = now;
        }
        int ttl = c.session.empty() ? 0 : static_cast<int>(std::min<int64_t>(
            DEVICE_LEASE_MS, std::min<int64_t>(COMMAND_MS - age(now, c.commandAt), remaining(c, now))));
        return {{"left", c.left}, {"ttl_ms", std::max(0, ttl)}, {"game_active", !c.session.empty()},
                {"timer_started", c.timerStarted}, {"remaining_ms", remaining(c, now)}};
    }
    json start(const std::string& id, Time now = Clock::now()) {
        auto& c = find(id, now);
        if (age(now, c.seen) >= ONLINE_MS) throw ApiError(409, "Car is offline");
        if (!c.session.empty()) throw ApiError(409, "Car is already in use");
        if (c.gameEnded) throw ApiError(409, "Reset the robot game-ended signal before starting");
        c.session = newToken(); c.started = now; c.commandAt = now; c.left = 0; c.sequence = -1;
        return {{"session_token", c.session}, {"duration_ms", GAME_MS}, {"car", view(c, now)}};
    }
    json control(const std::string& id, const std::string& token, const json& j, Time now = Clock::now()) {
        // Only the left wheel is writable. Right wheel belongs to the local joystick.
        if (!j.is_object() || j.size() != 2 || !j.contains("left") || !j.contains("seq"))
            throw ApiError(400, "Expected only left and seq");
        if (!j["left"].is_number_integer() || !j["seq"].is_number_integer())
            throw ApiError(400, "left and seq must be integers");
        int left = static_cast<int>(numberField(j, "left", -1, 1));
        auto seq = static_cast<int64_t>(numberField(j, "seq", 0, 9007199254740991.0));
        auto& c = find(id, now);
        authorize(c, token);
        if (seq <= c.sequence) throw ApiError(409, "Out-of-order command");
        c.sequence = seq; c.left = left; c.commandAt = now;
        return {{"ok", true}, {"left", c.left}};
    }
    json stop(const std::string& id, const std::string& token, Time now = Clock::now()) {
        auto& c = find(id, now);
        authorize(c, token); release(c);
        return {{"ok", true}};
    }
};
} // namespace robot
