#include <Braccio.h>
#include <Servo.h>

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

Servo base;
Servo shoulder;
Servo elbow;
Servo wrist_rot;
Servo wrist_ver;
Servo gripper;

const int g_shoulder_down = 110;
const int g_elbow_down = 30;
const int g_elbow_up = 45;
const int g_base_pickup = 5;
const int g_base_putdown = 107;
const int g_gripper_open = 10;
const int g_gripper_closed = 80;
const int step_delay = 150;

// Poses calculated by pickup() and reused by putdown(): shoulder, elbow, wrist tilt
int g_above[3];
int g_grab[3];

void setup() {
  pinMode(TRIGGER_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);

  Serial.begin(9600);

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

  long duration = pulseIn(ECHO_PIN, HIGH, 0);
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
  delay(Vdelay);
  base.write(Vbase);

  int current = shoulder.read();  // last angle written to the shoulder
  while (current != Vshoulder) {
    current += (Vshoulder > current) ? 1 : -1;
    shoulder.write(current);
    delay(SMOOTH_SHOULDER_DELAY);
  }

  delay(Vdelay);
  elbow.write(Velbow);

  // NOTE: Braccio library names are swapped: wrist_rot is pin 6 (M4, tilt),
  // wrist_ver is pin 5 (M5, rotation)
  delay(Vdelay);
  wrist_rot.write(Vwrist_ver);

  delay(Vdelay);
  wrist_ver.write(Vwrist_rot);

  delay(Vdelay);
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
  delay(1000);

  // lower onto it
  // (g_grab[0] % 90) + 5 to prevent the gripper to touch the ground
  betterServoMovement(step_delay, g_base_pickup, (g_grab[0] % 90) + 5, g_grab[1], g_grab[2], 90, g_gripper_open);
  delay(1000);

  gripper.write(g_gripper_closed);
  delay(1500);

  // lift straight up
  betterServoMovement(step_delay, g_base_pickup, g_shoulder_down, g_elbow_up, g_above[2], 90, g_gripper_closed);
  delay(1000);

  return true;
}

void putdown() {
  base.write(g_base_putdown);  // rotate while lifted
  delay(1000);

  // lower
  betterServoMovement(step_delay, g_base_putdown, 85, g_elbow_down, g_grab[2] + 40, 90, g_gripper_closed);
  delay(1000);

  gripper.write(g_gripper_open);
  delay(1500);

  // lift
  betterServoMovement(step_delay, g_base_putdown, g_shoulder_down, g_elbow_up, g_above[2], 90, g_gripper_open);
  delay(1000);

  base.write(g_base_pickup);
  delay(1500);
}

void loop() {
  delay(500);
  long d = readDistance();
  Serial.println(d);

  if (d > 0 && d <= DISTANCE_THRESHOLD) {
    if (pickup(d)) {
      putdown();
    }
  }
}