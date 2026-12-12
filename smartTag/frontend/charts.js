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

const Chart = window.Chart;

const DEVICE_ID = "ST-042";
const MAX_EVENTS = 100;
const MAX_CHART_EVENTS = 20;
const GRAVITY = 9.80665;

let unsubscribeCharts = null;

const analyticsElements = {

    status: document.querySelector("#analyticsStatus"),

    count: document.querySelector("#analyticsCount"),

    max: document.querySelector("#analyticsMax"),

    average: document.querySelector("#analyticsAverage"),

    impactChart: document.querySelector("#impactChart"),

    frequencyChart: document.querySelector("#frequencyChart")
};

Chart.defaults.color = "#8fa5b9";

Chart.defaults.borderColor = "#20384d";

Chart.defaults.font.family = "Arial, sans-serif";


const impactChart = new Chart(
    analyticsElements.impactChart,
    {
        type: "bar",

        data: {

            labels: [],

            datasets: [
                {
                    label: "Intensidade do impacto (g)",

                    data: [],

                    backgroundColor: "#2ed3c6",

                    borderRadius: 5,

                    borderSkipped: false
                }
            ]
        },

        options: {

            responsive: true,

            maintainAspectRatio: false,

            plugins: {
                legend: {
                    display: false
                }
            },

            scales: {

                x: {
                    title: {
                        display: true,
                        text: "Horário de recebimento"
                    }
                },

                y: {
                    beginAtZero: true,

                    title: {
                        display: true,
                        text: "Intensidade (g)"
                    }
                }
            }
        }
    }
);


const frequencyChart = new Chart(
    analyticsElements.frequencyChart,
    {
        type: "bar",

        data: {

            labels: [],

            datasets: [
                {
                    label: "Quantidade de impactos",

                    data: [],

                    backgroundColor: "#a991ff",

                    borderRadius: 5,

                    borderSkipped: false
                }
            ]
        },

        options: {

            responsive: true,

            maintainAspectRatio: false,

            plugins: {
                legend: {
                    display: false
                }
            },

            scales: {

                x: {
                    title: {
                        display: true,
                        text: "Data"
                    }
                },

                y: {
                    beginAtZero: true,

                    ticks: {
                        precision: 0
                    },

                    title: {
                        display: true,
                        text: "Ocorrências"
                    }
                }
            }
        }
    }
);

function isValidEvent(event) {

    return (
        event &&
        event.impact === true &&

        Number.isFinite(event.acceleration_mps2) &&
        event.acceleration_mps2 >= 0 &&

        Number.isFinite(event.received_at) &&

        Number.isFinite(
            new Date(event.received_at).getTime()
        )
    );
}


function renderStatistics(events) {

    analyticsElements.count.textContent =
        events.length;

    if (events.length === 0) {

        analyticsElements.max.textContent = "--";

        analyticsElements.average.textContent = "--";

        return;
    }

    const values = events.map(event =>
        event.acceleration_mps2 / GRAVITY
    );

    const maxImpact = Math.max(...values);

    const sum = values.reduce(
        (total, value) => total + value,
        0
    );

    const averageImpact = sum / values.length;

    analyticsElements.max.textContent =
        `${maxImpact.toFixed(2)} g`;

    analyticsElements.average.textContent =
        `${averageImpact.toFixed(2)} g`;
}



function renderImpactChart(events) {

    const recentEvents =
        events.slice(-MAX_CHART_EVENTS);

    impactChart.data.labels =
        recentEvents.map(event =>

            new Date(event.received_at)
                .toLocaleString("pt-BR", {
                    day: "2-digit",
                    month: "2-digit",
                    hour: "2-digit",
                    minute: "2-digit",
                    second: "2-digit"
                })
        );

    impactChart.data.datasets[0].data =
        recentEvents.map(event =>

            Number(
                (event.acceleration_mps2 / GRAVITY)
                    .toFixed(2)
            )
        );

    impactChart.update();
}


function renderFrequencyChart(events) {

    const groupedEvents = new Map();

    events.forEach(event => {

        const date = new Date(event.received_at);

        const day = date.toLocaleDateString("pt-BR");

        const currentCount =
            groupedEvents.get(day) || 0;

        groupedEvents.set(
            day,
            currentCount + 1
        );
    });

    frequencyChart.data.labels =
        Array.from(groupedEvents.keys());

    frequencyChart.data.datasets[0].data =
        Array.from(groupedEvents.values());

    frequencyChart.update();
}


function listenChartEvents() {

    if (unsubscribeCharts) {

        unsubscribeCharts();

        unsubscribeCharts = null;
    }

    analyticsElements.status.textContent =
        "Carregando estatísticas...";

    const eventsRef = buildHistoryQuery(
        `devices/${DEVICE_ID}/events`,
        MAX_EVENTS
    );

    unsubscribeCharts = onValue(

        eventsRef,

        (snapshot) => {

            const events = [];

            snapshot.forEach(child => {

                const event = child.val();

                if (isValidEvent(event)) {

                    events.push(event);
                }
            });

            console.log(
                "Eventos recebidos para análise:",
                events
            );

            renderStatistics(events);

            renderImpactChart(events);

            renderFrequencyChart(events);

            analyticsElements.status.textContent =
                events.length > 0
                    ? `Análise dos últimos ${events.length} impactos`
                    : "Nenhum impacto registrado";
        },

        (error) => {

            console.error(
                "Erro ao consultar estatísticas:",
                error
            );

            clearCharts();

            analyticsElements.status.textContent =
                "Erro ao carregar estatísticas";
        }
    );
}

function clearCharts() {

    analyticsElements.count.textContent = "--";

    analyticsElements.max.textContent = "--";

    analyticsElements.average.textContent = "--";

    impactChart.data.labels = [];

    impactChart.data.datasets[0].data = [];

    frequencyChart.data.labels = [];

    frequencyChart.data.datasets[0].data = [];

    impactChart.update();

    frequencyChart.update();
}

onAuthStateChanged(auth, (user) => {

    if (unsubscribeCharts) {

        unsubscribeCharts();

        unsubscribeCharts = null;
    }

    clearCharts();

    if (!user) {

        analyticsElements.status.textContent =
            "Usuário não autenticado";

        return;
    }

    listenChartEvents();
});

onPeriodChange(() => {

    if (auth.currentUser) {

        clearCharts();

        listenChartEvents();
    }
});