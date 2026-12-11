// =====================================================================
//  Braccio base clip-on enclosure for an HC-SR04 ultrasonic sensor
// ---------------------------------------------------------------------
//  A C-shaped snap ring hugs the (round) Braccio base; a housing on the
//  front holds the HC-SR04. The PCB slides in from the top, with the
//  transducers going down through U-slots in the front wall and the
//  header pins pointing UP, so the wires exit from the open top.
//
//  >>> MEASURE YOUR BASE: set base_d to the real diameter of the part
//  >>> you are clipping onto, then print a test ring (part = "ring").
//
//  All dimensions in mm.
// =====================================================================

/* [What to render] */
part = "all"; // [all, ring]

/* [Braccio base] */
// Outer diameter of the base where the clip goes (MEASURE THIS!)
base_d     = 105;
// Gap between base and ring (raise if too tight, lower if it slips)
fit_clr    = 0.3;

/* [Clip ring] */
// Ring height
ring_h     = 12;
// Ring wall thickness (thinner = more flexible snap)
ring_wall  = 2.4;
// How much of the circle the ring wraps (>180 to snap, ~230-260 is good)
wrap_angle = 240;
// Inner edge chamfer (helps pushing it on)
chamfer    = 0.8;

/* [HC-SR04 sensor] */
pcb_w      = 50;    // PCB width
pcb_h      = 20;    // PCB height
pcb_t      = 1.6;   // PCB thickness
tx_d       = 16;    // transducer diameter
tx_pitch   = 26;    // transducer centre-to-centre distance
tx_z       = 10;    // transducer centre height from PCB bottom edge
xtal_w     = 12;    // crystal notch width (crystal sits between transducers)
xtal_depth = 7;     // crystal notch depth from the top of the PCB
back_space = 5;     // room behind the PCB for components
sens_clr   = 0.4;   // clearance around the PCB / transducers

/* [Housing] */
front_wall = 2;     // wall the transducers poke through
side_wall  = 2;
floor_t    = 2;
back_wall  = 2;     // extra material between ring and cavity
ledge      = 1.5;   // ledges that hold the PCB against the front wall
// Lift the whole housing (e.g. to clear something on the table)
housing_z  = 0;

$fn = 120;

// ---------------------------------------------------------------------
// derived values
// ---------------------------------------------------------------------
r_in   = base_d / 2 + fit_clr;
r_out  = r_in + ring_wall;

cav_w   = pcb_w + 2 * sens_clr;           // PCB slot width
slot_t  = pcb_t + sens_clr;               // PCB slot thickness
hous_w  = cav_w + 2 * side_wall;
hous_h  = floor_t + pcb_h + sens_clr;
cav_y0  = r_out + back_wall;              // back of cavity
pcb_y0  = cav_y0 + back_space;            // back face of the PCB slot
front_y = pcb_y0 + slot_t;                // inside of front wall
hous_y1 = front_y + front_wall;           // outer front face
// where the housing starts at the back (inside the ring wall)
hous_y0 = sqrt(max(r_in * r_in - (hous_w / 2) * (hous_w / 2), 0));

// ---------------------------------------------------------------------
// clip ring (opening faces -Y, sensor faces +Y)
// ---------------------------------------------------------------------
module ring_body() {
    // ring wraps symmetric around +Y
    a0 = 90 - wrap_angle / 2;
    rotate([0, 0, a0])
        rotate_extrude(angle = wrap_angle)
            translate([r_in, 0]) square([ring_wall, ring_h]);

    // rounded, slightly flared tips so it slides onto the base
    for (s = [-1, 1]) {
        a = 90 + s * wrap_angle / 2;
        rotate([0, 0, a])
            translate([r_in + ring_wall / 2, 0, 0])
                cylinder(d = ring_wall * 1.6, h = ring_h, $fn = 32);
    }
}

module ring_cut() {
    // the base itself + chamfers on the inner edges
    translate([0, 0, -1]) cylinder(r = r_in, h = ring_h + hous_h + housing_z + 2);
    translate([0, 0, -0.01])
        cylinder(r1 = r_in + chamfer, r2 = r_in, h = chamfer);
    translate([0, 0, ring_h - chamfer + 0.01])
        cylinder(r1 = r_in, r2 = r_in + chamfer, h = chamfer);
}

// ---------------------------------------------------------------------
// sensor housing
// ---------------------------------------------------------------------
module housing_body() {
    translate([-hous_w / 2, hous_y0, housing_z])
        cube([hous_w, hous_y1 - hous_y0, hous_h]);
    // fill below a lifted housing so it stays attached to the ring
    if (housing_z > 0)
        translate([-hous_w / 2, hous_y0, 0])
            cube([hous_w, cav_y0 - hous_y0, housing_z]);
}

module u_slot(w, z_bottom, y0, y1) {
    // vertical slot open at the top, round bottom
    translate([0, y0, z_bottom]) rotate([-90, 0, 0])
        cylinder(d = w, h = y1 - y0);
    translate([-w / 2, y0, z_bottom]) cube([w, y1 - y0, hous_h * 2]);
}

module housing_cut() {
    z0 = housing_z + floor_t;
    // PCB slot (full width, right behind the front wall)
    translate([-cav_w / 2, pcb_y0, z0]) cube([cav_w, slot_t, hous_h]);
    // component space behind the PCB (narrower -> ledges hold the PCB)
    translate([-cav_w / 2 + ledge, cav_y0, z0])
        cube([cav_w - 2 * ledge, back_space + 0.01, hous_h]);
    // transducer U-slots through the front wall
    for (s = [-1, 1])
        translate([s * tx_pitch / 2, 0, 0])
            u_slot(tx_d + 2 * sens_clr, z0 + tx_z, front_y - 0.01, hous_y1 + 1);
    // crystal notch
    translate([-xtal_w / 2, front_y - 0.01, z0 + pcb_h - xtal_depth])
        cube([xtal_w, front_wall + 1, hous_h]);
}

// ---------------------------------------------------------------------
// assembly
// ---------------------------------------------------------------------
module enclosure() {
    difference() {
        union() {
            ring_body();
            if (part == "all") housing_body();
        }
        ring_cut();
        if (part == "all") housing_cut();
    }
}

enclosure();

// Ghost of the base for reference (not exported: % = background)
%translate([0, 0, -5]) cylinder(d = base_d, h = ring_h + 30);
