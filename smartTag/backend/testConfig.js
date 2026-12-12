
const db = require("./firebase");

const { randomUUID } = require("node:crypto");

const {
    isValidConfig
} = require("./remoteConfig");

async function testConfig() {

    try {

        const threshold = Number(process.argv[2]);

        const config = {

            version: randomUUID(),

            impact_threshold_mps2: threshold
        };

        if (!isValidConfig(config)) {

            throw new Error(
                "Informe um limite entre 10 e 100 m/s²"
            );
        }

        await db.ref(
            "devices/ST-042/config/desired"
        ).set(config);

        console.log("Configuração solicitada:");

        console.log(config);

    } catch (error) {

        console.error(error.message);

        process.exitCode = 1;

    } finally {

        await db.app.delete();
    }
}

testConfig();
