import { initializeApp } from
    "https://www.gstatic.com/firebasejs/13.3.0/firebase-app.js";

import { getDatabase } from
    "https://www.gstatic.com/firebasejs/13.3.0/firebase-database.js";

import { getAuth } from
    "https://www.gstatic.com/firebasejs/13.3.0/firebase-auth.js";

const firebaseConfig = {
  apiKey: "AIzaSyB6emN29TxCTt5Eb--rg4GoskVub8dh9lQ",
  authDomain: "smarttag-bc6ca.firebaseapp.com",
  databaseURL: "https://smarttag-bc6ca-default-rtdb.firebaseio.com",
  projectId: "smarttag-bc6ca",
  storageBucket: "smarttag-bc6ca.firebasestorage.app",
  messagingSenderId: "208935028259",
  appId: "1:208935028259:web:325ec45b19406a092b5396"
};

const app = initializeApp(firebaseConfig);

const db = getDatabase(app);
const auth = getAuth(app);

export { db, auth };