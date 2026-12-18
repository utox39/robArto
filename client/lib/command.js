"use strict";

// Keep these aligned with gateway/src/main.rs and robArto.ino.
const DEFAULT_MOTORS_TOPIC = "robArto/client/motors";
const DEFAULT_STATUS_TOPIC = "robArto/client/status";
const MOTOR_LIMITS = Object.freeze([
    [0, 180],
    [15, 165],
    [0, 180],
    [0, 180],
    [0, 180],
    [10, 73],
]);
const STATUSES = Object.freeze(["IDLE", "PICKUP", "PUTDOWN", "MANUAL"]);
const MOTOR_KEYS = Object.freeze(["m1", "m2", "m3", "m4", "m5", "m6"]);

function toAngle(value, motor) {
    if (typeof value === "string" && /^\s*\d+\s*$/.test(value)) {
        value = Number(value);
    }
    if (typeof value !== "number" || !Number.isInteger(value)) {
        throw new Error(`M${motor} angle must be an integer, got ${JSON.stringify(value)}`);
    }
    const [minimum, maximum] = MOTOR_LIMITS[motor - 1];
    if (value < minimum || value > maximum) {
        throw new Error(
            `M${motor} angle ${value} is outside its allowed range (${minimum}-${maximum})`
        );
    }
    return value;
}

/**
 * Accepts six angles as an array, a "M1,M2,M3,M4,M5,M6" string/Buffer, or an
 * object with m1..m6 keys, and returns the validated angles as numbers.
 */
function parseAngles(payload) {
    let values;
    if (Buffer.isBuffer(payload)) {
        payload = payload.toString("utf8");
    }
    if (Array.isArray(payload)) {
        values = payload;
    } else if (typeof payload === "string") {
        values = payload.trim().split(",");
    } else if (payload !== null && typeof payload === "object") {
        const missing = MOTOR_KEYS.filter((key) => !(key in payload));
        if (missing.length > 0) {
            throw new Error(`Missing motor angles: ${missing.join(", ")}`);
        }
        values = MOTOR_KEYS.map((key) => payload[key]);
    } else {
        throw new Error(
            "msg.payload must be an array of six angles, a comma-separated string, " +
                "or an object with m1..m6"
        );
    }
    if (values.length !== MOTOR_LIMITS.length) {
        throw new Error(`Expected exactly six motor angles, got ${values.length}`);
    }
    return values.map((value, index) => toAngle(value, index + 1));
}

function formatCommand(angles) {
    return angles.join(",");
}

/** Returns the known Braccio status in the payload, or null if it is unknown. */
function parseStatus(payload) {
    const status = Buffer.isBuffer(payload)
        ? payload.toString("utf8").trim()
        : String(payload).trim();
    return STATUSES.includes(status) ? status : null;
}

function validateTopic(topic, name) {
    const value = (topic || "").trim();
    if (!value || /[+#]/.test(value)) {
        throw new Error(`${name} must not be empty or contain MQTT wildcards`);
    }
    return value;
}

module.exports = {
    DEFAULT_MOTORS_TOPIC,
    DEFAULT_STATUS_TOPIC,
    MOTOR_LIMITS,
    STATUSES,
    formatCommand,
    parseAngles,
    parseStatus,
    validateTopic,
};
