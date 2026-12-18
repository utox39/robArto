"use strict";

const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { test } = require("node:test");

const flows = JSON.parse(readFileSync(require.resolve("../node-red/flows.json"), "utf8"));
const DEFAULT_POSITION = { m1: 5, m2: 120, m3: 40, m4: 20, m5: 90, m6: 73 };

test("startup initializes the dashboard without sending a motor command", () => {
    const startup = flows.find(
        (node) => node.type === "function" && node.name === "default position"
    );
    assert.ok(startup);

    const context = new Map();
    const flow = {
        set: (key, value) => context.set(key, value),
    };
    const messages = new Function("flow", startup.func)(flow);

    assert.deepEqual(context.get("angles"), DEFAULT_POSITION);
    assert.equal(context.get("commanded"), null);
    assert.deepEqual(
        messages.map((message) => message.payload),
        Object.values(DEFAULT_POSITION)
    );
    assert.ok(
        startup.wires.every(([wire]) => flows.find((node) => node.id === wire)?.type === "ui-slider")
    );
});

test("dashboard places status and actions left of a four-row slider panel", () => {
    const page = flows.find((node) => node.type === "ui-page");
    const leftPanel = flows.find(
        (node) => node.type === "ui-group" && node.name === "Status & actions"
    );
    const sliderPanel = flows.find(
        (node) => node.type === "ui-group" && node.name === "Motion controls"
    );
    const status = flows.find((node) => node.type === "ui-text" && node.name === "Braccio status");
    const sliders = flows.filter((node) => node.type === "ui-slider");
    const buttons = flows.filter(
        (node) => node.type === "ui-button" && node.name !== "Send pose"
    );

    assert.ok(leftPanel);
    assert.ok(sliderPanel);
    assert.equal(page.path, "/robarto");
    assert.equal(leftPanel.order, 1);
    assert.equal(sliderPanel.order, 2);
    assert.equal(leftPanel.width, 4);
    assert.equal(sliderPanel.width, 8);
    assert.equal(status.group, leftPanel.id);
    assert.deepEqual(buttons.map((button) => button.group), buttons.map(() => leftPanel.id));
    assert.deepEqual(sliders.map((slider) => slider.group), sliders.map(() => sliderPanel.id));
    assert.ok(sliders.every((slider) => slider.width === 4));
    const sendPose = flows.find((node) => node.name === "Send pose");
    assert.equal(sendPose.group, sliderPanel.id);
    assert.equal(sendPose.width, 8);
});

test("Reset position commands the configured pose and updates every slider", () => {
    const resetButton = flows.find(
        (node) => node.type === "ui-button" && node.name === "Reset position"
    );
    const presetFunction = flows.find(
        (node) => node.type === "function" && node.name === "preset pose"
    );
    assert.ok(resetButton);
    assert.ok(presetFunction);
    assert.equal(resetButton.payload, "reset");

    const context = new Map([["commanded", null], ["angles", { ...DEFAULT_POSITION }]]);
    const flow = {
        get: (key) => context.get(key),
        set: (key, value) => context.set(key, value),
    };
    const runPreset = new Function("msg", "flow", "node", presetFunction.func);
    const messages = runPreset({ payload: resetButton.payload }, flow, { warn() {} });
    const expected = DEFAULT_POSITION;

    assert.deepEqual(messages[0].payload, expected);
    assert.deepEqual(context.get("angles"), expected);
    assert.deepEqual(
        messages.slice(1).map((message) => message && message.payload),
        [5, 120, 40, 20, 90, 73]
    );
});

test("gripper presets do nothing until a pose has been sent", () => {
    const presetFunction = flows.find(
        (node) => node.type === "function" && node.name === "preset pose"
    );
    const context = new Map([["commanded", null], ["angles", { ...DEFAULT_POSITION }]]);
    const warnings = [];
    const flow = {
        get: (key) => context.get(key),
        set: (key, value) => context.set(key, value),
    };
    const runPreset = new Function("msg", "flow", "node", presetFunction.func);

    assert.equal(
        runPreset({ payload: "close" }, flow, { warn: (warning) => warnings.push(warning) }),
        null
    );
    assert.match(warnings[0], /Send a pose or reset position/);
});
