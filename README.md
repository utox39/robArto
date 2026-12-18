# robArto

## Start the Node-RED client

From the repository root, run the Node-RED client, print copyable dashboard
addresses, and stop it with Ctrl+C:

```sh
python3 scripts/run_client.py
```

The script builds and starts the Compose service, waits for the dashboard, and
prints local and LAN URLs plus the configured Raspberry Pi MQTT address. The
gateway itself must already be running on the Pi. It follows the container
logs while running and stops Node-RED when you press Ctrl+C.

## MQTT control (Arduino Uno R4 WiFi)

The Uno subscribes to the gateway-forwarded topic `robArto/motors`. A command
is six comma-separated integer angles in `M1,M2,M3,M4,M5,M6` order, for example
`90,45,90,90,90,10`. The accepted ranges are M1 0-180, M2 15-165, M3-M5
0-180, and M6 10-73.

The Uno publishes its state (`IDLE`, `PICKUP`, `PUTDOWN`, or `MANUAL`) to
`robArto/braccio/status`. The gateway subscribes to that device-facing topic,
validates the status, and republishes it retained on `robArto/client/status`.
Clients subscribe only to the client-facing topic. `MANUAL` covers execution
of queued MQTT motor commands. The retained value may be stale if the board
disconnects.

The sketch validates each message and stores accepted commands in an
eight-command FIFO. If the queue is full, the newest command is dropped and
reported on Serial. MQTT is serviced during the existing blocking
pickup-and-putdown movement; queued commands execute after that movement and
before another sensor-triggered pickup. Commands and queued work are lost on
reset.

## Gateway middleware

The Rust service in `gateway/` starts an authenticated MQTT broker and runs
the middleware relay:

```text
client -> robArto/client/motors -> Rust gateway -> robArto/motors -> Braccio
client <- robArto/client/status <- Rust gateway <- robArto/braccio/status <- Braccio
```

The Uno and clients connect directly to the broker started by the gateway. Its
internal relay subscribes to `robArto/client/motors`, validates six
comma-separated motor angles using the same limits as the sketch, then
republishes valid payloads to `robArto/motors`. Invalid input is logged and
not forwarded. This is the API-facing validation layer: malformed client
commands are rejected at the gateway before they reach the Braccio.

The sketch independently parses and range-checks every command before queuing
it. This is an actuator safety guard, not a replacement for the gateway's
client-facing validation. The broker currently uses shared credentials without
topic-level access controls, so an MQTT client could publish directly to
`robArto/motors` and bypass the relay. The MCU must therefore continue to
reject malformed or out-of-range commands itself. Topic separation makes the
gateway the intended route, but this broker configuration does not enforce
that route against a client that publishes directly to the Braccio topic.
Strict gateway-only publishing requires topic ACLs and separate client/device
permissions. Keep the gateway's documented limits aligned with the sketch's
limits.

Copy `gateway/.env.example` to `gateway/.env` to override the gateway's
runtime settings. The gateway loads this file regardless of its working
directory; existing shell environment variables take precedence. Topic names,
broker listen address, relay client ID, keepalive, and reconnect delay can be
changed there; restart the gateway after editing it. The Python sender reads
`MQTT_INPUT_TOPIC`, `MQTT_CLIENT_STATUS_TOPIC`, and optional credentials from
the same file. `MQTT_BRACCIO_STATUS_TOPIC` must match `mqtt_status_topic` in
the Arduino sketch. The client should subscribe to `MQTT_CLIENT_STATUS_TOPIC`,
not the Arduino's device-facing status topic.
If you change `MQTT_BRACCIO_TOPIC`, update the Arduino sketch subscription to
match it as well.

MQTT credentials are read from root `robArto_secrets.h` by default, keeping
them aligned with the Arduino and Python sender. You can instead set
`MQTT_USERNAME` and `MQTT_PASSWORD` in `gateway/.env`; if set, configure the
same credentials on the Arduino (the Python sender also reads these overrides).

```sh
cp -n gateway/.env.example gateway/.env
cd gateway
cargo run
```

If you do not create `gateway/.env`, the documented defaults are used. The
embedded broker replaces the separate Mosquitto process. Keep it running while
using the Python sender or Braccio. It uses MQTT username/password
authentication but no TLS; keep it on a trusted local network and do not
expose port 1883 to the public internet.

Run the gateway validator tests with:

```sh
cd gateway
cargo test
```

The middleware was smoke-tested with its embedded broker on loopback: the
Python sender's valid commands were forwarded to `robArto/motors`, and an
out-of-range gripper angle was rejected without forwarding. No physical arm
was connected during this relay test.

The Uno R4 WiFi requires a 2.4GHz network. The gateway broker can be entirely
local—no internet access is required—but must be reachable over the LAN. Set
`ROBARTO_MQTT_BROKER` in `robArto_secrets.h` to the gateway host's LAN IP, not
`localhost` (which would refer to the Uno itself).

### Local credentials

Install the `PubSubClient` Arduino library and create `robArto_secrets.h` in
the sketch directory:

```cpp
#define ROBARTO_WIFI_SSID "your-2.4GHz-SSID"
#define ROBARTO_WIFI_PASSWORD "your-Wi-Fi-password"
#define ROBARTO_MQTT_BROKER "192.168.1.10"
#define ROBARTO_MQTT_PORT 1883
#define ROBARTO_MQTT_USER "test-user"
#define ROBARTO_MQTT_PASSWORD "test-password"
```

`.gitignore` excludes this local file. The sketch fails compilation if the
file or any required setting is missing; never commit real credentials.

### Connection and diagnostics

The board calls `WiFi.begin()` at startup. When disconnected from MQTT, it
attempts to reconnect at most once per minute, and only when the sensor does
not detect a package. This avoids blocking a ready pickup with a failed broker
connection, but means an object continuously in range can defer initial
connection or reconnection. Keep the sensor clear while waiting for `mqtt=1`.

At 9600 baud, the periodic `diag` line reports:

| Field | Meaning |
| --- | --- |
| `mqtt` | MQTT connected (`1`) or disconnected (`0`) |
| `wifi` | WiFiS3 status code (`3` was `WL_CONNECTED` in this test) |
| `ip` | Uno's local IP address |
| `broker` | Configured MQTT broker IP |
| `check-ms` | Time in connection maintenance/reconnect |
| `loop-us` | Time spent servicing `mqtt_client.loop()` |
| `sensor-ms` | Time spent reading the ultrasonic sensor |
| `d` | Measured distance in cm, or `-1` out of range |
| `q` | Number of queued motor commands |

## Repeatable LAN test

1. Connect the Uno and broker host to the same 2.4GHz LAN. Internet access is
   not needed. Create the local credentials header above.
2. Start the gateway with `cd gateway && cargo run`. It starts the broker and
   the validation relay on port 1883.
3. Keep the sensor clear, open Serial Monitor at 9600 baud, and wait for
   `mqtt=1`. The broker should log client `robArto-uno-r4` connecting and
   subscribing to `robArto/motors`.
4. First verify the client-to-gateway path without movement by publishing
   malformed input:

   ```sh
   mosquitto_pub -h <BROKER_IP> -p 1883 -u <MQTT_USER> -P <MQTT_PASSWORD> \
     -t robArto/client/motors -m invalid
   ```

   The gateway should log a rejected command; nothing is forwarded to the
   Braccio.
5. Only after confirming the arm's current pose and clearing its path, publish
   a valid command. For example:

   ```sh
   mosquitto_pub -h <BROKER_IP> -p 1883 -u <MQTT_USER> -P <MQTT_PASSWORD> \
     -t robArto/client/motors -m '90,45,180,180,90,10'
   ```

   The gateway forwards it to `robArto/motors`, and the sketch should print
   `Executing queued MQTT motor command` followed by `MQTT motor command
   finished`. Do not use retained messages: a retained motor command may be
   replayed on subscription. These are absolute angles, not a safe trajectory;
   a valid command can cause large movement from the arm's current position.
   This sketch smooths the shoulder only, so assess the other joints' path
   before testing.

## Send the staged pose from Python

With the MQTT broker running and the Uno subscribed, install the Python
dependency and inspect the planned messages from the repository root:

```sh
python3 -m pip install -r scripts/requirements.txt
python3 scripts/move_braccio.py --dry-run
```

To publish the three staged messages, run:

```sh
python3 scripts/move_braccio.py
```

The script reads broker settings from the root `robArto_secrets.h`, prints all
targets, validates each motor range, and requires typing `MOVE`. It publishes
to the gateway input topic `robArto/client/motors` in order with two seconds
between messages and QoS 1. It also subscribes to the status topic, prints
updates, and remains connected until stopped with Ctrl+C; it does not start
the gateway. The gateway starts
its own broker, so no separate Mosquitto service should be running on the same
port. The current sequence commands M1 (base) to 5 degrees and ends with M6 (gripper)
at 73 degrees. Since commands are absolute, confirm the base is already at 5 degrees
and the full movement path is clear before confirming; otherwise the base will
rotate to 5. The staged values are not a collision-checked trajectory or a
guarantee of vertical extension. Start the gateway first.

The sketch limits M6 to 10-73 degrees, and automatic pickup now closes it at
73 degrees to match that limit. A command with M6=90 is rejected; the sketch
prints the offending motor and allowed range before rejecting the command.

## Experiment record (2026-12-15)

- During the initial hardware test, the Uno connected to a separately run
  authenticated Mosquitto broker at
  `192.168.1.159:1883` from `192.168.1.158` as `robArto-uno-r4` and subscribed
  to `robArto/motors`. A malformed `invalid` payload reached the board and was
  rejected without movement.
- These staged commands were delivered to the board:
  `90,60,150,150,90,10`, `90,75,120,120,90,10`, and
  `90,90,90,90,90,10`. The arm moved, but the user reported that the motion
  was too exaggerated. This demonstrated that valid MQTT messages actuate the
  arm; it did not establish that the pose sequence is collision-safe.
- The Python sender was moved to `scripts/move_braccio.py`. Its current staged
  targets are `5,60,120,150,90,10`, `5,80,100,120,90,10`, and
  `5,90,90,90,90,73`. The first angle is the base target, so this sequence
  rotates the base to 5 degrees unless it is already there. This current
  sequence has only been checked with `--dry-run` and a loopback-only broker;
  it has not been run on the physical arm.
- The first gateway implementation was only an MQTT client/relay and failed
  with `Connection refused` when no standalone broker was running. The
  corrected gateway embeds the broker, so no Mosquitto broker process is
  needed.
- The embedded-broker gateway was tested on loopback using the Python sender:
  all three commands reached `robArto/motors`, and an invalid M6=90 command
  was rejected. This test did not connect to or move the physical arm.
- An MQTT command with M6=90 is rejected because the documented limit is
  10-73. The automatic close angle was aligned from 80 to the supported maximum
  of 73, and rejected commands now report the motor and allowed range.
- The current sketch compiles for `arduino:renesas_uno:unor4wifi`; the Braccio
  library still emits an architecture compatibility warning. Local MQTT
  credentials remain in the git-ignored root `robArto_secrets.h`.
