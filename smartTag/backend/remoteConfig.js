const db = require("./firebase");

const DEVICE_ID = "ST-042";

const CONFIG_TOPIC =
    `smarttag/${DEVICE_ID}/config`;

const MIN_IMPACT_THRESHOLD = 10;
const MAX_IMPACT_THRESHOLD = 100;

const configRef = db.ref(
    `devices/${DEVICE_ID}/config`
);

const desiredRef = configRef.child("desired");

let configListener = null;

function isValidConfig(config) {

    return (
        config &&
        typeof config === "object" &&

        typeof config.version === "string" &&
        /^[a-zA-Z0-9_-]{1,80}$/.test(config.version) &&

        Number.isFinite(config.impact_threshold_mps2) &&

        config.impact_threshold_mps2 >=
            MIN_IMPACT_THRESHOLD &&

        config.impact_threshold_mps2 <=
            MAX_IMPACT_THRESHOLD
    );
}

function stopRemoteConfig() {

    if (configListener) {

        desiredRef.off("value", configListener);

        configListener = null;
    }
}


function startRemoteConfig(client) {

    stopRemoteConfig();

    console.log("Monitorando configurações da tag");

    let lastPublishedPayload = null;

    configListener = (snapshot) => {

        const config = snapshot.val();

        if (!config) {
            return;
        }

        if (!isValidConfig(config)) {

            console.warn("Configuração inválida");

            return;
        }

        if (!client.connected) {

            console.warn("Broker MQTT desconectado");

            return;
        }

        const payload = JSON.stringify({

            version: config.version,

            impact_threshold_mps2:
                config.impact_threshold_mps2
        });

        if (payload === lastPublishedPayload) {
            return;
        }

        lastPublishedPayload = payload;

        client.publish(
            CONFIG_TOPIC,
            payload,
            {
                qos: 1,
                retain: true
            },
            (error) => {

                if (error) {
                    if (lastPublishedPayload === payload) {
                        lastPublishedPayload = null;
                    }

                    console.error(
                        "Erro ao publicar configuração:",
                        error.message
                    );

                    return;
                }

                console.log("\nConfiguração enviada ao broker");

                console.log("Tópico:", CONFIG_TOPIC);

                console.log("Dados:", payload);
            }
        );
    };

    desiredRef.on("value", configListener);
}


async function saveConfigAck(deviceId, data) {

    if (
        deviceId !== DEVICE_ID ||
        !isValidConfig(data) ||
        data.status !== "applied"
    ) {

        console.warn("Confirmação inválida");

        return false;
    }

    const receivedAt = Date.now();

    const result = await configRef.transaction(
        (current) => {

            if (current === null) {
                return null;
            }

            const desired = current.desired;

            if (
                !desired ||
                desired.version !== data.version ||
                desired.impact_threshold_mps2 !==
                    data.impact_threshold_mps2
            ) {

                return undefined;
            }

            // Evita registrar novamente a mesma confirmação
            if (
                current.reported?.version === data.version &&
                current.reported?.status === "applied" &&
                current.reported?.impact_threshold_mps2 ===
                    data.impact_threshold_mps2
            ) {
                return current;
            }

            current.reported = {

                version: data.version,

                impact_threshold_mps2:
                    data.impact_threshold_mps2,

                status: "applied",

                received_at: receivedAt
            };

            return current;
        }
    );

    return (
        result.committed &&
        result.snapshot.child("reported/version").val()
            === data.version
    );
}

module.exports = {
    startRemoteConfig,
    stopRemoteConfig,
    saveConfigAck,
    isValidConfig
};