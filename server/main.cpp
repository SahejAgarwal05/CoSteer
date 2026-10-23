#include "vendor/httplib.h"
#include "game.hpp"
#include <cstdlib>
#include <iostream>
#include <mutex>

#ifndef ROBOT_WEB_ROOT
#define ROBOT_WEB_ROOT "public"
#endif

int main() {
    const char* secret = std::getenv("ROBOT_TOKEN");
    if (!secret || std::string(secret).size() < 16) {
        std::cerr << "Set ROBOT_TOKEN to a shared secret of at least 16 characters.\n";
        return 1;
    }
    const std::string robotAuth = "Bearer " + std::string(secret);
    const char* hostEnv = std::getenv("HOST");
    const char* portEnv = std::getenv("PORT");
    const char* webEnv = std::getenv("WEB_ROOT");
    std::string host = hostEnv ? hostEnv : "0.0.0.0";
    int port = 8080;
    try {
        if (portEnv) {
            size_t used = 0;
            port = std::stoi(portEnv, &used);
            if (used != std::string(portEnv).size() || port < 1 || port > 65535) throw std::invalid_argument("port");
        }
    } catch (...) { std::cerr << "PORT must be between 1 and 65535.\n"; return 1; }

    httplib::Server server;
    robot::Game game;
    std::mutex mutex;
    server.set_payload_max_length(4096);
    server.set_read_timeout(2, 0);
    server.set_write_timeout(2, 0);
    server.set_default_headers({{"Cache-Control", "no-store"}, {"X-Content-Type-Options", "nosniff"},
        {"Content-Security-Policy", "default-src 'self'; connect-src 'self'; script-src 'self'; style-src 'self'; frame-ancestors 'none'"}});
    if (!server.set_mount_point("/", webEnv ? webEnv : ROBOT_WEB_ROOT)) {
        std::cerr << "Cannot find public/ directory; set WEB_ROOT.\n"; return 1;
    }
    // All state mutations are atomic relative to other requests.
    auto route = [&](auto action) {
        return [&, action](const httplib::Request& req, httplib::Response& res) {
            try {
                if (req.has_header("Origin")) {
                    const auto origin = req.get_header_value("Origin");
                    const auto hostHeader = req.get_header_value("Host");
                    if (origin != "http://" + hostHeader && origin != "https://" + hostHeader)
                        throw robot::ApiError(403, "Cross-origin requests are not allowed");
                }
                std::lock_guard<std::mutex> lock(mutex);
                res.set_content(action(req).dump(), "application/json");
            } catch (const robot::ApiError& e) {
                res.status = e.status;
                res.set_content(robot::json({{"error", e.what()}}).dump(), "application/json");
            } catch (const robot::json::exception&) {
                res.status = 400;
                res.set_content("{\"error\":\"Invalid JSON or field type\"}", "application/json");
            } catch (const std::exception& e) {
                std::cerr << "Request failed: " << e.what() << '\n';
                res.status = 500;
                res.set_content("{\"error\":\"Internal server error\"}", "application/json");
            }
        };
    };
    server.Get("/api/health", route([](const auto&) { return robot::json{{"ok", true}}; }));
    server.Get("/api/cars", route([&](const auto&) { return game.list(); }));
    server.Post(R"(/api/robots/([A-Za-z0-9_-]{1,48})/telemetry)", route([&](const auto& req) {
        if (req.get_header_value("Authorization") != robotAuth) throw robot::ApiError(401, "Invalid robot token");
        return game.telemetry(req.matches[1], robot::json::parse(req.body));
    }));
    server.Post(R"(/api/cars/([A-Za-z0-9_-]{1,48})/start)", route([&](const auto& req) {
        return game.start(req.matches[1]);
    }));
    server.Post(R"(/api/cars/([A-Za-z0-9_-]{1,48})/control)", route([&](const auto& req) {
        return game.control(req.matches[1], req.get_header_value("X-Session-Token"), robot::json::parse(req.body));
    }));
    server.Post(R"(/api/cars/([A-Za-z0-9_-]{1,48})/stop)", route([&](const auto& req) {
        return game.stop(req.matches[1], req.get_header_value("X-Session-Token"));
    }));
    std::cout << "Robot server listening at http://" << host << ':' << port << std::endl;
    if (!server.listen(host, port)) { std::cerr << "Failed to listen.\n"; return 1; }
}
