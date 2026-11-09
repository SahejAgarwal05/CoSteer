"""A virtual car for checking discovery, sessions, telemetry, and W/S without hardware."""
import argparse
import json
import math
import os
import time
import urllib.error
import urllib.request
import uuid

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--server", default="http://127.0.0.1:8080")
parser.add_argument("--id", default="demo-car")
parser.add_argument("--end-after", type=float, default=0,
                    help="Report game_ended after this many seconds of an active game (0 disables)")
args = parser.parse_args()
secret = os.environ.get("ROBOT_TOKEN")
if not secret:
    parser.error("Set ROBOT_TOKEN to the same value used by the server")
boot_id = uuid.uuid4().hex
left = 0
deadline = 0.0
game_started = None
game_ended = False
print(f"Simulating {args.id}. Open {args.server} and start a game. Ctrl+C to stop.")
try:
    while True:
        started = time.monotonic()
        if started >= deadline:
            left = 0
        if game_started is not None and args.end_after > 0 and started - game_started >= args.end_after:
            game_ended = True
        sample = {"name": "Demo car (simulation)", "boot_id": boot_id,
                  "digital_pin": 27, "digital_value": int(started) % 2,
                  "distance_cm": round(50 + 30 * math.sin(started), 1),
                  "displacement_cm": round(100 * math.sin(started / 5), 1),
                  "bearing_deg": round((started * 20 + 180) % 360 - 180, 1),
                  "displacement_bearing_deg": round(80 * math.sin(started / 7), 1),
                  # A 2 s collision every 20 s.
                  "collided": started % 20 < 2,
                  "collision_count": int(started // 20),
                  "game_ended": game_ended}
        req = urllib.request.Request(
            f"{args.server.rstrip('/')}/api/robots/{args.id}/telemetry",
            data=json.dumps(sample).encode(),
            headers={"Content-Type": "application/json", "Authorization": "Bearer " + secret},
        )
        try:
            with urllib.request.urlopen(req, timeout=0.25) as response:
                command = json.load(response)
            if command["game_active"] and game_started is None:
                game_started = started
            elif not command["game_active"]:
                game_started = None
            deadline = started + command["ttl_ms"] / 1000
            next_left = command["left"] if command["game_active"] and time.monotonic() < deadline else 0
            if next_left != left:
                print("User input:", {1: "W", -1: "S", 0: "STOP"}[next_left])
            left = next_left
        except (OSError, urllib.error.URLError, ValueError) as error:
            left = 0
            print(f"Connection error: {error}")
        time.sleep(max(0, 0.1 - (time.monotonic() - started)))
except KeyboardInterrupt:
    print("\nSimulation stopped.")
