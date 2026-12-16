#!/usr/bin/env python3
"""Send the staged MQTT pose sequence with a constant base target."""

import argparse
import os
import re
import sys
import threading
import time
from pathlib import Path


TOPIC = "robArto/client/motors"
STATUS_TOPIC = "robArto/client/status"
STATUSES = {"IDLE", "PICKUP", "PUTDOWN", "MANUAL"}
COMMANDS = (
    (5, 75, 70, 70, 90, 10),
    (5, 80, 80, 80, 90, 10),
    (5, 90, 90, 90, 90, 73),
)
MOTOR_LIMITS = ((0, 180), (15, 165), (0, 180), (0, 180), (0, 180), (10, 73))
SCRIPT_DIR = Path(__file__).resolve().parent
SECRETS_FILE = SCRIPT_DIR.parent / "robArto_secrets.h"
GATEWAY_ENV_FILE = SCRIPT_DIR.parent / "gateway" / ".env"
DEFINE_PATTERN = re.compile(
    r'^\s*#define\s+ROBARTO_([A-Z_]+)\s+(?:"([^"]*)"|([0-9]+))\s*$',
    re.MULTILINE,
)


def load_settings():
    input_topic, status_topic = load_gateway_topics()
    if not SECRETS_FILE.is_file():
        raise RuntimeError(f"Missing local settings file: {SECRETS_FILE}")

    text = SECRETS_FILE.read_text(encoding="utf-8")
    settings = {
        name: string_value if number_value == "" else number_value
        for name, string_value, number_value in DEFINE_PATTERN.findall(text)
    }
    required = ("MQTT_BROKER", "MQTT_PORT")
    missing = [name for name in required if name not in settings]
    if missing:
        raise RuntimeError(
            f"Missing ROBARTO_ settings in {SECRETS_FILE}: "
            + ", ".join(missing)
        )
    try:
        settings["MQTT_PORT"] = int(settings["MQTT_PORT"])
    except ValueError as error:
        raise RuntimeError("ROBARTO_MQTT_PORT must be an integer") from error
    settings["MQTT_USER"] = os.environ.get("MQTT_USERNAME", settings.get("MQTT_USER", ""))
    settings["MQTT_PASSWORD"] = os.environ.get(
        "MQTT_PASSWORD", settings.get("MQTT_PASSWORD", "")
    )
    if not settings["MQTT_USER"] or not settings["MQTT_PASSWORD"]:
        raise RuntimeError(
            "Set MQTT_USERNAME and MQTT_PASSWORD in gateway/.env or in "
            f"{SECRETS_FILE}"
        )
    settings["MQTT_INPUT_TOPIC"] = input_topic
    settings["MQTT_CLIENT_STATUS_TOPIC"] = status_topic
    return settings


def load_gateway_topics():
    try:
        from dotenv import load_dotenv
    except ImportError as error:
        raise RuntimeError(
            "Missing dependency; install it with: "
            "python3 -m pip install -r scripts/requirements.txt"
        ) from error

    load_dotenv(GATEWAY_ENV_FILE)
    input_topic = os.environ.get("MQTT_INPUT_TOPIC", TOPIC).strip()
    status_topic = os.environ.get("MQTT_CLIENT_STATUS_TOPIC", STATUS_TOPIC).strip()
    if not input_topic or not status_topic:
        raise RuntimeError("MQTT_INPUT_TOPIC and MQTT_CLIENT_STATUS_TOPIC must not be empty")
    return input_topic, status_topic


def validate_commands():
    base_angle = COMMANDS[0][0]
    for command in COMMANDS:
        if len(command) != len(MOTOR_LIMITS):
            raise RuntimeError("Each command must contain exactly six motor angles")
        if command[0] != base_angle:
            raise RuntimeError("All staged commands must use the same base angle")
        for motor, (angle, (minimum, maximum)) in enumerate(zip(command, MOTOR_LIMITS), 1):
            if not minimum <= angle <= maximum:
                raise RuntimeError(
                    f"M{motor} angle {angle} is outside its allowed range "
                    f"({minimum}-{maximum})"
                )
    return base_angle


def publish_commands(settings):
    try:
        import paho.mqtt.client as mqtt
    except ImportError as error:
        raise RuntimeError(
            "Missing dependency; install it with: "
            "python3 -m pip install -r scripts/requirements.txt"
        ) from error

    connected = threading.Event()
    connection_error = []
    topic = settings["MQTT_INPUT_TOPIC"]
    status_topic = settings["MQTT_CLIENT_STATUS_TOPIC"]
    client = mqtt.Client(
        callback_api_version=mqtt.CallbackAPIVersion.VERSION2,
        client_id="robArto-python-controller",
    )
    if settings["MQTT_USER"]:
        client.username_pw_set(settings["MQTT_USER"], settings["MQTT_PASSWORD"])

    def on_connect(_client, _userdata, _flags, reason_code, _properties):
        if reason_code.is_failure:
            connection_error.append(str(reason_code))
        else:
            result, _message_id = _client.subscribe(status_topic, qos=1)
            if result != mqtt.MQTT_ERR_SUCCESS:
                connection_error.append(f"Could not subscribe to {status_topic}")
            else:
                print(f"Listening for Braccio status on {status_topic}")
        connected.set()

    def on_message(_client, _userdata, message):
        status = message.payload.decode("utf-8", errors="replace").strip()
        if status in STATUSES:
            print(f"Braccio status: {status}")
        else:
            print(f"Unknown Braccio status on {message.topic}: {status!r}")

    client.on_connect = on_connect
    client.on_message = on_message
    try:
        client.connect(settings["MQTT_BROKER"], settings["MQTT_PORT"], keepalive=20)
    except OSError as error:
        raise RuntimeError(
            f"Cannot connect to MQTT broker at {settings['MQTT_BROKER']}:"
            f"{settings['MQTT_PORT']}; make sure it is running and reachable"
        ) from error
    client.loop_start()

    try:
        if not connected.wait(timeout=10):
            raise RuntimeError("Timed out connecting to the MQTT broker")
        if connection_error:
            raise RuntimeError(f"MQTT broker rejected the connection: {connection_error[0]}")

        for index, angles in enumerate(COMMANDS):
            command = ",".join(map(str, angles))
            result = client.publish(topic, command, qos=1, retain=False)
            result.wait_for_publish(timeout=5)
            if not result.is_published():
                raise RuntimeError(f"Timed out publishing command {index + 1}")
            print(f"Published command {index + 1}/{len(COMMANDS)} to {topic}: {command}")
            if index < len(COMMANDS) - 1:
                time.sleep(2)
        print("Monitoring Braccio status; press Ctrl+C to stop.")
        while True:
            time.sleep(1)
    finally:
        client.disconnect()
        client.loop_stop()


def main():
    parser = argparse.ArgumentParser(
        description="Send the staged Braccio pose sequence over MQTT."
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="show the angle messages without connecting or publishing",
    )
    args = parser.parse_args()

    try:
        base_angle = validate_commands()
    except RuntimeError as error:
        print(f"Error: {error}", file=sys.stderr)
        return 1

    print(f"Staged motor targets (M1 is commanded to {base_angle}):")
    for command in COMMANDS:
        print(f"  {','.join(map(str, command))}")
    print(
        "Warning: these are absolute angles, not a guaranteed vertical trajectory. "
        "The sketch cannot report the arm's current angles."
    )
    print(
        f"Confirm the base is already at {base_angle} degrees and the arm's full "
        "path is clear; otherwise the base will move."
    )

    if args.dry_run:
        print("Dry run only; nothing was published.")
        return 0

    if input('Type "MOVE" to publish all three commands: ').strip() != "MOVE":
        print("Cancelled; nothing was published.")
        return 0

    try:
        publish_commands(load_settings())
    except KeyboardInterrupt:
        print("\nStopped status monitoring.")
        return 0
    except (OSError, RuntimeError) as error:
        print(f"Error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
