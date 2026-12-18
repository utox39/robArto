#!/usr/bin/env python3
"""Run the Node-RED client, print its URLs, and stop it on Ctrl+C."""

import json
import socket
import subprocess
import time
from pathlib import Path
from urllib.error import URLError
from urllib.request import urlopen


ROOT = Path(__file__).resolve().parent.parent
FLOWS_FILE = ROOT / "client" / "node-red" / "flows.json"
HOST_PORT = 1880
STARTUP_TIMEOUT = 90


def load_client_config():
    flows = json.loads(FLOWS_FILE.read_text(encoding="utf-8"))
    ui_base = next((node for node in flows if node.get("type") == "ui-base"), None)
    page = next((node for node in flows if node.get("type") == "ui-page"), None)
    broker = next((node for node in flows if node.get("type") == "robarto-braccio"), None)
    if not ui_base or not page or not broker:
        raise RuntimeError(f"Node-RED client configuration is incomplete: {FLOWS_FILE}")

    base_path = ui_base["path"].rstrip("/")
    page_path = page["path"].strip("/")
    dashboard_path = f"{base_path}/{page_path}" if page_path else base_path or "/"
    return dashboard_path, broker["host"], int(broker["port"])


def wait_for_dashboard(url):
    deadline = time.monotonic() + STARTUP_TIMEOUT
    while time.monotonic() < deadline:
        try:
            with urlopen(url, timeout=2) as response:
                if response.status == 200:
                    return True
        except (URLError, TimeoutError, OSError):
            pass
        time.sleep(1)
    return False


def get_lan_ip(host, port):
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.connect((host, port))
            return probe.getsockname()[0]
    except OSError:
        return None


def main():
    dashboard_path, broker_host, broker_port = load_client_config()
    dashboard_url = f"http://localhost:{HOST_PORT}{dashboard_path}"

    try:
        result = subprocess.run(
            ["docker", "compose", "up", "-d", "--build"],
            cwd=ROOT,
            check=False,
        )
    except KeyboardInterrupt:
        subprocess.run(["docker", "compose", "stop", "node-red"], cwd=ROOT, check=False)
        return 130
    if result.returncode:
        return result.returncode

    try:
        if not wait_for_dashboard(dashboard_url):
            print(f"Node-RED did not serve {dashboard_url} within {STARTUP_TIMEOUT} seconds.")
            subprocess.run(
                ["docker", "compose", "logs", "--tail", "40", "node-red"],
                cwd=ROOT,
                check=False,
            )
            return 1

        print(f"\nDashboard (this computer): {dashboard_url}")
        lan_ip = get_lan_ip(broker_host, broker_port)
        if lan_ip and lan_ip != "127.0.0.1":
            print(f"Dashboard (same LAN):     http://{lan_ip}:{HOST_PORT}{dashboard_path}")
        print(f"Gateway MQTT:              {broker_host}:{broker_port}")
        print("\nNode-RED is running. Press Ctrl+C to stop it.")
        subprocess.run(
            ["docker", "compose", "logs", "--follow", "--tail", "10", "node-red"],
            cwd=ROOT,
            check=False,
        )
    except KeyboardInterrupt:
        print("\nStopping Node-RED...")
    finally:
        subprocess.run(["docker", "compose", "stop", "node-red"], cwd=ROOT, check=False)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
