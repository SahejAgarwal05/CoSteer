"""Exercise the compiled C++ server over HTTP using only Python's standard library."""
import concurrent.futures
import json
import os
from pathlib import Path
import socket
import subprocess
import time
import unittest
import urllib.error
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
SECRET = "integration-test-robot-secret"


class ServerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        cls.base = f"http://127.0.0.1:{port}"
        cls.process = subprocess.Popen(
            [str(ROOT / "build/robot_server")], cwd=ROOT,
            env={**os.environ, "HOST": "127.0.0.1", "PORT": str(port), "ROBOT_TOKEN": SECRET},
            stdout=subprocess.DEVNULL,
        )
        for _ in range(100):
            try:
                with urllib.request.urlopen(cls.base + "/api/health", timeout=0.2):
                    return
            except (OSError, urllib.error.URLError):
                time.sleep(0.02)
        cls.process.terminate()
        cls.process.wait(timeout=3)
        raise RuntimeError("Server did not start")

    @classmethod
    def tearDownClass(cls):
        cls.process.terminate()
        cls.process.wait(timeout=3)

    def request(self, path, data=None, headers=None, raw=False):
        body = None if data is None else (data if raw else json.dumps(data).encode())
        req = urllib.request.Request(self.base + path, data=body,
            headers={"Content-Type": "application/json", **(headers or {})})
        try:
            response = urllib.request.urlopen(req, timeout=2)
        except urllib.error.HTTPError as error:
            response = error
        with response:
            content = response.read()
            return response.status, content if raw else json.loads(content)

    def test_game_flow(self):
        sample = {"name": "Car <one>", "boot_id": "first-boot",
                  "digital_pin": 27, "digital_value": 1}
        telemetry = "/api/robots/car-01/telemetry"
        auth = {"Authorization": "Bearer " + SECRET}
        self.assertEqual(self.request(telemetry, sample)[0], 401)
        self.assertEqual(self.request(telemetry, b"{", auth, raw=True)[0], 400)
        self.assertEqual(self.request(telemetry, sample, auth)[0], 200)
        status, listing = self.request("/api/cars")
        self.assertEqual(status, 200)
        self.assertTrue(listing["cars"][0]["available"])
        self.assertEqual(listing["cars"][0]["digital_pin"], 27)
        self.assertEqual(listing["cars"][0]["digital_value"], 1)
        # A real LOW transition must be preserved in the listing.
        sample["digital_value"] = 0
        self.assertEqual(self.request(telemetry, sample, auth)[0], 200)
        self.assertEqual(self.request("/api/cars")[1]["cars"][0]["digital_value"], 0)
        invalid = {**sample, "digital_value": 2}
        self.assertEqual(self.request(telemetry, invalid, auth)[0], 400)
        self.assertEqual(self.request("/api/cars")[1]["cars"][0]["digital_value"], 0)
        self.assertNotIn("session_token", listing["cars"][0])
        # Two simultaneous players must not reserve the same car.
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            responses = list(pool.map(lambda _: self.request("/api/cars/car-01/start", {}), range(2)))
        self.assertEqual(sorted(code for code, _ in responses), [200, 409])
        token = next(body["session_token"] for code, body in responses if code == 200)
        session = {"X-Session-Token": token}
        control = "/api/cars/car-01/control"
        self.assertEqual(self.request(control, {"left": 1, "seq": 0})[0], 403)
        self.assertEqual(self.request(control, {"left": 1, "right": 1, "seq": 0}, session)[0], 400)
        self.assertEqual(self.request(control, {"left": 1, "seq": 0}, session)[0], 200)
        self.assertEqual(self.request(telemetry, sample, auth)[1]["left"], 1)
        self.assertEqual(self.request(control, {"left": -1, "seq": 0}, session)[0], 409)
        self.assertEqual(self.request(control, {"left": -1, "seq": 1}, session)[0], 200)
        self.assertEqual(self.request(telemetry, sample, auth)[1]["left"], -1)
        self.assertEqual(self.request(control, {"left": 0, "seq": 2}, session)[0], 200)
        self.assertEqual(self.request(telemetry, sample, auth)[1]["left"], 0)
        # Reject unsolicited browser requests from a different origin.
        other_origin = {**session, "Origin": "http://other.example"}
        self.assertEqual(self.request(control, {"left": 1, "seq": 3}, other_origin)[0], 403)
        self.assertEqual(self.request("/api/cars/car-01/stop", {}, session)[0], 200)
        self.assertEqual(self.request(control, {"left": 1, "seq": 4}, session)[0], 403)
        self.assertFalse(self.request(telemetry, sample, auth)[1]["game_active"])
        self.assertTrue(self.request("/api/cars")[1]["cars"][0]["available"])
        status, html = self.request("/", raw=True)
        self.assertEqual(status, 200)
        self.assertIn(b"Robot garage", html)
        for path in ("/app.js", "/style.css"):
            self.assertEqual(self.request(path, raw=True)[0], 200)

    def test_sensor_telemetry_and_game_end(self):
        auth = {"Authorization": "Bearer " + SECRET}
        path = "/api/robots/sensor-car/telemetry"
        sample = {"name": "Sensor car", "boot_id": "s1", "distance_cm": 25.4,
                  "displacement_cm": -141.4, "bearing_deg": 90.5,
                  "displacement_bearing_deg": 0, "collided": True, "collision_count": 2,
                  "game_ended": False}
        self.assertEqual(self.request(path, sample, auth)[0], 200)
        token = self.request("/api/cars/sensor-car/start", {})[1]["session_token"]
        session = {"X-Session-Token": token}
        self.assertEqual(self.request("/api/cars/sensor-car/control", {"left": 1, "seq": 0}, session)[0], 200)
        self.assertEqual(self.request(path, {**sample, "game_ended": "true"}, auth)[0], 400)
        self.assertEqual(self.request(path, {**sample, "collided": "yes"}, auth)[0], 400)
        self.assertEqual(self.request(path, {**sample, "collision_count": -1}, auth)[0], 400)
        self.assertEqual(self.request(path, {**sample, "distance_cm": -0.1}, auth)[0], 400)
        reply = self.request(path, {**sample, "game_ended": True}, auth)[1]
        self.assertEqual(reply, {"left": 0, "ttl_ms": 0, "game_active": False,
                                 "timer_started": False, "remaining_ms": 0})
        car = next(c for c in self.request("/api/cars")[1]["cars"] if c["id"] == "sensor-car")
        for key in ("distance_cm", "displacement_cm", "bearing_deg", "displacement_bearing_deg",
                    "collided", "collision_count"):
            self.assertEqual(car[key], sample[key])
        self.assertTrue(car["game_ended"])
        self.assertFalse(car["available"])
        self.assertEqual(self.request("/api/cars/sensor-car/start", {})[0], 409)
        self.assertEqual(self.request("/api/cars/sensor-car/control", {"left": 1, "seq": 1}, session)[0], 403)
        self.assertEqual(self.request(path, {**sample, "distance_cm": None, "displacement_cm": None}, auth)[0], 200)
        self.assertEqual(self.request("/api/cars/sensor-car/start", {})[0], 200)

    def test_synchronized_countdown(self):
        auth = {"Authorization": "Bearer " + SECRET}
        path = "/api/robots/sync-car/telemetry"
        sample = {"name": "Sync car", "boot_id": "sync-boot", "digital_pin": 18, "digital_value": 0}
        self.assertEqual(self.request(path, sample, auth)[0], 200)
        start = self.request("/api/cars/sync-car/start", {})[1]
        session = {"X-Session-Token": start["session_token"]}
        self.assertEqual(start["duration_ms"], 300000)
        self.assertFalse(start["car"]["timer_started"])
        self.request("/api/cars/sync-car/control", {"left": 1, "seq": 0}, session)
        self.assertFalse(self.request(path, sample, auth)[1]["timer_started"])
        sample["digital_value"] = 1
        reply = self.request(path, sample, auth)[1]
        self.assertTrue(reply["timer_started"])
        self.assertEqual(reply["remaining_ms"], 300000)
        self.request("/api/cars/sync-car/control", {"left": 0, "seq": 1}, session)
        sample["digital_value"] = 0
        time.sleep(0.03)
        reply = self.request(path, sample, auth)[1]
        self.assertTrue(reply["timer_started"])
        self.assertLess(reply["remaining_ms"], 300000)
        car = next(c for c in self.request("/api/cars")[1]["cars"] if c["id"] == "sync-car")
        self.assertTrue(car["timer_started"])
        self.assertLessEqual(car["remaining_ms"], reply["remaining_ms"])
        self.request("/api/cars/sync-car/stop", {}, session)
        reply = self.request(path, sample, auth)[1]
        self.assertFalse(reply["timer_started"])
        self.assertEqual(reply["remaining_ms"], 0)

    def test_multiple_users_choose_different_robots(self):
        auth = {"Authorization": "Bearer " + SECRET}
        ids = ["multi-esp-a", "multi-esp-b"]
        samples = [
            {"name": "ESP32 test", "boot_id": "boot-a", "digital_pin": 27, "digital_value": 1},
            {"name": "ESP32 test", "boot_id": "boot-b", "digital_pin": 26, "digital_value": 0},
        ]
        for device, sample in zip(ids, samples):
            self.assertEqual(self.request(f"/api/robots/{device}/telemetry", sample, auth)[0], 200)

        # Separate browser users reserve separate ESP32s simultaneously.
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            starts = list(pool.map(lambda device: self.request(f"/api/cars/{device}/start", {}), ids))
        self.assertEqual([code for code, _ in starts], [200, 200])
        sessions = [{"X-Session-Token": body["session_token"]} for _, body in starts]
        self.assertNotEqual(sessions[0], sessions[1])
        for device in ids:
            self.assertEqual(self.request(f"/api/cars/{device}/start", {})[0], 409)

        # A player's token cannot control or release the other player's robot.
        for i in range(2):
            other = ids[1 - i]
            self.assertEqual(self.request(f"/api/cars/{other}/control", {"left": 1, "seq": 0}, sessions[i])[0], 403)
            self.assertEqual(self.request(f"/api/cars/{other}/stop", {}, sessions[i])[0], 403)

        # Both users can send opposite directions with independent sequence counters.
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            controls = list(pool.map(lambda i: self.request(f"/api/cars/{ids[i]}/control",
                {"left": 1 if i == 0 else -1, "seq": 0}, sessions[i]), range(2)))
        self.assertEqual([code for code, _ in controls], [200, 200])
        for i in range(2):
            reply = self.request(f"/api/robots/{ids[i]}/telemetry", samples[i], auth)[1]
            self.assertEqual(reply["left"], 1 if i == 0 else -1)
            self.assertTrue(reply["game_active"])
        listing = {car["id"]: car for car in self.request("/api/cars")[1]["cars"]}
        for i in range(2):
            self.assertFalse(listing[ids[i]]["available"])
            self.assertEqual(listing[ids[i]]["digital_pin"], samples[i]["digital_pin"])
            self.assertEqual(listing[ids[i]]["digital_value"], samples[i]["digital_value"])

        # Releasing A makes it selectable again while B's game continues.
        self.assertEqual(self.request(f"/api/cars/{ids[0]}/stop", {}, sessions[0])[0], 200)
        listing = {car["id"]: car for car in self.request("/api/cars")[1]["cars"]}
        self.assertTrue(listing[ids[0]]["available"])
        self.assertTrue(listing[ids[1]]["in_game"])
        self.assertEqual(listing[ids[1]]["left_command"], -1)
        code, new_player = self.request(f"/api/cars/{ids[0]}/start", {})
        self.assertEqual(code, 200)
        self.assertNotEqual(new_player["session_token"], sessions[0]["X-Session-Token"])
        self.assertEqual(self.request(f"/api/cars/{ids[0]}/control",
            {"left": 1, "seq": 1}, sessions[0])[0], 403)
        self.assertEqual(self.request(f"/api/cars/{ids[0]}/stop", {},
            {"X-Session-Token": new_player["session_token"]})[0], 200)
        self.assertEqual(self.request(f"/api/cars/{ids[1]}/stop", {}, sessions[1])[0], 200)


if __name__ == "__main__":
    unittest.main(verbosity=2)
