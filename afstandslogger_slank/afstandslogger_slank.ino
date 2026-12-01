// =====================================================================
//  AFSTANDSLOGGER  (slank version)
//  NodeMCU V3 (ESP8266) + HC-SR04 afstandssensor
//
//  Hvad koden gør:
//   - Forbinder til telefonens hotspot og henter klokkeslæt fra internettet
//   - Måler afstanden hvert 0,2 sekund
//   - Samler målingerne og sender dem som én pakke hvert 5. sekund
//     til modtageren på AWS, som gemmer dem i MySQL-tabellen 'scans'
//   - Starter af sig selv, så snart den får strøm
//
//  LEDNINGER (4 stk.)
//     HC-SR04   ->   NodeMCU
//     VCC       ->   VU   (5 V fra USB-stikket)
//     Trig      ->   D5
//     Echo      ->   D6
//     GND       ->   G
// =====================================================================

#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <time.h>
#include <sys/time.h>

// ---------------------------------------------------------------------
//  Indstillinger  (fjern hotspot-kodeordet, før filen kommer på GitHub!)
// ---------------------------------------------------------------------
const char* WIFI_NAVN  = "Rasmus's Galaxy S20 FE";
const char* WIFI_KODE  = "rcda1559";
const char* SERVER_URL = "http://13.53.199.110:8000/maalinger";

const uint8_t TRIG_PIN = D5;
const uint8_t ECHO_PIN = D6;

const unsigned long MAALE_INTERVAL_MS = 200;    // 5 målinger pr. sekund
const unsigned long SEND_INTERVAL_MS  = 5000;   // én pakke hvert 5. sekund
const int KO_MAKS = 50;                         // plads til 10 sekunders målinger

// ---------------------------------------------------------------------
//  Køen: målinger, der venter på at blive sendt
// ---------------------------------------------------------------------
uint32_t koSekunder[KO_MAKS];   // sekunder siden 1970
uint16_t koMillis[KO_MAKS];     // millisekunder (0-999)
float    koAfstand[KO_MAKS];    // afstand i cm (-1 = ugyldig)
int      koAntal = 0;

unsigned long sidsteMaaling = 0;
unsigned long sidsteSend = 0;


// =====================================================================
//  Mål afstanden. Giver -1, hvis der ikke kom et brugbart ekko.
// =====================================================================
float maalAfstand() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  unsigned long varighed = pulseIn(ECHO_PIN, HIGH, 30000UL);   // max 30 ms
  if (varighed == 0) return -1;

  float cm = varighed * 0.0343f / 2.0f;
  if (cm < 2.0f || cm > 400.0f) return -1;
  return cm;
}


// =====================================================================
//  Tag én måling og læg den i køen
// =====================================================================
void gemMaaling() {
  if (koAntal >= KO_MAKS) return;   // køen er fuld (serveren svarer ikke): spring over

  struct timeval nu;
  gettimeofday(&nu, nullptr);

  koSekunder[koAntal] = (uint32_t)nu.tv_sec;
  koMillis[koAntal]   = (uint16_t)(nu.tv_usec / 1000);
  koAfstand[koAntal]  = maalAfstand();
  koAntal++;
}


// =====================================================================
//  Send hele køen til modtageren som én JSON-pakke
//  {"location":"...","measured_at":[...],"distance_cm":[...]}
// =====================================================================
void sendTilServer() {
  if (koAntal == 0) return;

  String json = 
  "{\"location\":\"" + String(ESP.getChipId()) + 

  "\",\"hej\":\"" + "12345" + 

  "\",\"measured_at\":[";
  for (int i = 0; i < koAntal; i++) {
    if (i > 0) json += ",";
    char ms[4];
    snprintf(ms, sizeof(ms), "%03u", (unsigned)koMillis[i]);
    json += String(koSekunder[i]);   // sekunder ...
    json += ms;                      // ... + 3 cifre = millisekunder siden 1970
  }

  json += "],\"distance_cm\":[";
  for (int i = 0; i < koAntal; i++) {
    if (i > 0) json += ",";
    json += String(koAfstand[i], 1);
  }
  json += "]}";

  WiFiClient klient;
  HTTPClient http;
  http.begin(klient, SERVER_URL);
  http.setTimeout(3000);
  http.addHeader("Content-Type", "application/json");
  Serial.println("JSON pakke der er sendt");
  Serial.println(json);
  int kode = http.POST(json);
  http.end();

  Serial.printf("Sendte %d målinger, svar: %d\n", koAntal, kode);

  // Tøm køen, hvis serveren tog imod pakken. Ellers prøver vi igen næste gang.
  if (kode == 200) koAntal = 0;
}


// =====================================================================
//  SETUP – kører én gang, når NodeMCU'en tænder
// =====================================================================
void setup() {
  Serial.begin(115200);
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);

  // Forbind til hotspot
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_NAVN, WIFI_KODE);
  Serial.print("\nForbinder til hotspot");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nForbundet!");

  // Hent klokkeslæt fra internettet, og vent til det er på plads
  configTime(0, 0, "pool.ntp.org", "time.nist.gov");
  Serial.print("Henter klokkeslæt");
  while (time(nullptr) < 1700000000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nUret er klar. Måler nu.");
}


// =====================================================================
//  LOOP – kører igen og igen
// =====================================================================
void loop() {
  unsigned long nu = millis();

  if (nu - sidsteMaaling >= MAALE_INTERVAL_MS) {
    sidsteMaaling = nu;
    gemMaaling();
  }

  if (nu - sidsteSend >= SEND_INTERVAL_MS) {
    sidsteSend = nu;
    sendTilServer();
  }
}
