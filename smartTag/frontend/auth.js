
import { auth } from "./firebase.js";

import {
    signInWithEmailAndPassword,
    onAuthStateChanged
} from "https://www.gstatic.com/firebasejs/13.3.0/firebase-auth.js";

const form = document.getElementById("loginForm");
const email = document.getElementById("email");
const password = document.getElementById("password");
const loginButton = document.getElementById("loginButton");
const loginStatus = document.getElementById("loginStatus");
const togglePassword = document.getElementById("togglePassword");

// Exibir ou ocultar a senha
togglePassword.addEventListener("click", () => {
    const hidden = password.type === "password";

    password.type = hidden ? "text" : "password";

    togglePassword.textContent = hidden
        ? "Ocultar"
        : "Mostrar";

    togglePassword.setAttribute(
        "aria-label",
        hidden ? "Ocultar senha" : "Mostrar senha"
    );
});

// Converter os erros do Firebase em mensagens compreensíveis
function getErrorMessage(code) {
    switch (code) {
        case "auth/invalid-email":
            return "Informe um e-mail válido.";

        case "auth/invalid-credential":
        case "auth/user-not-found":
        case "auth/wrong-password":
            return "E-mail ou senha incorretos.";

        case "auth/too-many-requests":
            return "Muitas tentativas. Tente novamente mais tarde.";

        case "auth/network-request-failed":
            return "Verifique sua conexão com a internet.";

        case "auth/user-disabled":
            return "Não foi possível acessar esta conta.";

        default:
            return "Não foi possível realizar a autenticação.";
    }
}

// Realizar o login
form.addEventListener("submit", async (event) => {
    event.preventDefault();

    loginButton.disabled = true;
    loginButton.textContent = "Autenticando...";

    loginStatus.classList.remove("error");
    loginStatus.textContent = "Verificando credenciais...";

    try {
        await signInWithEmailAndPassword(
            auth,
            email.value.trim(),
            password.value
        );

    } catch (error) {
        loginStatus.classList.add("error");
        loginStatus.textContent = getErrorMessage(error.code);

        loginButton.disabled = false;
        loginButton.textContent = "Entrar no dashboard";
    }
});

// Verificar alterações no estado de autenticação
onAuthStateChanged(auth, (user) => {
    if (user) {
        window.location.replace("./index.html");
        return;
    }

    loginButton.disabled = false;
    loginStatus.textContent = "";
});
