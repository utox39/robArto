#include <Braccio.h>
#include <Servo.h>

#define TRIGGER_PIN 4
#define ECHO_PIN 2

#define DISTANCE_THRESHOLD 10

Servo base;
Servo shoulder;
Servo elbow;
Servo wrist_rot;
Servo wrist_ver;
Servo gripper;

const int g_elbow_down = 3;
const int g_elbow_up = 45;
const int g_base_pickup = 5;
const int g_base_putdown = 107;
const int g_gripper_open = 10;
const int g_gripper_closed = 80;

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

// Return the distance read by the ultrsonic sensor.
// -1 if the out of range.
long readDistance() {
  digitalWrite(TRIGGER_PIN, LOW);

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

bool detectObject(long threshold) {
  long distance = readDistance();
  Serial.println(distance);
  return (distance > -1 && distance <= threshold);
}

/*
  Step Delay: a milliseconds delay between the movement of each servo. Allowed values from 10 to 30 msec.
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

  delay(Vdelay);
  shoulder.write(Vshoulder);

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

void pickup() {
  betterServoMovement(65, g_base_pickup, 90, g_elbow_down, 30, 90, g_gripper_open);

  delay(500);
  gripper.write(g_gripper_closed);
  delay(1500);

  elbow.write(g_elbow_up);
  delay(1000);
}

void putdown() {
  base.write(g_base_putdown);
  delay(1000);

  elbow.write(g_elbow_down);
  delay(1000);

  gripper.write(g_gripper_open);
  delay(1500);

  elbow.write(g_elbow_up);
  delay(1000);

  base.write(g_base_pickup);
  delay(1500);
}

void loop() {
  /*
   Step Delay: a milliseconds delay between the movement of each servo. Allowed values from 10 to 30 msec.
   M1=base degrees. Allowed values from 0 to 180 degrees
   M2=shoulder degrees. Allowed values from 15 to 165 degrees
   M3=elbow degrees. Allowed values from 0 to 180 degrees
   M4=wrist vertical degrees. Allowed values from 0 to 180 degrees
   M5=wrist rotation degrees. Allowed values from 0 to 180 degrees
   M6=gripper degrees. Allowed values from 10 to 73 degrees. 10: the tongue is open, 73: the gripper is closed.
  */
  // (step delay, M1, M2, M3, M4, M5, M6);

  delay(500);
  if (detectObject(DISTANCE_THRESHOLD)) {
    pickup();
    putdown();
  }
}
