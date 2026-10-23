"""A virtual car for checking discovery, sessions, telemetry, and W/S without hardware."""
import argparse
import json
import os
import time
import urllib.error
import urllib.request
import uuid

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--server", default="http://127.0.0.1:8080")
parser.add_argument("--id", default="demo-car")
args = parser.parse_args()
secret = os.environ.get("ROBOT_TOKEN")
if not secret:
    parser.error("Set ROBOT_TOKEN to the same value used by the server")
boot_id = uuid.uuid4().hex
left = 0
deadline = 0.0
print(f"Simulating {args.id}. Open {args.server} and start a game. Ctrl+C to stop.")
try:
    while True:
        started = time.monotonic()
        if started >= deadline:
            left = 0
        sample = {"name": "Demo car (simulation)", "boot_id": boot_id,
                  "digital_pin": 27, "digital_value": int(started) % 2}
        req = urllib.request.Request(
            f"{args.server.rstrip('/')}/api/robots/{args.id}/telemetry",
            data=json.dumps(sample).encode(),
            headers={"Content-Type": "application/json", "Authorization": "Bearer " + secret},
        )
        try:
            with urllib.request.urlopen(req, timeout=0.25) as response:
                command = json.load(response)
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
