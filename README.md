# robArto

## MQTT control (Arduino Uno R4 WiFi)

The Uno subscribes to `robArto/motors`. A command is six comma-separated
integer angles in `M1,M2,M3,M4,M5,M6` order, for example
`90,45,90,90,90,10`. The accepted ranges are M1 0-180, M2 15-165, M3-M5
0-180, and M6 10-73.

The sketch validates each message and stores accepted commands in an
eight-command FIFO. If the queue is full, the newest command is dropped and
reported on Serial. MQTT is serviced during the existing blocking
pickup-and-putdown movement; queued commands execute after that movement and
before another sensor-triggered pickup. Commands and queued work are lost on
reset.

The Uno R4 WiFi requires a 2.4GHz network. The MQTT broker can be entirely
local—no internet access is required—but it must be reachable over the LAN.
Use the broker host's LAN IP in the sketch settings, not `localhost` (which
would refer to the Uno itself). Configure an authenticated broker listener on
the LAN; Mosquitto's default `mosquitto -v` listener accepts connections only
from the local machine.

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
2. Run an authenticated Mosquitto listener bound to the host's LAN IP, e.g.
   `192.168.1.10:1883`. Ensure client isolation is disabled if the AP has that
   option.
3. Keep the sensor clear, open Serial Monitor at 9600 baud, and wait for
   `mqtt=1`. The broker should log client `robArto-uno-r4` connecting and
   subscribing to `robArto/motors`.
4. First verify receipt without movement by publishing malformed input:

   ```sh
   mosquitto_pub -h <BROKER_IP> -p 1883 -u <MQTT_USER> -P <MQTT_PASSWORD> \
     -t robArto/motors -m invalid
   ```

   The sketch should print `Invalid MQTT motor command`; no motor command is
   queued.
5. Only after confirming the arm's current pose and clearing its path, publish
   a valid command. For example:

   ```sh
   mosquitto_pub -h <BROKER_IP> -p 1883 -u <MQTT_USER> -P <MQTT_PASSWORD> \
     -t robArto/motors -m '90,45,180,180,90,10'
   ```

   The sketch should print `Executing queued MQTT motor command` followed by
   `MQTT motor command finished`. Do not use retained messages: a retained
   motor command may be replayed on subscription. These are absolute angles,
   not a safe trajectory; a valid command can cause large movement from the
   arm's current position. This sketch smooths the shoulder only, so assess
   the other joints' path before testing.

## Experiment record (2026-12-11)

- Compiled for `arduino:renesas_uno:unor4wifi` with Arduino CLI 1.6.0 and
  `PubSubClient` 2.8. The Braccio library emitted an architecture compatibility
  warning, but compilation succeeded.
- Ran Mosquitto 2.1.4 with authentication, bound to the host LAN address
  `192.168.1.159:1883`. A local publisher/subscriber test confirmed payload
  delivery on `robArto/motors`.
- The Uno connected from `192.168.1.160` as `robArto-uno-r4`, received CONNACK,
  subscribed to `robArto/motors`, and maintained the session with MQTT
  PINGREQ/PINGRESP.
- Published a malformed payload; the broker forwarded it to the Uno and Serial
  reported it as invalid. No movement occurred for that test.
- Published valid angles `90,45,180,180,90,10`. The broker forwarded the
  command and the arm moved substantially. This confirmed the valid command
  path, but also showed those angles are not a safe transition from the arm's
  then-current pose. Do not treat the Braccio startup pose as a safe path from
  arbitrary positions.
- The temporary broker was stopped after testing. Local Wi-Fi/MQTT credentials
  remain only in the ignored `robArto_secrets.h`.
