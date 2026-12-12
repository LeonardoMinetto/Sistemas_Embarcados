const db = require("./firebase");

async function testConnection() {
    try {
        await db.ref("test").set({
            message: "SmartTag conectado ao Firebase",
            timestamp: Date.now()
        });

        console.log("Dados salvos com sucesso!");

    } catch (error) {
        console.error("Erro:", error.message);
    } finally {
        await db.app.delete();
    }
}

testConnection();