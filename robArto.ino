#include <Braccio.h>
#include <Servo.h>
#include <WiFiS3.h>
#include <PubSubClient.h>
#include <string.h>

#if defined(__has_include)
#if __has_include("robArto_secrets.h")
#include "robArto_secrets.h"
#endif
#endif

#ifndef ROBARTO_WIFI_SSID
#error "Create robArto_secrets.h with the Wi-Fi and MQTT settings"
#endif
#ifndef ROBARTO_WIFI_PASSWORD
#error "ROBARTO_WIFI_PASSWORD is missing from robArto_secrets.h"
#endif
#ifndef ROBARTO_MQTT_BROKER
#error "ROBARTO_MQTT_BROKER is missing from robArto_secrets.h"
#endif
#ifndef ROBARTO_MQTT_PORT
#error "ROBARTO_MQTT_PORT is missing from robArto_secrets.h"
#endif
#ifndef ROBARTO_MQTT_USER
#error "ROBARTO_MQTT_USER is missing from robArto_secrets.h"
#endif
#ifndef ROBARTO_MQTT_PASSWORD
#error "ROBARTO_MQTT_PASSWORD is missing from robArto_secrets.h"
#endif

#define TRIGGER_PIN 4
#define ECHO_PIN 2

#define DISTANCE_THRESHOLD 20

#define SMOOTH_SHOULDER_DELAY 20

#define H 10              // table to shoulder joint (cm)
#define L1 13             // shoulder to elbow (cm)
#define L2 13             // elbow to wrist (cm)
#define L3 19             // wrist to gripper tip (cm)
#define SENSOR_OFFSET 12  // base axis to sensor (cm)
#define Z_ABOVE 9.0       // height of the "above" pose (cm)
#define Z_GRAB 3.0        // height of the grab pose (cm)

const char *wifi_ssid = ROBARTO_WIFI_SSID;
const char *wifi_password = ROBARTO_WIFI_PASSWORD;
const char *mqtt_broker = ROBARTO_MQTT_BROKER;
const uint16_t mqtt_port = ROBARTO_MQTT_PORT;
const char *mqtt_user = ROBARTO_MQTT_USER;
const char *mqtt_password = ROBARTO_MQTT_PASSWORD;
const char *mqtt_topic = "robArto/motors";
const char *mqtt_status_topic = "robArto/braccio/status";
const char *mqtt_client_id = "robArto-uno-r4";

const uint8_t COMMAND_QUEUE_SIZE = 8;
const unsigned long WIFI_RETRY_INTERVAL = 10000;
const unsigned long MQTT_RETRY_INTERVAL = 60000;

enum BraccioStatus : uint8_t {
  STATUS_IDLE,
  STATUS_PICKUP,
  STATUS_PUTDOWN,
  STATUS_MANUAL
};

Servo base;
Servo shoulder;
Servo elbow;
Servo wrist_rot;
Servo wrist_ver;
Servo gripper;

WiFiClient wifi_client;
PubSubClient mqtt_client(wifi_client);

const int g_shoulder_down = 110;
const int g_elbow_down = 30;
const int g_elbow_up = 45;
const int g_base_pickup = 5;
const int g_base_putdown = 107;
const uint8_t GRIPPER_MIN_ANGLE = 10;
const uint8_t GRIPPER_MAX_ANGLE = 73;
const uint8_t g_gripper_open = GRIPPER_MIN_ANGLE;
const uint8_t g_gripper_closed = GRIPPER_MAX_ANGLE;
const int step_delay = 150;

// Poses calculated by pickup() and reused by putdown(): shoulder, elbow, wrist tilt
int g_above[3];
int g_grab[3];

struct MotorCommand {
  uint8_t angles[6];
};

MotorCommand command_queue[COMMAND_QUEUE_SIZE];
uint8_t command_queue_head = 0;
uint8_t command_queue_count = 0;
unsigned long last_wifi_attempt = 0;
unsigned long last_mqtt_attempt = 0;
unsigned long mqtt_service_time_us = 0;
BraccioStatus braccio_status = STATUS_IDLE;
bool status_needs_publish = true;

const char *statusName(BraccioStatus status) {
  switch (status) {
    case STATUS_PICKUP: return "PICKUP";
    case STATUS_PUTDOWN: return "PUTDOWN";
    case STATUS_MANUAL: return "MANUAL";
    case STATUS_IDLE:
    default: return "IDLE";
  }
}

void publishBraccioStatus() {
  if (!status_needs_publish || !mqtt_client.connected()) return;

  if (mqtt_client.publish(mqtt_status_topic, statusName(braccio_status), true)) {
    status_needs_publish = false;
    Serial.print("Published Braccio status: ");
    Serial.println(statusName(braccio_status));
  }
}

void setBraccioStatus(BraccioStatus status) {
  if (braccio_status == status) return;

  braccio_status = status;
  status_needs_publish = true;
  Serial.print("Braccio status changed locally: ");
  Serial.println(statusName(braccio_status));
  publishBraccioStatus();
}

bool parseMotorCommand(const byte *payload, unsigned int length, MotorCommand &command) {
  unsigned int position = 0;

  for (uint8_t motor = 0; motor < 6; motor++) {
    while (position < length && (payload[position] == ' ' || payload[position] == '\t')) position++;
    if (position == length || payload[position] < '0' || payload[position] > '9') return false;

    unsigned int angle = 0;
    while (position < length && payload[position] >= '0' && payload[position] <= '9') {
      angle = angle * 10 + payload[position] - '0';
      if (angle > 180) return false;
      position++;
    }

    uint8_t minimum = motor == 1 ? 15 : (motor == 5 ? GRIPPER_MIN_ANGLE : 0);
    uint8_t maximum = motor == 1 ? 165 : (motor == 5 ? GRIPPER_MAX_ANGLE : 180);
    if (angle < minimum || angle > maximum) {
      Serial.print("M");
      Serial.print(motor + 1);
      Serial.print(" angle ");
      Serial.print(angle);
      Serial.print(" outside allowed range ");
      Serial.print(minimum);
      Serial.print("-");
      Serial.println(maximum);
      return false;
    }
    command.angles[motor] = angle;

    while (position < length && (payload[position] == ' ' || payload[position] == '\t')) position++;
    if (motor < 5) {
      if (position == length || payload[position] != ',') return false;
      position++;
    }
  }

  while (position < length && (payload[position] == ' ' || payload[position] == '\t' ||
                               payload[position] == '\r' || payload[position] == '\n')) position++;
  return position == length;
}

void enqueueMotorCommand(const MotorCommand &command) {
  if (command_queue_count == COMMAND_QUEUE_SIZE) {
    Serial.println("MQTT command queue full; dropping newest command");
    return;
  }

  uint8_t tail = (command_queue_head + command_queue_count) % COMMAND_QUEUE_SIZE;
  command_queue[tail] = command;
  command_queue_count++;
  Serial.print("Queued MQTT motor command; queue size=");
  Serial.println(command_queue_count);
}

bool dequeueMotorCommand(MotorCommand &command) {
  if (command_queue_count == 0) return false;

  command = command_queue[command_queue_head];
  command_queue_head = (command_queue_head + 1) % COMMAND_QUEUE_SIZE;
  command_queue_count--;
  return true;
}

void betterServoMovement(int Vdelay, int Vbase, int Vshoulder, int Velbow,
                         int Vwrist_ver, int Vwrist_rot, int Vgripper);

void mqttCallback(char *topic, byte *payload, unsigned int length) {
  if (strcmp(topic, mqtt_topic) != 0) return;

  MotorCommand command;
  if (!parseMotorCommand(payload, length, command)) {
    Serial.println("Invalid MQTT motor command");
    return;
  }

  enqueueMotorCommand(command);
}

void serviceMqtt() {
  if (!mqtt_client.connected()) return;

  unsigned long started = micros();
  mqtt_client.loop();
  publishBraccioStatus();
  mqtt_service_time_us += micros() - started;
}

void cooperativeDelay(unsigned long duration) {
  unsigned long started = millis();
  while (millis() - started < duration) {
    serviceMqtt();
    delay(10);
  }
}

void maintainMqttConnection() {
  if (WiFi.status() != WL_CONNECTED) {
    if (millis() - last_wifi_attempt >= WIFI_RETRY_INTERVAL) {
      last_wifi_attempt = millis();
      WiFi.begin(wifi_ssid, wifi_password);
    }
    return;
  }

  if (mqtt_client.connected()) {
    serviceMqtt();
    return;
  }

  if (millis() - last_mqtt_attempt < MQTT_RETRY_INTERVAL) return;
  last_mqtt_attempt = millis();

  bool connected = mqtt_user[0] == '\0'
                       ? mqtt_client.connect(mqtt_client_id)
                       : mqtt_client.connect(mqtt_client_id, mqtt_user, mqtt_password);
  if (!connected) {
    Serial.println("MQTT connection failed");
    return;
  }

  if (!mqtt_client.subscribe(mqtt_topic)) {
    Serial.println("MQTT subscription failed");
    mqtt_client.disconnect();
    return;
  }
  status_needs_publish = true;
  publishBraccioStatus();
}

bool executeQueuedCommand() {
  MotorCommand command;
  if (!dequeueMotorCommand(command)) return false;

  Serial.print("Executing queued MQTT motor command: ");
  for (uint8_t motor = 0; motor < 6; motor++) {
    if (motor > 0) Serial.print(",");
    Serial.print(command.angles[motor]);
  }
  Serial.println();
  setBraccioStatus(STATUS_MANUAL);
  unsigned long started = millis();
  betterServoMovement(step_delay, command.angles[0], command.angles[1], command.angles[2],
                      command.angles[3], command.angles[4], command.angles[5]);
  Serial.print("MQTT motor command finished; elapsed ms=");
  Serial.println(millis() - started);
  if (command_queue_count == 0) setBraccioStatus(STATUS_IDLE);
  return true;
}

void setup() {
  pinMode(TRIGGER_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);

  Serial.begin(9600);
  mqtt_client.setServer(mqtt_broker, mqtt_port);
  mqtt_client.setCallback(mqttCallback);
  WiFi.begin(wifi_ssid, wifi_password);
  last_wifi_attempt = millis();
  last_mqtt_attempt = millis() - MQTT_RETRY_INTERVAL;

  // Initialization functions and set up the initial position for Braccio
  // All the servo motors will be positioned in the "safety" position:
  // Base (M1):90 degrees
  // Shoulder (M2): 45 degrees
  // Elbow (M3): 180 degrees
  // Wrist vertical (M4): 180 degrees
  // Wrist rotation (M5): 90 degrees
  // gripper (M6): 10 degrees
  Braccio.begin();
}

// Return the distance read by the ultrasonic sensor (cm).
// -1 if out of range.
long readDistance() {
  digitalWrite(TRIGGER_PIN, LOW);
  delayMicroseconds(2);

  digitalWrite(TRIGGER_PIN, HIGH);
  // Send a pulse of 10 microsec
  delayMicroseconds(10);
  digitalWrite(TRIGGER_PIN, LOW);

  long duration = pulseIn(ECHO_PIN, HIGH, 30000UL);
  long distance = 0.034 * duration / 2;

  if (duration > 1000) {
    return -1;
  }

  return distance;
}

// Inverse kinematics: finds the shoulder (m2), elbow (m3) and wrist tilt (m4)
// angles that put the gripper tip at horizontal distance r and height z.
// Returns false if no pose fits the servo limits.
bool solveIK(float r, float z, int &m2, int &m3, int &m4) {
  // try straight down first, then tilt until a pose fits the servo limits
  for (int phiDeg = -90; phiDeg <= 0; phiDeg++) {
    float phi = radians(phiDeg);
    float rw = r - L3 * cos(phi);
    float zw = z - L3 * sin(phi) - H;

    float c = (rw * rw + zw * zw - L1 * L1 - L2 * L2) / (2 * L1 * L2);
    if (c < -1 || c > 1) continue;  // out of reach

    float q2 = -acos(c);
    float q1 = atan2(zw, rw) - atan2(L2 * sin(q2), L1 + L2 * cos(q2));
    float q3 = phi - q1 - q2;

    m2 = round(degrees(q1));
    m3 = round(90 + degrees(q2));
    m4 = round(90 + degrees(q3));

    if (m2 >= 15 && m2 <= 165 && m3 >= 0 && m3 <= 180 && m4 >= 0 && m4 <= 180)
      return true;
  }
  return false;
}

/*
  Step Delay: a milliseconds delay between the movement of each servo.
  M1=base degrees. Allowed values from 0 to 180 degrees
  M2=shoulder degrees. Allowed values from 15 to 165 degrees
  M3=elbow degrees. Allowed values from 0 to 180 degrees
  M4=wrist vertical degrees. Allowed values from 0 to 180 degrees
  M5=wrist rotation degrees. Allowed values from 0 to 180 degrees
  M6=gripper degrees. Allowed values from 10 to 73 degrees. 10: the tongue is open, 73: the gripper is closed.
*/
// (step delay, M1, M2, M3, M4, M5, M6);
void betterServoMovement(int Vdelay, int Vbase, int Vshoulder, int Velbow, int Vwrist_ver, int Vwrist_rot, int Vgripper) {
  cooperativeDelay(Vdelay);
  base.write(Vbase);

  int current = shoulder.read();  // last angle written to the shoulder
  while (current != Vshoulder) {
    current += (Vshoulder > current) ? 1 : -1;
    shoulder.write(current);
    cooperativeDelay(SMOOTH_SHOULDER_DELAY);
  }

  cooperativeDelay(Vdelay);
  elbow.write(Velbow);

  // NOTE: Braccio library names are swapped: wrist_rot is pin 6 (M4, tilt),
  // wrist_ver is pin 5 (M5, rotation)
  cooperativeDelay(Vdelay);
  wrist_rot.write(Vwrist_ver);

  cooperativeDelay(Vdelay);
  wrist_ver.write(Vwrist_rot);

  cooperativeDelay(Vdelay);
  gripper.write(Vgripper);
}

// Picks up the object d cm from the sensor.
// Returns false if the object is out of reach.
bool pickup(long d) {
  float r = d + SENSOR_OFFSET;
  if (!solveIK(r, Z_ABOVE, g_above[0], g_above[1], g_above[2]) || !solveIK(r, Z_GRAB, g_grab[0], g_grab[1], g_grab[2])) {
    Serial.print("Out of reach, r = ");
    Serial.println(r);
    return false;
  }

  // above the object, open
  betterServoMovement(step_delay, g_base_pickup, g_above[0], g_above[1], g_above[2], 90, g_gripper_open);
  cooperativeDelay(1000);

  // lower onto it
  // (g_grab[0] % 90) + 5 to prevent the gripper to touch the ground
  betterServoMovement(step_delay, g_base_pickup, (g_grab[0] % 90) + 5, g_grab[1], g_grab[2], 90, g_gripper_open);
  cooperativeDelay(1000);

  gripper.write(g_gripper_closed);
  cooperativeDelay(1500);

  // lift straight up
  betterServoMovement(step_delay, g_base_pickup, g_shoulder_down, g_elbow_up, g_above[2], 90, g_gripper_closed);
  cooperativeDelay(1000);

  return true;
}

void putdown() {
  base.write(g_base_putdown);  // rotate while lifted
  cooperativeDelay(1000);

  // lower
  betterServoMovement(step_delay, g_base_putdown, 85, g_elbow_down, g_grab[2] + 40, 90, g_gripper_closed);
  cooperativeDelay(1000);

  gripper.write(g_gripper_open);
  cooperativeDelay(500);

  // lift
  betterServoMovement(step_delay, g_base_putdown, g_shoulder_down, g_elbow_up, g_above[2], 90, g_gripper_open);
  cooperativeDelay(500);

  base.write(g_base_pickup);
  cooperativeDelay(500);
}

void loop() {
  static unsigned long last_diagnostic = 0;
  unsigned long mqtt_service_at_start = mqtt_service_time_us;
  unsigned long mqtt_check_time_ms = 0;

  serviceMqtt();
  if (executeQueuedCommand()) return;

  cooperativeDelay(100);
  serviceMqtt();
  if (executeQueuedCommand()) return;

  unsigned long phase_started = millis();
  long d = readDistance();
  unsigned long sensor_read_time_ms = millis() - phase_started;

  // Avoid a blocking broker reconnect when a package is ready to be picked.
  if (d <= 0 || d > DISTANCE_THRESHOLD) {
    phase_started = millis();
    maintainMqttConnection();
    mqtt_check_time_ms += millis() - phase_started;
  }

  if (millis() - last_diagnostic >= 2000) {
    last_diagnostic = millis();
    Serial.print("diag t=");
    Serial.print(last_diagnostic);
    Serial.print(" mqtt=");
    Serial.print(mqtt_client.connected() ? 1 : 0);
    Serial.print(" wifi=");
    Serial.print(WiFi.status());
    Serial.print(" ip=");
    Serial.print(WiFi.localIP());
    Serial.print(" broker=");
    Serial.print(mqtt_broker);
    Serial.print(" check-ms=");
    Serial.print(mqtt_check_time_ms);
    Serial.print(" loop-us=");
    Serial.print(mqtt_service_time_us - mqtt_service_at_start);
    Serial.print(" sensor-ms=");
    Serial.print(sensor_read_time_ms);
    Serial.print(" d=");
    Serial.print(d);
    Serial.print(" q=");
    Serial.println(command_queue_count);
  }

  if (d > 0 && d <= DISTANCE_THRESHOLD) {
    Serial.print("Package detected; starting cycle at ms=");
    Serial.println(millis());
    setBraccioStatus(STATUS_PICKUP);
    if (pickup(d)) {
      setBraccioStatus(STATUS_PUTDOWN);
      putdown();
    }
    setBraccioStatus(STATUS_IDLE);
    Serial.print("Package cycle finished at ms=");
    Serial.println(millis());
  }
}