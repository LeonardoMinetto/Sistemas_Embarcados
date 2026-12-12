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
  limitToLast,
} from "https://www.gstatic.com/firebasejs/13.3.0/firebase-database.js";
import {
    onAuthStateChanged,
    signOut
} from "https://www.gstatic.com/firebasejs/13.3.0/firebase-auth.js";

const DEVICE_ID = "ST-042";
const MAX_EVENTS = 20;
const GRAVITY = 9.80665;

const elements = Object.fromEntries([
  "batteryValue", "batteryBar", "batteryProgress", "signalValue", "signalQuality",
  "temperatureValue", "temperatureQuality", "messageValue", "lastUpdate",
  "refreshButton", "refreshLabel", "impactValue", "impactQuality",
  "accelerationValue", "orientationValue", "orientationQuality",
  "angularVelocityValue", "occurrenceCount", "occurrenceList", "dashboardStatus",
  "logoutButton",
].map((id) => [id, document.getElementById(id)]));

const missingElements = Object.entries(elements)
  .filter(([, element]) => !element)
  .map(([name]) => name);

if (missingElements.length > 0) {
  console.error("Não foi possível iniciar a telemetria. Elementos ausentes:", missingElements);
} else {
  const number = new Intl.NumberFormat("pt-BR", {
    minimumFractionDigits: 1,
    maximumFractionDigits: 1,
  });
  const occurrenceDate = new Intl.DateTimeFormat("pt-BR", {
    day: "2-digit", month: "short", hour: "2-digit", minute: "2-digit",
  });
  const time = new Intl.DateTimeFormat("pt-BR", {
    hour: "2-digit", minute: "2-digit", second: "2-digit",
  });
  let occurrences = [];
  let unsubscribe = null;
  let subscriptionVersion = 0;

  function convertEvent(id, data) {
    const impactG = data.acceleration_mps2 / GRAVITY;

    return {
      id: id,
      type: "impact",
      title: "Impacto detectado",
      description: "Evento de impacto registrado pela tag.",
      source: "Acelerômetro",
      evidence: `${number.format(data.acceleration_mps2)} m/s²`,
      value: `${number.format(impactG)} g`,
      limit: Number.isFinite(data.threshold_mps2)
        ? `${number.format(data.threshold_mps2)} m/s²`
        : "Limite não informado",
      occurredAt: new Date(data.received_at),
      status: Number.isFinite(data.threshold_mps2)
        ? (data.acceleration_mps2 > data.threshold_mps2 ? "Fora do limite" : "Dentro do limite")
        : "Limite não informado",
    };
  }

  function setLoading(loading) {
    elements.refreshButton.disabled = loading || !auth.currentUser;
    elements.refreshButton.classList.toggle("is-updating", loading);
    elements.refreshLabel.textContent = loading ? "Sincronizando…" : "Sincronizar dados";
  }

  function resetDashboard(message) {
    occurrences = [];
    for (const id of [
      "batteryValue", "signalValue", "temperatureValue", "messageValue",
      "impactValue", "accelerationValue", "orientationValue", "angularVelocityValue",
    ]) {
      elements[id].textContent = "--";
    }
    for (const id of [
      "signalQuality", "temperatureQuality", "impactQuality", "orientationQuality",
    ]) {
      elements[id].textContent = "Sem dados";
      elements[id].classList.remove("warning");
    }
    elements.batteryBar.style.width = "0%";
    elements.batteryProgress.removeAttribute("aria-valuenow");
    elements.batteryProgress.classList.remove("warning");
    elements.lastUpdate.textContent = "--";
    elements.lastUpdate.removeAttribute("datetime");
    elements.occurrenceCount.textContent = "0 ocorrências";
    const empty = document.createElement("li");
    empty.className = "occurrence-empty";
    empty.textContent = message;
    elements.occurrenceList.replaceChildren(empty);
  }

  function eventDate(event) {
    if (!Number.isFinite(event.received_at)) return null;
    const date = new Date(event.received_at);
    return Number.isNaN(date.getTime()) ? null : date;
  }

  function appendText(parent, tag, text, className) {
    const node = document.createElement(tag);
    node.textContent = text;
    if (className) node.className = className;
    parent.append(node);
    return node;
  }

  function renderTelemetry(latestEvent) {
    // Informações ainda não disponibilizadas pelo firmware.
    elements.batteryValue.textContent = "--";
    elements.batteryBar.style.width = "0%";
    elements.batteryProgress.removeAttribute("aria-valuenow");
    elements.signalValue.textContent = "--";
    elements.signalQuality.textContent = "Sem dados";
    elements.orientationValue.textContent = "--";
    elements.orientationQuality.textContent = "Sem dados";
    elements.angularVelocityValue.textContent = "--";
    elements.accelerationValue.textContent = "--";
    elements.messageValue.textContent = String(occurrences.length);

    elements.temperatureValue.textContent = "--";
    elements.temperatureQuality.textContent = "Sem dados";
    elements.impactValue.textContent = "--";
    elements.impactQuality.textContent = "Sem dados";
    elements.impactQuality.classList.remove("warning");
    elements.lastUpdate.textContent = "--";
    elements.lastUpdate.removeAttribute("datetime");
    if (!latestEvent) return;

    if (Number.isFinite(latestEvent.temperature_c)) {
      elements.temperatureValue.textContent = number.format(latestEvent.temperature_c);
      elements.temperatureQuality.textContent = "Último evento";
    }
    if (Number.isFinite(latestEvent.acceleration_mps2)) {
      elements.impactValue.textContent = number.format(latestEvent.acceleration_mps2 / GRAVITY);
      elements.impactQuality.textContent = "Impacto registrado";
      elements.impactQuality.classList.add("warning");
    }

    const updatedAt = eventDate(latestEvent);
    if (updatedAt) {
      elements.lastUpdate.textContent = time.format(updatedAt);
      elements.lastUpdate.dateTime = updatedAt.toISOString();
    }
  }

  function renderOccurrences() {
    elements.occurrenceCount.textContent =
      `${occurrences.length} ${occurrences.length === 1 ? "ocorrência" : "ocorrências"}`;
    elements.occurrenceList.replaceChildren();
    if (!occurrences.length) {
      appendText(elements.occurrenceList, "li", "Nenhum evento encontrado.", "occurrence-empty");
      return;
    }

    for (const occurrence of occurrences) {
      const item = document.createElement("li");
      item.className = "occurrence-item";
      item.dataset.type = occurrence.type;
      item.dataset.id = occurrence.id;
      const marker = appendText(item, "span", "", "occurrence-marker");
      marker.setAttribute("aria-hidden", "true");
      const content = appendText(item, "div", "", "occurrence-content");
      const titleRow = appendText(content, "div", "", "occurrence-title");
      appendText(titleRow, "h3", occurrence.title);
      appendText(titleRow, "span", occurrence.status);
      appendText(content, "p", occurrence.description);
      appendText(content, "span", `${occurrence.source} · ${occurrence.evidence}`, "occurrence-source");
      const reading = appendText(item, "div", "", "occurrence-reading");
      appendText(reading, "strong", occurrence.value);
      appendText(reading, "span", occurrence.limit);
      const date = Number.isFinite(occurrence.occurredAt.getTime()) ? occurrence.occurredAt : null;
      const timestamp = appendText(item, "time",
        date ? occurrenceDate.format(date) : "Data não disponível");
      if (date) timestamp.dateTime = date.toISOString();
      elements.occurrenceList.append(item);
    }
  }

  function stopListening() {
    subscriptionVersion += 1;
    if (unsubscribe) unsubscribe();
    unsubscribe = null;
  }

  function listenEvents() {
    stopListening();
    resetDashboard("Carregando eventos…");
    elements.dashboardStatus.textContent = "Sincronizando dados...";
    setLoading(true);
    const version = subscriptionVersion;
    const eventsRef = buildHistoryQuery(
        `devices/${DEVICE_ID}/events`,
        MAX_EVENTS,
        MAX_EVENTS
    );
    unsubscribe = onValue(eventsRef, (snapshot) => {
      if (version !== subscriptionVersion) return;
      const events = [];
      snapshot.forEach((child) => {
        const data = child.val();
        if (
          !data ||
          data.impact !== true ||
          !Number.isFinite(data.acceleration_mps2) ||
          !Number.isFinite(data.received_at) ||
          !Number.isFinite(new Date(data.received_at).getTime())
        ) {
          return;
        }
        events.push({ id: child.key, data });
      });
      // Firebase entrega os registros na ordem crescente da consulta.
      events.reverse();
      occurrences = events.map((event) => convertEvent(event.id, event.data));
      const latestEvent = events.length > 0 ? events[0].data : null;
      renderOccurrences();
      renderTelemetry(latestEvent);
      elements.dashboardStatus.textContent = "Dados carregados";
      setLoading(false);
    }, (error) => {
      if (version !== subscriptionVersion) return;
      occurrences = [];
      renderOccurrences();
      renderTelemetry(null);
      elements.dashboardStatus.textContent = "Erro ao consultar dados";
      setLoading(false);
      console.error("Erro ao consultar eventos:", error);
    });
  }

  renderOccurrences();
  renderTelemetry(null);
  setLoading(true);
  elements.logoutButton.addEventListener("click", async () => {
    elements.logoutButton.disabled = true;

    try {
      await signOut(auth);
    } catch (error) {
      elements.dashboardStatus.textContent = "Erro ao sair";
      elements.logoutButton.disabled = false;

      console.error("Erro ao encerrar sessão:", error);
    }
  });
  onAuthStateChanged(auth, (user) => {
    stopListening();
    if (!user) {
      occurrences = [];
      renderOccurrences();
      renderTelemetry(null);
      elements.dashboardStatus.textContent = "Usuário não autenticado";
      setLoading(false);
      window.location.replace("./testFirebase.html");
      return;
    }
    console.log("Usuário autenticado:", user.email);
    listenEvents();
  }, (error) => {
    stopListening();
    resetDashboard("Não foi possível verificar a autenticação.");
    elements.dashboardStatus.textContent = "Erro de autenticação";
    setLoading(false);
    console.error("Erro de autenticação:", error);
  });
  elements.refreshButton.addEventListener("click", () => {
    if (auth.currentUser) {
      listenEvents();
    }
  });
  onPeriodChange(() => {
    if (auth.currentUser) {
      occurrences = [];
      renderOccurrences();
      renderTelemetry(null);
      listenEvents();
    }
  });
}
