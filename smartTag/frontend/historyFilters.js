import { db } from "./firebase.js";

import {
    ref,
    query,
    orderByChild,
    startAt,
    endBefore,
    limitToLast
} from "https://www.gstatic.com/firebasejs/13.3.0/firebase-database.js";

let selectedPeriod = null;

const filterElements = {
    form: document.querySelector("#historyFilterForm"),
    startDate: document.querySelector("#startDate"),
    endDate: document.querySelector("#endDate"),
    clearButton: document.querySelector("#clearFilter"),
    status: document.querySelector("#filterStatus")
};

function createPeriod(start, end) {

    const startTime = new Date(
        `${start}T00:00:00`
    );

    const endTime = new Date(
        `${end}T00:00:00`
    );

    endTime.setDate(endTime.getDate() + 1);

    return {
        start: startTime.getTime(),
        end: endTime.getTime()
    };
}


export function buildHistoryQuery(
    path,
    recentLimit = 100,
    periodLimit = 1000
) {

    const constraints = [
        orderByChild("received_at")
    ];

    if (selectedPeriod) {

        constraints.push(
            startAt(selectedPeriod.start),
            endBefore(selectedPeriod.end),
            limitToLast(periodLimit)
        );

    } else {

        constraints.push(
            limitToLast(recentLimit)
        );
    }

    return query(
        ref(db, path),
        ...constraints
    );
}

function notifyPeriodChange() {

    window.dispatchEvent(
        new Event("historyPeriodChanged")
    );
}

export function onPeriodChange(callback) {

    window.addEventListener(
        "historyPeriodChanged",
        callback
    );
}


filterElements.form.addEventListener(
    "submit",
    (event) => {

        event.preventDefault();

        const start = filterElements.startDate.value;

        const end = filterElements.endDate.value;

        if (!start || !end) {

            filterElements.status.textContent =
                "Selecione as duas datas.";

            return;
        }

        if (start > end) {

            filterElements.status.textContent =
                "A data inicial deve ser anterior ou igual à final.";

            return;
        }

        selectedPeriod = createPeriod(start, end);

        const startLabel = new Date(
            selectedPeriod.start
        ).toLocaleDateString("pt-BR");

        const endLabel = new Date(
            `${end}T00:00:00`
        ).toLocaleDateString("pt-BR");

        filterElements.status.textContent =
            `Período: ${startLabel} a ${endLabel}. ` +
            "Exibindo até 1.000 registros por consulta.";

        notifyPeriodChange();
    }
);

filterElements.clearButton.addEventListener(
    "click",
    () => {

        selectedPeriod = null;

        filterElements.form.reset();

        filterElements.status.textContent =
            "Exibindo registros recentes.";

        notifyPeriodChange();
    }
);