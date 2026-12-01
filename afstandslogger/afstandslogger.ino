// =====================================================================
//  AFSTANDSLOGGER  (version 4: sender til MySQL på AWS)
//  NodeMCU V3 (ESP8266) + HC-SR04 afstandssensor
//
//  Hvad koden gør:
//   - Forbinder til din telefons hotspot
//   - Henter det rigtige klokkeslæt fra internettet
//   - Måler afstanden hvert 0,2 sekund og gemmer den i en CSV-fil
//     på selve NodeMCU'en
//   - Sender målingerne til modtageren på AWS-serveren, som gemmer
//     dem i MySQL-tabellen 'scans' (CSV-filen beholdes som backup)
//   - Laver en lille hjemmeside med en live graf over de sidste
//     100 målinger og knapperne Start / Stop / Download CSV / Slet
//
//  LEDNINGER (4 stk.)
//     HC-SR04   ->   NodeMCU
//     VCC       ->   VU   (5 V fra USB-stikket)
//     Trig      ->   D5
//     Echo      ->   D6
//     GND       ->   G
// =====================================================================

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266HTTPClient.h>
#include <LittleFS.h>
#include <time.h>
#include <sys/time.h>

// ---------------------------------------------------------------------
//  1) DIT HOTSPOT  (fjern kodeordet, før filen kommer på GitHub!)
// ---------------------------------------------------------------------
const char* WIFI_NAVN = "Rasmus's Galaxy S20 FE";
const char* WIFI_KODE = "rcda1559";

// ---------------------------------------------------------------------
//  2) MODTAGEREN PÅ AWS  (fjern API-nøglen, før filen kommer på GitHub!)
// ---------------------------------------------------------------------
const char* SERVER_URL = "http://13.53.199.110:8000/maalinger";
const char* API_NOEGLE = "398d1788c6a3ebe86feda14763d73b65";
const unsigned long SEND_INTERVAL_MS = 5000;     // send en pakke hvert 5. sekund
const int SEND_MAKS = 100;                       // max antal målinger i køen

// ---------------------------------------------------------------------
//  3) Indstillinger
// ---------------------------------------------------------------------
const uint8_t TRIG_PIN = D5;                     // sender lydbølgen ud
const uint8_t ECHO_PIN = D6;                     // modtager ekkoet
const unsigned long MAALE_INTERVAL_MS = 200;     // 200 ms = 5 målinger pr. sekund
const char* CSV_FIL = "/maalinger.csv";
const char* TIDSZONE = "CET-1CEST,M3.5.0,M10.5.0/3";  // Danmark, inkl. sommertid
const int GRAF_ANTAL = 100;                      // hvor mange målinger grafen viser

// ---------------------------------------------------------------------
//  Variable som programmet holder styr på undervejs
// ---------------------------------------------------------------------
ESP8266WebServer server(80);

bool optager = false;                // er vi i gang med at optage?
unsigned long sidsteMaaling = 0;     // hvornår (i ms) tog vi sidste måling?
unsigned long antalMaalinger = 0;    // hvor mange rækker ligger der i CSV-filen?
float sidsteAfstand = -1;            // seneste afstand i cm (-1 = ingen gyldig måling)
String status = "Klar. Tryk Start for at optage.";

// De sidste 100 målinger til grafen (gemmes kun i arbejdshukommelsen)
float grafMaalinger[GRAF_ANTAL];
int grafStart = 0;                   // hvor den ældste måling ligger
int grafAntal = 0;                   // hvor mange målinger der er i grafen lige nu

// Kø med målinger, der venter på at blive sendt til serveren
uint32_t koSekunder[SEND_MAKS];      // sekunder siden 1970
uint16_t koMillis[SEND_MAKS];        // millisekunder (0-999)
float koAfstand[SEND_MAKS];          // afstand i cm (-1 = ugyldig)
int koAntal = 0;
unsigned long sidsteSend = 0;
unsigned long sendtTilServer = 0;    // hvor mange målinger serveren har modtaget
String serverStatus = "Ikke sendt endnu";

WiFiClient httpKlient;


// =====================================================================
//  HJÆLPEFUNKTIONER
// =====================================================================

// Har vi fået det rigtige klokkeslæt fra internettet endnu?
bool urErKlar() {
  return time(nullptr) > 1700000000;   // et tidspunkt i 2023 – alt før det er "ikke sat"
}

// Laver en ny, tom CSV-fil med overskrifter
bool nyCsvFil() {
  File fil = LittleFS.open(CSV_FIL, "w");
  if (!fil) return false;
  fil.print("tidspunkt,afstand_cm\n");
  fil.close();
  antalMaalinger = 0;
  return true;
}

// Tæller hvor mange målinger der allerede ligger i filen (bruges ved opstart)
unsigned long taelMaalinger() {
  File fil = LittleFS.open(CSV_FIL, "r");
  if (!fil) return 0;

  unsigned long linjer = 0;
  uint8_t buffer[256];
  while (fil.available()) {
    size_t n = fil.read(buffer, sizeof(buffer));
    for (size_t i = 0; i < n; i++) {
      if (buffer[i] == '\n') linjer++;
    }
  }
  fil.close();

  return linjer > 0 ? linjer - 1 : 0;   // minus overskriftslinjen
}

// Er der stadig plads i NodeMCU'ens hukommelse?
bool derErPlads() {
  FSInfo info;
  LittleFS.info(info);
  return info.usedBytes + 20000 < info.totalBytes;   // 20 KB i reserve
}

// Måler afstanden med HC-SR04. Giver -1 tilbage, hvis målingen er ugyldig.
float maalAfstand() {
  // Send et kort lydsignal ud
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  // Mål hvor længe der går, før ekkoet kommer tilbage (max 30 ms)
  unsigned long varighed = pulseIn(ECHO_PIN, HIGH, 30000UL);
  if (varighed == 0) return -1;          // intet ekko

  // Lyd bevæger sig 0,0343 cm pr. mikrosekund – og skal både frem og tilbage
  float cm = varighed * 0.0343f / 2.0f;

  if (cm < 2.0f || cm > 400.0f) return -1;   // uden for sensorens område
  return cm;
}

// Laver et tidsstempel som fx "2026-11-30 09:47:12.500"
String tidsstempel(const struct timeval& nu) {
  time_t sekunder = nu.tv_sec;
  struct tm lokalTid;
  localtime_r(&sekunder, &lokalTid);

  char tekst[32];
  size_t n = strftime(tekst, sizeof(tekst), "%Y-%m-%d %H:%M:%S", &lokalTid);
  snprintf(tekst + n, sizeof(tekst) - n, ".%03ld", (long)(nu.tv_usec / 1000));
  return String(tekst);
}

// Lægger en måling ind i grafen. Når der er 100, skubbes den ældste ud.
void gemTilGraf(float cm) {
  int plads = (grafStart + grafAntal) % GRAF_ANTAL;
  grafMaalinger[plads] = cm;
  if (grafAntal < GRAF_ANTAL) {
    grafAntal++;
  } else {
    grafStart = (grafStart + 1) % GRAF_ANTAL;
  }
}

// Lægger en måling i køen til serveren. Er køen fuld, smides den ældste ud
// (den ligger stadig i CSV-filen).
void laegIKo(const struct timeval& nu, float cm) {
  if (koAntal == SEND_MAKS) {
    for (int i = 1; i < SEND_MAKS; i++) {
      koSekunder[i - 1] = koSekunder[i];
      koMillis[i - 1]   = koMillis[i];
      koAfstand[i - 1]  = koAfstand[i];
    }
    koAntal--;
  }
  koSekunder[koAntal] = (uint32_t)nu.tv_sec;
  koMillis[koAntal]   = (uint16_t)(nu.tv_usec / 1000);
  koAfstand[koAntal]  = cm;
  koAntal++;
}

// Sender alle målinger i køen til modtageren på AWS som én pakke (JSON)
void sendTilServer() {
  if (koAntal == 0) return;
  if (WiFi.status() != WL_CONNECTED) {
    serverStatus = "Ingen wifi – prøver igen";
    return;
  }

  // Byg pakken: {"location":"...","measured_at":[...],"distance_cm":[...]}
  String json;
  json.reserve(80 + koAntal * 24);
  json += "{\"location\":\"";
  json += String(ESP.getChipId());
  json += "\",\"measured_at\":[";
  for (int i = 0; i < koAntal; i++) {
    if (i > 0) json += ",";
    char ms[4];
    snprintf(ms, sizeof(ms), "%03u", (unsigned)koMillis[i]);
    json += String(koSekunder[i]);     // sekunder ...
    json += ms;                        // ... + 3 cifre = millisekunder siden 1970
  }
  json += "],\"distance_cm\":[";
  for (int i = 0; i < koAntal; i++) {
    if (i > 0) json += ",";
    if (koAfstand[i] > 0) json += String(koAfstand[i], 1);
    else json += "null";
  }
  json += "]}";

  HTTPClient http;
  http.begin(httpKlient, SERVER_URL);
  http.setTimeout(3000);               // vent max 3 sekunder på svar
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-API-Key", API_NOEGLE);
  int kode = http.POST(json);

  if (kode == 200) {
    sendtTilServer += koAntal;
    serverStatus = "OK – sidste pakke: " + String(koAntal) + " målinger";
    koAntal = 0;                       // køen er tømt
  } else if (kode == 401) {
    serverStatus = "Afvist: forkert API-nøgle";
  } else if (kode < 0) {
    serverStatus = "Kunne ikke nå serveren (" + http.errorToString(kode) + ")";
  } else {
    serverStatus = "Fejl fra serveren: kode " + String(kode);
  }
  http.end();
  Serial.println("Server: " + serverStatus);
}

// Tager én måling og skriver den som en ny række i CSV-filen
void gemMaaling() {
  if (!derErPlads()) {
    optager = false;
    status = "Stoppet: hukommelsen er fuld. Download CSV-filen.";
    return;
  }

  struct timeval nu;
  gettimeofday(&nu, nullptr);

  String tid = tidsstempel(nu);
  float cm = maalAfstand();
  sidsteAfstand = cm;
  gemTilGraf(cm);
  laegIKo(nu, cm);

  // Ugyldig måling = tomt felt, som R læser som NA
  String linje = tid + ",";
  if (cm > 0) linje += String(cm, 1);
  linje += "\n";

  File fil = LittleFS.open(CSV_FIL, "a");   // "a" = tilføj i bunden af filen
  if (!fil) {
    optager = false;
    status = "Stoppet: kunne ikke åbne CSV-filen.";
    return;
  }
  fil.print(linje);
  fil.close();

  antalMaalinger++;
  Serial.print(linje);   // vises også i Serial Monitor
}

// Sender brugeren tilbage til forsiden efter et tryk på en knap
void tilbageTilForsiden() {
  server.sendHeader("Location", "/");
  server.send(303, "text/plain", "");
}


// =====================================================================
//  HJEMMESIDEN
//  Siden hentes én gang. Derefter spørger den selv efter nye tal
//  (adressen /data) hvert sekund og tegner grafen i browseren.
// =====================================================================

const char FORSIDE[] PROGMEM = R"rawliteral(
<!doctype html><html><head><meta charset='utf-8'>
<meta name='viewport' content='width=device-width,initial-scale=1'>
<title>Afstandslogger</title>
<style>
body{font-family:Arial;max-width:700px;margin:30px auto;padding:10px}
button{width:100%;padding:14px;margin:6px 0;font-size:16px}
.stor{font-size:42px;font-weight:bold;margin:4px 0 16px}
canvas{width:100%;height:300px;border:1px solid #ddd}
.lille{color:#666;font-size:13px;margin-top:4px}
</style></head><body>
<h1>Afstandslogger</h1>
<p>Afstand lige nu:</p>
<p class='stor' id='afstand'>...</p>

<canvas id='graf'></canvas>
<p class='lille'>De seneste 100 målinger (ca. 20 sekunder). Grafen bevæger sig kun under optagelse.</p>

<p><b>Status:</b> <span id='status'></span></p>
<p><b>Optager:</b> <span id='optager'></span></p>
<p><b>Ur:</b> <span id='ur'></span></p>
<p><b>Målinger i filen:</b> <span id='antal'></span></p>
<p><b>Sendt til databasen:</b> <span id='sendt'></span> (venter: <span id='ko'></span>)</p>
<p><b>Server:</b> <span id='server'></span></p>
<p><b>Fri hukommelse:</b> <span id='heap'></span> bytes</p>

<form method='POST' action='/start'><button>Start optagelse</button></form>
<form method='POST' action='/stop'><button>Stop optagelse</button></form>
<a href='/download'><button>Download CSV</button></a>
<form method='POST' action='/slet' onsubmit="return confirm('Vil du slette alle målinger?')">
<button>Slet målinger</button></form>

<script>
const laerred = document.getElementById('graf');

function tegnGraf(maal) {
  const b = laerred.clientWidth, h = laerred.clientHeight;
  laerred.width = b; laerred.height = h;
  const g = laerred.getContext('2d');

  const venstre = 50, hoejre = 10, top = 10, bund = 10;
  const grafB = b - venstre - hoejre, grafH = h - top - bund;

  // Y-aksen: fra 0 op til nærmeste 50 cm over den største måling
  const gyldige = maal.filter(v => v !== null);
  const maks = Math.ceil(Math.max(50, ...gyldige) / 50) * 50;

  const y = v => top + grafH - (v / maks) * grafH;
  const x = i => venstre + (i / 99) * grafB;

  // Vandrette hjælpelinjer med cm-tal
  g.font = '11px Arial'; g.fillStyle = '#666'; g.strokeStyle = '#eee'; g.lineWidth = 1;
  for (let t = 0; t <= maks; t += 50) {
    g.beginPath(); g.moveTo(venstre, y(t)); g.lineTo(b - hoejre, y(t)); g.stroke();
    g.fillText(t + ' cm', 4, y(t) + 4);
  }

  // Selve målingerne. Ugyldige målinger (null) giver et hul i linjen.
  g.strokeStyle = '#0b84d6'; g.lineWidth = 2; g.beginPath();
  let nyStreg = true;
  maal.forEach((v, i) => {
    if (v === null) { nyStreg = true; return; }
    if (nyStreg) { g.moveTo(x(i), y(v)); nyStreg = false; }
    else { g.lineTo(x(i), y(v)); }
  });
  g.stroke();
}

async function opdater() {
  try {
    const svar = await fetch('/data', { cache: 'no-store' });
    const d = await svar.json();
    document.getElementById('afstand').textContent =
      d.afstand === null ? 'ingen måling' : d.afstand.toFixed(1) + ' cm';
    document.getElementById('status').textContent = d.status;
    document.getElementById('optager').textContent = d.optager ? 'Ja' : 'Nej';
    document.getElementById('ur').textContent = d.ur ? 'Synkroniseret' : 'Venter på internettid';
    document.getElementById('antal').textContent = d.antal;
    document.getElementById('sendt').textContent = d.sendt;
    document.getElementById('ko').textContent = d.ko;
    document.getElementById('server').textContent = d.server;
    document.getElementById('heap').textContent = d.heap;
    tegnGraf(d.maal);
  } catch (e) {
    document.getElementById('status').textContent = 'Mistet forbindelsen til NodeMCU ...';
  }
  setTimeout(opdater, 1000);   // spørg igen om 1 sekund
}
opdater();
</script>
</body></html>
)rawliteral";

void visForside() {
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html", FORSIDE);
}

// Sender de nyeste tal som JSON, som siden bruger til at opdatere sig selv
void sendData() {
  // Når vi ikke optager, tager vi en frisk måling, så du kan se afstanden live
  if (!optager) sidsteAfstand = maalAfstand();

  String json;
  json.reserve(1000);

  json += "{\"afstand\":";
  if (sidsteAfstand > 0) json += String(sidsteAfstand, 1);
  else json += "null";

  json += ",\"optager\":";
  json += optager ? "true" : "false";
  json += ",\"ur\":";
  json += urErKlar() ? "true" : "false";
  json += ",\"status\":\"";
  json += status;
  json += "\",\"antal\":";
  json += String(antalMaalinger);
  json += ",\"sendt\":";
  json += String(sendtTilServer);
  json += ",\"ko\":";
  json += String(koAntal);
  json += ",\"server\":\"";
  json += serverStatus;
  json += "\"";
  json += ",\"heap\":";
  json += String(ESP.getFreeHeap());

  json += ",\"maal\":[";
  for (int i = 0; i < grafAntal; i++) {
    if (i > 0) json += ",";
    float v = grafMaalinger[(grafStart + i) % GRAF_ANTAL];
    if (v > 0) json += String(v, 1);
    else json += "null";
  }
  json += "]}";

  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", json);
}


// =====================================================================
//  SETUP – kører én gang, når NodeMCU'en tænder
// =====================================================================

void setup() {
  Serial.begin(115200);
  Serial.println();
  Serial.println("Afstandslogger starter...");

  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  digitalWrite(TRIG_PIN, LOW);

  // Start hukommelsen (filsystemet). Første gang skal den formateres.
  if (!LittleFS.begin()) {
    Serial.println("Formaterer hukommelsen (kun første gang)...");
    LittleFS.format();
    LittleFS.begin();
  }

  // Lav CSV-filen, hvis den ikke findes – ellers tæl hvad der allerede er i den
  if (!LittleFS.exists(CSV_FIL)) {
    nyCsvFil();
  } else {
    antalMaalinger = taelMaalinger();
  }

  // Forbind til hotspot
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_NAVN, WIFI_KODE);
  WiFi.setAutoReconnect(true);

  Serial.print("Forbinder til hotspot");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  Serial.println("Forbundet!");
  Serial.print("Åbn denne adresse i din browser: http://");
  Serial.println(WiFi.localIP());

  // Hent klokkeslæt fra internettet
  configTime(TIDSZONE, "pool.ntp.org", "time.nist.gov");

  // Hvad skal ske, når man besøger de forskellige adresser
  server.on("/", HTTP_GET, visForside);
  server.on("/data", HTTP_GET, sendData);

  server.on("/start", HTTP_POST, []() {
    if (!urErKlar()) {
      status = "Uret er ikke klar endnu. Tjek at hotspot har internet, og prøv igen.";
    } else {
      optager = true;
      sidsteMaaling = millis();
      status = "Optager – én måling hvert 0,2 sekund.";
    }
    tilbageTilForsiden();
  });

  server.on("/stop", HTTP_POST, []() {
    optager = false;
    status = "Optagelse stoppet.";
    tilbageTilForsiden();
  });

  server.on("/download", HTTP_GET, []() {
    File fil = LittleFS.open(CSV_FIL, "r");
    if (!fil) {
      server.send(500, "text/plain", "Kunne ikke åbne CSV-filen.");
      return;
    }
    server.sendHeader("Content-Disposition", "attachment; filename=\"maalinger.csv\"");
    server.streamFile(fil, "text/csv");
    fil.close();
  });

  server.on("/slet", HTTP_POST, []() {
    optager = false;
    grafAntal = 0;      // tøm også grafen
    grafStart = 0;
    status = nyCsvFil() ? "Alle målinger er slettet." : "Fejl: kunne ikke slette.";
    tilbageTilForsiden();
  });

  server.begin();
}


// =====================================================================
//  LOOP – kører igen og igen, så længe NodeMCU'en er tændt
// =====================================================================

void loop() {
  server.handleClient();   // svar på knaptryk og spørgsmål fra hjemmesiden

  unsigned long nu = millis();
  if (optager && nu - sidsteMaaling >= MAALE_INTERVAL_MS) {
    sidsteMaaling = nu;
    gemMaaling();
  }

  // Send køen til serveren hvert 5. sekund (også efter Stop, så intet bliver hængende)
  if (koAntal > 0 && nu - sidsteSend >= SEND_INTERVAL_MS) {
    sidsteSend = nu;
    sendTilServer();
  }
}