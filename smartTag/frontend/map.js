import { db, auth } from "./firebase.js";
import {
    buildHistoryQuery,
    onPeriodChange
} from "./historyFilters.js";
import {
    ref,
    onValue,
    query,
    orderByChild,
    limitToLast
} from "https://www.gstatic.com/firebasejs/13.3.0/firebase-database.js";

import {
    onAuthStateChanged
} from "https://www.gstatic.com/firebasejs/13.3.0/firebase-auth.js";

const DEVICE_ID = "ST-042";
const MAX_LOCATIONS = 100;

const L = window.L;

const map = L.map("trackingMap").setView(
    [-14.2350, -51.9253],
    4
);

L.tileLayer(
    "https://tile.openstreetmap.org/{z}/{x}/{y}.png",
    {
        maxZoom: 19,
        attribution:
            '&copy; <a href="https://www.openstreetmap.org/copyright">OpenStreetMap</a> contributors'
    }
).addTo(map);


let tagMarker = null;

let lastCoordinates = null;

let unsubscribeLocations = null;

const routeLine = L.polyline([], {
    color: "#0891b2",
    weight: 4,
    opacity: 0.85
}).addTo(map);

const impactLayer = L.layerGroup().addTo(map);

let unsubscribeImpacts = null;

const MAX_IMPACTS = 100;
const GRAVITY = 9.80665;

const gpsElements = {
    status: document.querySelector("#gpsStatus"),
    latitude: document.querySelector("#gpsLatitude"),
    longitude: document.querySelector("#gpsLongitude"),
    speed: document.querySelector("#gpsSpeed"),
    altitude: document.querySelector("#gpsAltitude"),
    satellites: document.querySelector("#gpsSatellites"),
    lastUpdate: document.querySelector("#gpsLastUpdate"),
    count: document.querySelector("#gpsPositionCount"),
    centerButton: document.querySelector("#centerMapButton")
};


function isValidLocation(data) {
    return (
        data &&
        data.position_valid === true &&

        Number.isFinite(data.latitude_deg) &&
        Number.isFinite(data.longitude_deg) &&

        data.latitude_deg >= -90 &&
        data.latitude_deg <= 90 &&

        data.longitude_deg >= -180 &&
        data.longitude_deg <= 180 &&

        Number.isFinite(data.received_at) &&
        Number.isFinite(
            new Date(data.received_at).getTime()
        )
    );
}

function isValidImpact(event) {

    return (
        event &&
        event.impact === true &&
        event.gps_available === true &&

        Number.isFinite(event.acceleration_mps2) &&
        event.acceleration_mps2 >= 0 &&

        isValidLocation(event)
    );
}


function formatValue(value, decimals, unit = "") {

    if (!Number.isFinite(value)) {
        return "--";
    }

    return `${value.toFixed(decimals)}${unit}`;
}

function createImpactPopup(event) {

    const container = document.createElement("div");

    const title = document.createElement("strong");

    title.textContent = "Impacto detectado";

    container.appendChild(title);

    const impactG =
        event.acceleration_mps2 / GRAVITY;

    const details = [
        `Dispositivo: ${DEVICE_ID}`,

        `Intensidade: ${
            formatValue(event.acceleration_mps2, 1, " m/s²")
        }`,

        `Intensidade em g: ${
            formatValue(impactG, 2, " g")
        }`,

        `Temperatura interna: ${
            formatValue(event.temperature_c, 1, " °C")
        }`,

        `Recebido em: ${
            new Date(event.received_at).toLocaleString("pt-BR")
        }`
    ];

    details.forEach(detail => {

        const paragraph = document.createElement("p");

        paragraph.textContent = detail;

        container.appendChild(paragraph);
    });

    return container;
}

function renderGPS(location) {

    gpsElements.latitude.textContent =
        formatValue(location.latitude_deg, 6);

    gpsElements.longitude.textContent =
        formatValue(location.longitude_deg, 6);

    gpsElements.speed.textContent =
        formatValue(location.speed_kmh, 1, " km/h");

    gpsElements.altitude.textContent =
        formatValue(location.altitude_m, 1, " m");

    gpsElements.satellites.textContent =
        formatValue(location.satellites, 0);

    gpsElements.lastUpdate.textContent =
        new Date(location.received_at)
            .toLocaleString("pt-BR");

    gpsElements.status.textContent =
        "Última posição válida recebida";
}

function updateMap(locations) {

    if (locations.length === 0) {
        clearMap();
        return;
    }

    const coordinates = locations.map(location => [
        location.latitude_deg,
        location.longitude_deg
    ]);

    routeLine.setLatLngs(coordinates);

    const latestLocation =
        locations[locations.length - 1];

    lastCoordinates = [
        latestLocation.latitude_deg,
        latestLocation.longitude_deg
    ];

    if (!tagMarker) {

        tagMarker = L.marker(lastCoordinates)
            .addTo(map);

        tagMarker.bindPopup(`SmartTag ${DEVICE_ID}`);

        map.fitBounds(routeLine.getBounds(), {
            padding: [30, 30],
            maxZoom: 16
        });

    } else {

        tagMarker.setLatLng(lastCoordinates);

    }

    gpsElements.count.textContent =
        locations.length;

    renderGPS(latestLocation);
}

function renderImpactMarkers(events) {

    impactLayer.clearLayers();

    events.forEach(event => {

        const coordinates = [
            event.latitude_deg,
            event.longitude_deg
        ];

        const marker = L.circleMarker(coordinates, {
            radius: 8,
            color: "#ffffff",
            weight: 2,
            fillColor: "#ef4444",
            fillOpacity: 0.9
        });

        marker.bindPopup(
            createImpactPopup(event)
        );

        marker.addTo(impactLayer);
    });
}

function listenLocations() {

    if (unsubscribeLocations) {
        unsubscribeLocations();
    }

    gpsElements.status.textContent =
        "Sincronizando localizações...";

    const locationsRef = buildHistoryQuery(
        `devices/${DEVICE_ID}/locations`,
        MAX_LOCATIONS
    );

    unsubscribeLocations = onValue(
        locationsRef,

        (snapshot) => {

            const locations = [];

            snapshot.forEach(child => {

                const location = child.val();

                if (isValidLocation(location)) {
                    locations.push(location);
                }

            });

            console.log(
                "Localizações recebidas:",
                locations
            );

            updateMap(locations);
        },

        (error) => {

            console.error(
                "Erro ao consultar GPS:",
                error
            );

            clearMap();

            gpsElements.status.textContent =
                "Erro ao consultar localizações";
        }
    );
}

function listenImpactEvents() {

    if (unsubscribeImpacts) {
        unsubscribeImpacts();
    }

    const eventsRef = buildHistoryQuery(
        `devices/${DEVICE_ID}/events`,
        MAX_IMPACTS
    );

    unsubscribeImpacts = onValue(

        eventsRef,

        (snapshot) => {

            const events = [];

            snapshot.forEach(child => {

                const event = child.val();

                if (isValidImpact(event)) {
                    events.push(event);
                }

            });

            console.log(
                "Impactos com localização:",
                events
            );

            renderImpactMarkers(events);
        },

        (error) => {

            console.error(
                "Erro ao consultar impactos:",
                error
            );

            impactLayer.clearLayers();
        }
    );
}

function clearMap() {

    routeLine.setLatLngs([]);

    if (tagMarker) {
        map.removeLayer(tagMarker);
        tagMarker = null;
    }

    lastCoordinates = null;

    gpsElements.latitude.textContent = "--";
    gpsElements.longitude.textContent = "--";
    gpsElements.speed.textContent = "--";
    gpsElements.altitude.textContent = "--";
    gpsElements.satellites.textContent = "--";
    gpsElements.lastUpdate.textContent = "--";
    gpsElements.count.textContent = "0";

    gpsElements.status.textContent =
        "Nenhuma localização disponível";
}

onAuthStateChanged(auth, (user) => {

    if (unsubscribeLocations) {

        unsubscribeLocations();

        unsubscribeLocations = null;
    }

    if (unsubscribeImpacts) {

        unsubscribeImpacts();

        unsubscribeImpacts = null;
    }

    if (!user) {

        clearMap();

        impactLayer.clearLayers();

        gpsElements.status.textContent =
            "Usuário não autenticado";

        return;
    }

    listenLocations();

    listenImpactEvents();
});

gpsElements.centerButton.addEventListener(
    "click",
    () => {

        if (lastCoordinates) {
            map.setView(lastCoordinates, 16);
        }

    }
);

onPeriodChange(() => {

    if (auth.currentUser) {

        clearMap();

        impactLayer.clearLayers();

        listenLocations();

        listenImpactEvents();
    }
});