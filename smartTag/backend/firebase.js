const {
    initializeApp,
    applicationDefault
} = require("firebase-admin/app");

const { getDatabase } = require("firebase-admin/database");

const databaseURL = process.env.FIREBASE_DATABASE_URL;

console.log("URL do Firebase:", databaseURL);

if (!databaseURL) {
    throw new Error("Variável FIREBASE_DATABASE_URL não encontrada!");
}

initializeApp({
    credential: applicationDefault(),
    databaseURL: databaseURL
});

const db = getDatabase();

module.exports = db;