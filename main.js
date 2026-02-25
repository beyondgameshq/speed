// -----------------------------------------------------------------------------
// Multiball – Door + Start Game + Send Score to Server (on "s=" lines)
// -----------------------------------------------------------------------------
//
// Arduino expected serial commands:
//   OPENDOOR  -> open door (auto close handled in Arduino)
//   START     -> start game
//
// Arduino score output example:
//   s=1391
//
// Server endpoint (POST JSON):
//   {"wall_id": "16", "total_score": 1391}
//
// Local API:
//   POST /door/open
//   POST /game/start
//   GET  /health
// -----------------------------------------------------------------------------

// ----------------------
// CONFIGURATION
// ----------------------
const SERIAL_BAUD_RATE = 115200;
const SERIAL_RETRY_INTERVAL = 5000;

const PC_LISTEN_PORT = 8081;

// Your backend endpoint (as provided)
const SCORE_URL =
  "http://192.168.110.37:1337/442/football/mobile/api/v1/updatescoreresult.php";

const WALL_ID = "16"; // <-- change if needed

// Optional: lock to specific serial port (recommended if you know it)
// Example: "/dev/ttyUSB0"
const FIXED_SERIAL_PORT = "";

// Avoid spamming duplicates if Arduino repeats same s= value rapidly
const DEDUPE_SAME_SCORE_WITHIN_MS = 400;

// ----------------------
// IMPORTS & GLOBALS
// ----------------------
const { SerialPort } = require("serialport");
const { ReadlineParser } = require("@serialport/parser-readline");
const axios = require("axios");
const express = require("express");

const app = express();
app.use(express.json());

let port = null;
let parser = null;

let lastScoreSent = null;
let lastScoreSentAt = 0;

// ----------------------
// LOGGING
// ----------------------
function log(...args) {
  console.log("[MB]", ...args);
}
function logSerial(...args) {
  console.log("[Serial]", ...args);
}

// ----------------------
// SERIAL: CONNECT
// ----------------------
async function connectSerial() {
  try {
    const ports = await SerialPort.list();

    if (!ports || ports.length === 0) {
      logSerial("No serial ports found. Retrying in 5s...");
      setTimeout(connectSerial, SERIAL_RETRY_INTERVAL);
      return;
    }

    let chosenPort = FIXED_SERIAL_PORT;

    if (!chosenPort) {
      const arduinoPort = ports.find(
        (p) =>
          p.manufacturer?.toLowerCase().includes("arduino") ||
          (p.path && p.path.toLowerCase().includes("usb")) ||
          (p.path && p.path.toLowerCase().includes("acm")) ||
          (p.path && p.path.toLowerCase().includes("ttyusb")),
      );

      chosenPort = arduinoPort ? arduinoPort.path : ports[0].path;
    }

    if (!chosenPort) {
      logSerial("No usable port detected. Retrying in 5s...");
      setTimeout(connectSerial, SERIAL_RETRY_INTERVAL);
      return;
    }

    logSerial(`Using serial port: ${chosenPort}`);

    port = new SerialPort({ path: chosenPort, baudRate: SERIAL_BAUD_RATE });
    parser = port.pipe(new ReadlineParser({ delimiter: "\n" }));

    port.on("open", () => logSerial("Serial port opened successfully."));
    port.on("error", (err) => logSerial("Serial port error:", err.message));
    port.on("close", () => {
      logSerial("Serial port closed. Retrying in 5s...");
      setTimeout(connectSerial, SERIAL_RETRY_INTERVAL);
    });

    parser.on("data", handleSerialLine);
  } catch (err) {
    logSerial("Serial connection error:", err.message);
    setTimeout(connectSerial, SERIAL_RETRY_INTERVAL);
  }
}

// ----------------------
// SERIAL: SEND COMMAND
// ----------------------
function sendToArduino(msg) {
  if (port && port.isOpen) {
    port.write(msg + "\n");
    logSerial("←", msg);
    return true;
  }
  logSerial("Cannot send; port not open:", msg);
  return false;
}

// ----------------------
// SCORE PARSER: ONLY "s="
// ----------------------
function parseScoreFromLine(line) {
  // Accept: "ms=1391" or "ms = 1391"
  const m = String(line)
    .trim()
    .match(/^ms\s*=\s*(\d+)\s*$/i);
  if (!m) return null;
  return Number(m[1]);
}

async function sendScoreToServer(totalScore) {
  // Dedupe identical scores within a short window
  const now = Date.now();
  if (
    lastScoreSent !== null &&
    totalScore === lastScoreSent &&
    now - lastScoreSentAt < DEDUPE_SAME_SCORE_WITHIN_MS
  ) {
    return;
  }
  lastScoreSent = totalScore;
  lastScoreSentAt = now;

  const payload = {
    wall_id: WALL_ID,
    total_score: totalScore,
  };

  try {
    const resp = await axios.post(SCORE_URL, payload, {
      headers: { "Content-Type": "application/json" },
      timeout: 5000,
    });
    log("[Server] Sent:", payload, "| status:", resp.status);
  } catch (err) {
    log("[Server] Failed:", err.message, "| payload:", payload);
  }
}

function handleSerialLine(rawLine) {
  const line = String(rawLine).trim();
  if (!line) return;

  logSerial("→", line);

  const score = parseScoreFromLine(line);
  if (score !== null) {
    // Send immediately after s=
    sendScoreToServer(score);
  }
}

// ----------------------
// LOCAL API
// ----------------------
function requireSerialReady(res) {
  if (!port || !port.isOpen) {
    res.status(500).json({ error: "serial_not_ready" });
    return false;
  }
  return true;
}

app.get("/health", (req, res) => {
  res.json({
    ok: true,
    serialOpen: !!(port && port.isOpen),
    wall_id: WALL_ID,
    score_url: SCORE_URL,
  });
});

// Open door
app.post("/zeroconf/switch", (req, res) => {
  if (!requireSerialReady(res)) return;
  sendToArduino("OPENDOOR");
  res.json({ status: "door_open_command_sent" });
});

// Start game
app.get("/start", (req, res) => {
  if (!requireSerialReady(res)) return;
  sendToArduino("START");
  res.json({ status: "game_start_command_sent" });
});

// ----------------------
// START
// ----------------------
app.listen(PC_LISTEN_PORT, () => {
  log(`Local controller running at http://localhost:${PC_LISTEN_PORT}`);
});

connectSerial();
