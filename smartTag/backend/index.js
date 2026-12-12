const mqtt = require("mqtt");
const db = require("./firebase");

const {
    startRemoteConfig,
    stopRemoteConfig,
    saveConfigAck
} = require("./remoteConfig");

const BROKER_URL = process.env.MQTT_BROKER_URL;
const MQTT_TOPICS = [
    "smarttag/+/events",
    "smarttag/+/location",
    "smarttag/ST-042/config/ack"
];

const client = mqtt.connect(BROKER_URL);

client.on("connect", () => {

    console.log("Conectado ao broker MQTT");

    client.subscribe(
        MQTT_TOPICS,
        { qos: 1 },
        (error, granted) => {

            if (
                error ||
                !granted ||
                granted.some(topic => topic.qos === 128)
            ) {

                console.error(
                    "Erro na inscrição MQTT",
                    error?.message || "Inscrição recusada"
                );

                return;
            }

            console.log(
                "Inscrito nos tópicos:",
                MQTT_TOPICS
            );

            startRemoteConfig(client);
        }
    );
});

client.on("close", () => {

    stopRemoteConfig();

    console.log("Conexão MQTT encerrada");
});

client.on("message", async (topic, message) => {
    try {
        const [prefix, deviceId, ...topicParts] = topic.split("/");

        const messageType = topicParts.join("/");

        const data = JSON.parse(message.toString());

        if (!/^[a-zA-Z0-9_-]+$/.test(deviceId)) {
            console.warn("Dispositivo inválido");
            return;
        }

        switch (messageType) {

            case "events":

                if (
                    !data ||
                    data.impact !== true ||
                    !Number.isFinite(data.acceleration_mps2)
                ) {
                    console.warn("Evento inválido");
                    return;
                }

                const eventId = await saveEvent(deviceId, data);

                console.log("\nNovo impacto recebido");
                console.log("Dispositivo:", deviceId);
                console.log("Aceleração:", data.acceleration_mps2);
                console.log("Evento salvo:", eventId);

                break;

            case "location":

                if (!isValidLocation(data)) {
                    console.warn("Localização GPS inválida");
                    return;
                }

                const locationId = await saveLocation(deviceId, data);

                console.log("\nNova localização recebida");
                console.log("Dispositivo:", deviceId);
                console.log("Latitude:", data.latitude_deg);
                console.log("Longitude:", data.longitude_deg);
                console.log("Velocidade:", data.speed_kmh, "km/h");
                console.log("Localização salva:", locationId);

                break;

            case "config/ack": {

                const confirmed = await saveConfigAck(
                    deviceId,
                    data
                );

                if (confirmed) {

                    console.log(
                        "Configuração confirmada pela tag:",
                        deviceId
                    );

                    console.log(
                        "Limite aplicado:",
                        data.impact_threshold_mps2,
                        "m/s²"
                    );

                } else {

                    console.warn(
                        "Confirmação inválida ou desatualizada"
                    );
                }

                break;
            }
                
            default:

                console.warn("Tipo de mensagem desconhecido");
                break;
        }

    } catch (error) {
        console.error("Erro ao processar mensagem:", error.message);
    }
});


async function saveEvent(deviceId, data) {
    const eventsRef = db.ref(`devices/${deviceId}/events`);

    const eventRef = eventsRef.push();

    await eventRef.set({
        ...data,
        type: "impact",
        received_at: Date.now()
    });

    return eventRef.key;
}

function isValidLocation(data) {
    return (
        data !== null &&
        typeof data === "object" &&

        data.position_valid === true &&

        Number.isFinite(data.latitude_deg) &&
        Number.isFinite(data.longitude_deg) &&

        data.latitude_deg >= -90 &&
        data.latitude_deg <= 90 &&

        data.longitude_deg >= -180 &&
        data.longitude_deg <= 180
    );
}


async function saveLocation(deviceId, data) {

    const deviceRef = db.ref(`devices/${deviceId}`);

    const locationId = deviceRef
        .child("locations")
        .push()
        .key;

    const location = {
        ...data,
        received_at: Date.now()
    };

    await deviceRef.update({
        [`locations/${locationId}`]: location,
        last_location: location
    });

    return locationId;
}
