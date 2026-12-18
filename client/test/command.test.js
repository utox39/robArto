"use strict";

const assert = require("node:assert/strict");
const { test } = require("node:test");
const {
    formatCommand,
    parseAngles,
    parseStatus,
    validateTopic,
} = require("../lib/command");

test("accepts arrays, strings, buffers and m1..m6 objects", () => {
    const expected = [90, 45, 90, 90, 90, 10];
    assert.deepEqual(parseAngles([90, 45, 90, 90, 90, 10]), expected);
    assert.deepEqual(parseAngles(" 90, 45,90,90 ,90,10\n"), expected);
    assert.deepEqual(parseAngles(Buffer.from("90,45,90,90,90,10")), expected);
    assert.deepEqual(parseAngles({ m1: 90, m2: 45, m3: 90, m4: 90, m5: 90, m6: 10 }), expected);
    assert.equal(formatCommand(expected), "90,45,90,90,90,10");
});

test("rejects the wrong number of angles", () => {
    assert.throws(() => parseAngles([90, 45, 90, 90, 90]));
    assert.throws(() => parseAngles("90,45,90,90,90,10,20"));
    assert.throws(() => parseAngles({ m1: 90, m2: 45 }));
});

test("rejects angles outside the gateway limits", () => {
    assert.throws(() => parseAngles("90,14,90,90,90,10"), /M2/);
    assert.throws(() => parseAngles("90,45,90,90,90,90"), /M6/);
    assert.throws(() => parseAngles("181,45,90,90,90,10"), /M1/);
});

test("rejects non-integer angles", () => {
    assert.throws(() => parseAngles("90,45,no,90,90,10"));
    assert.throws(() => parseAngles([90, 45.5, 90, 90, 90, 10]));
    assert.throws(() => parseAngles("-1,45,90,90,90,10"));
    assert.throws(() => parseAngles(42));
    assert.throws(() => parseAngles(null));
});

test("parses only known Braccio statuses", () => {
    for (const status of ["IDLE", "PICKUP", "PUTDOWN", "MANUAL"]) {
        assert.equal(parseStatus(Buffer.from(`${status}\n`)), status);
    }
    assert.equal(parseStatus(Buffer.from("unknown")), null);
});

test("rejects empty or wildcard topics", () => {
    assert.equal(validateTopic(" robArto/client/motors ", "t"), "robArto/client/motors");
    assert.throws(() => validateTopic("", "t"));
    assert.throws(() => validateTopic("robArto/+", "t"));
    assert.throws(() => validateTopic("robArto/#", "t"));
});
