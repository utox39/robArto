"use strict";

const crypto = require("crypto");
const mqtt = require("mqtt");
const {
    DEFAULT_MOTORS_TOPIC,
    DEFAULT_STATUS_TOPIC,
    formatCommand,
    parseAngles,
    parseStatus,
    validateTopic,
} = require("./lib/command");

module.exports = function (RED) {
    function RobArtoBraccioNode(config) {
        RED.nodes.createNode(this, config);
        const node = this;

        let motorsTopic;
        let statusTopic;
        try {
            motorsTopic = validateTopic(config.motorsTopic || DEFAULT_MOTORS_TOPIC, "Motors topic");
            statusTopic = validateTopic(config.statusTopic || DEFAULT_STATUS_TOPIC, "Status topic");
            if (motorsTopic === statusTopic) {
                throw new Error("Motors and status topics must be distinct");
            }
        } catch (error) {
            node.error(error.message);
            node.status({ fill: "red", shape: "ring", text: "invalid config" });
            return;
        }

        const host = (config.host || "").trim();
        const port = Number(config.port) || 1883;
        if (!host || !Number.isInteger(port) || port < 1 || port > 65535) {
            node.error("Broker host and a valid port (1-65535) are required");
            node.status({ fill: "red", shape: "ring", text: "invalid config" });
            return;
        }

        const credentials = node.credentials || {};
        const clientId =
            (config.clientId || "").trim() ||
            `robArto-node-red-${crypto.randomBytes(4).toString("hex")}`;
        let lastStatus = null;

        const showStatus = () => {
            if (!client.connected) {
                node.status({ fill: "red", shape: "ring", text: "disconnected" });
            } else if (lastStatus) {
                node.status({ fill: "green", shape: "dot", text: `connected: ${lastStatus}` });
            } else {
                node.status({ fill: "green", shape: "ring", text: "connected" });
            }
        };

        node.status({ fill: "yellow", shape: "ring", text: "connecting" });
        const client = mqtt.connect({
            host,
            port,
            protocol: "mqtt",
            clientId,
            username: credentials.username || undefined,
            password: credentials.password || undefined,
            keepalive: 20,
            reconnectPeriod: 2000,
            connectTimeout: 10000,
            clean: true,
            // Never replay arm moves that were requested while offline.
            queueQoSZero: false,
        });

        client.on("connect", () => {
            client.subscribe(statusTopic, { qos: 1 }, (error) => {
                if (error) {
                    node.error(`Could not subscribe to ${statusTopic}: ${error.message}`);
                }
            });
            showStatus();
        });
        client.on("reconnect", () => {
            node.status({ fill: "yellow", shape: "ring", text: "reconnecting" });
        });
        client.on("close", showStatus);
        client.on("error", (error) => {
            node.warn(`MQTT error (${host}:${port}): ${error.message}`);
        });

        client.on("message", (topic, payload, packet) => {
            if (topic !== statusTopic) {
                return;
            }
            const status = parseStatus(payload);
            if (!status) {
                node.warn(`Unknown Braccio status on ${topic}: ${JSON.stringify(payload.toString())}`);
                return;
            }
            lastStatus = status;
            showStatus();
            node.send({ topic, payload: status, retained: Boolean(packet.retain) });
        });

        node.on("input", (msg, send, done) => {
            done =
                done ||
                ((error) => {
                    if (error) node.error(error, msg);
                });

            let command;
            try {
                command = formatCommand(parseAngles(msg.payload));
            } catch (error) {
                done(error);
                return;
            }
            if (!client.connected) {
                done(new Error("Not connected to the MQTT broker; command dropped"));
                return;
            }
            client.publish(motorsTopic, command, { qos: 1, retain: false }, (error) => {
                if (error) {
                    done(error);
                } else {
                    node.log(`Published ${command} to ${motorsTopic}`);
                    done();
                }
            });
        });

        node.on("close", (done) => {
            client.end(false, {}, () => done());
        });
    }

    RED.nodes.registerType("robarto-braccio", RobArtoBraccioNode, {
        credentials: {
            username: { type: "text" },
            password: { type: "password" },
        },
    });
};
