/*
 * PROJET: Contrôle Voiture - ESP8266 + MQTT
 * Carte: ESP12F Relay-X4 (4 relais intégrés)
 */

#include <ESP8266WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>

// ============================================
// CONFIGURATION Wi-Fi
// ============================================
#define WIFI_SSID     "votre_ssid"
#define WIFI_PASSWORD "votre_mdp"

// ============================================
// CONFIGURATION MQTT
// ============================================
#define MQTT_BROKER   "broker.emqx.io"
#define MQTT_PORT     1883

// ============================================
// TOPICS MQTT
// ============================================
#define TOPIC_COMMANDE      "voiture/commande"
#define TOPIC_STATUS        "voiture/status"
#define TOPIC_AUTH          "voiture/auth"

// ============================================
// IDENTIFIANTS DU VÉHICULE
// ============================================
#define VEHICLE_ID     "CAR_ID"
#define VEHICLE_PASS  "mot_de_passe"

// ============================================
// BROCHAGES RELAIS (ESP12F Relay-X4)
// ============================================
#define RELAY_CONTACT   5   // GPIO5 (D1) - Relais 1 (CONTACT)
#define RELAY_ESSENCE   4   // GPIO4 (D2) - Relais 2 (ESSENCE)
#define RELAY_START     0   // GPIO0 (D3) - Relais 3 (START)
#define RELAY_HORN      2   // GPIO2 (D4) - Relais 4 (KLAXON)

// Logique des relais (LOW = OFF, HIGH = ON)
#define RELAY_ON   HIGH
#define RELAY_OFF  LOW

// ============================================
// CONSTANTES DE TEMPORISATION
// ============================================
#define CONTACT_TO_ESSENCE_DELAY  3000  // 3s entre contact et essence
#define ESSENCE_TO_START_DELAY    2000  // 2s entre essence et démarrage
#define START_DURATION            1000  // 1s impulsion démarreur
#define HORN_DURATION             500   // 0.5s klaxon
#define START_COOLDOWN            5000  // 5s entre deux démarrages

// ============================================
// OBJETS
// ============================================
WiFiClient espClient;
PubSubClient mqttClient(espClient);

// ============================================
// VARIABLES
// ============================================
bool contactState = false;
bool essenceState = false;
bool startInProgress = false;
bool startLocked = false;
bool isAuthenticated = false;

unsigned long lastStartTime = 0;
unsigned long sequenceStartTime = 0;
unsigned long essenceStartTime = 0;
unsigned long startImpulseStartTime = 0;
unsigned long lastReconnectAttempt = 0;
unsigned long lastStatusPublish = 0;

// ============================================
// GESTION DES RELAIS
// ============================================
void setContact(bool state) {
  if (contactState == state) return;
  digitalWrite(RELAY_CONTACT, state ? RELAY_ON : RELAY_OFF);
  contactState = state;
  Serial.print(state ? "🔵 CONTACT ON" : "🔵 CONTACT OFF");
  Serial.println();
  publishStatus();
}

void setEssence(bool state) {
  if (essenceState == state) return;
  digitalWrite(RELAY_ESSENCE, state ? RELAY_ON : RELAY_OFF);
  essenceState = state;
  Serial.print(state ? "🟢 ESSENCE ON" : "🟢 ESSENCE OFF");
  Serial.println();
  publishStatus();
}

void setStart(bool state) {
  digitalWrite(RELAY_START, state ? RELAY_ON : RELAY_OFF);
  Serial.print(state ? "🟡 START ACTIF" : "🟡 START INACTIF");
  Serial.println();
}

void setHorn(bool state) {
  digitalWrite(RELAY_HORN, state ? RELAY_ON : RELAY_OFF);
  Serial.print(state ? "📢 KLAXON ACTIF" : "📢 KLAXON INACTIF");
  Serial.println();
}

// ============================================
// COMMANDES
// ============================================
void startVehicle() {
  if (!isAuthenticated) {
    Serial.println("⛔ Non authentifié");
    return;
  }
  if (startLocked) {
    Serial.println("⛔ Cooldown actif - Attendez 5 secondes");
    return;
  }
  if (startInProgress) {
    Serial.println("⚠️ Démarrage déjà en cours");
    return;
  }
  if (contactState) {
    Serial.println("⚠️ Moteur déjà en marche");
    return;
  }
  
  Serial.println("🔄 Démarrage automatique lancé...");
  setContact(true);
  sequenceStartTime = millis();
  startInProgress = true;
}

void stopVehicle() {
  if (!isAuthenticated) {
    Serial.println("⛔ Non authentifié");
    return;
  }
  if (startInProgress) setStart(false);
  if (essenceState) setEssence(false);
  if (contactState) setContact(false);
  
  startInProgress = false;
  startLocked = false;
  startImpulseStartTime = 0;
  essenceStartTime = 0;
  sequenceStartTime = 0;
  
  Serial.println("🔴 Véhicule ARRÊTÉ");
}

void actionHorn() {
  if (!isAuthenticated) {
    Serial.println("⛔ Non authentifié");
    return;
  }
  Serial.println("📢 KLAXON !");
  setHorn(true);
  delay(HORN_DURATION);
  setHorn(false);
}

void handleStartSequence() {
  if (!startInProgress) return;
  
  unsigned long now = millis();
  unsigned long elapsed = now - sequenceStartTime;
  
  // Étape 1: Attendre délai après contact
  if (!essenceState && elapsed >= CONTACT_TO_ESSENCE_DELAY && essenceStartTime == 0) {
    Serial.println("⛽ Activation essence...");
    setEssence(true);
    essenceStartTime = now;
  }
  
  // Étape 2: Attendre délai après essence avant démarrage
  if (essenceState && startImpulseStartTime == 0 && essenceStartTime > 0 && 
      (now - essenceStartTime) >= ESSENCE_TO_START_DELAY) {
    Serial.println("🚗 Impulsion démarreur...");
    setStart(true);
    startImpulseStartTime = now;
  }
  
  // Étape 3: Couper démarreur après durée
  if (startImpulseStartTime > 0 && (now - startImpulseStartTime) >= START_DURATION) {
    setStart(false);
    startInProgress = false;
    startLocked = true;
    lastStartTime = now;
    startImpulseStartTime = 0;
    essenceStartTime = 0;
    sequenceStartTime = 0;
    
    Serial.println("🏁 MOTEUR DÉMARRÉ !");
  }
}

void handleCooldown() {
  if (startLocked && (millis() - lastStartTime) >= START_COOLDOWN) {
    startLocked = false;
    Serial.println("🔓 Cooldown terminé - Prêt pour nouveau démarrage");
  }
}

// ============================================
// MQTT - PUBLICATION STATUT
// ============================================
void publishStatus() {
  if (!mqttClient.connected()) return;
  
  StaticJsonDocument<256> doc;
  doc["contact"] = contactState ? "ON" : "OFF";
  doc["essence"] = essenceState ? "ON" : "OFF";
  doc["start_in_progress"] = startInProgress;
  doc["uptime"] = millis() / 1000;
  doc["rssi"] = WiFi.RSSI();
  doc["vehicle_id"] = VEHICLE_ID;
  doc["authenticated"] = isAuthenticated;
  
  String jsonString;
  serializeJson(doc, jsonString);
  
  if (mqttClient.publish(TOPIC_STATUS, jsonString.c_str())) {
    Serial.println("📊 Statut publié");
  }
  
  lastStatusPublish = millis();
}

// ============================================
// MQTT - RÉCEPTION DES MESSAGES
// ============================================
void mqttCallback(char* topic, byte* payload, unsigned int length) {
  String message = "";
  for (unsigned int i = 0; i < length; i++) {
    message += (char)payload[i];
  }
  
  String topicStr = String(topic);
  Serial.print("📨 Message reçu [");
  Serial.print(topicStr);
  Serial.print("]: ");
  Serial.println(message);
  
  // AUTHENTIFICATION
  if (topicStr == TOPIC_AUTH) {
    if (message.startsWith("AUTH|")) {
      String receivedPass = message.substring(5);
      if (receivedPass == VEHICLE_PASS) {
        isAuthenticated = true;
        Serial.println("🔐 Authentification réussie !");
        mqttClient.publish(TOPIC_STATUS, "{\"auth\":\"OK\"}");
      } else {
        isAuthenticated = false;
        Serial.println("❌ Authentification échouée !");
        mqttClient.publish(TOPIC_STATUS, "{\"auth\":\"FAIL\"}");
      }
    }
    return;
  }
  
  // COMMANDES
  if (topicStr == TOPIC_COMMANDE) {
    if (!isAuthenticated) {
      Serial.println("⛔ Non authentifié - Commande ignorée");
      return;
    }
    
    if (message == "CONTACT_ON") setContact(true);
    else if (message == "CONTACT_OFF") setContact(false);
    else if (message == "ESSENCE_ON") setEssence(true);
    else if (message == "ESSENCE_OFF") setEssence(false);
    else if (message == "START") startVehicle();
    else if (message == "STOP") stopVehicle();
    else if (message == "KLAXON") actionHorn();
    else if (message == "STATUS") publishStatus();
  }
}

// ============================================
// CONNEXIONS
// ============================================
void connectWiFi() {
  Serial.print("📡 Connexion Wi-Fi...");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 30) {
    delay(500);
    Serial.print(".");
    attempts++;
  }
  
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println(" ✅");
    Serial.print("   📍 IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println(" ❌");
  }
}

void connectMQTT() {
  Serial.print("🔌 Connexion MQTT...");
  
  String clientId = "ESP8266_" + String(VEHICLE_ID);
  
  if (mqttClient.connect(clientId.c_str())) {
    Serial.println(" ✅");
    mqttClient.subscribe(TOPIC_COMMANDE);
    mqttClient.subscribe(TOPIC_AUTH);
    publishStatus();
    Serial.println("🔐 En attente d'authentification...");
  } else {
    Serial.print(" ❌ (code ");
    Serial.print(mqttClient.state());
    Serial.println(")");
  }
}

// ============================================
// SETUP
// ============================================
void setup() {
  Serial.begin(115200);
  delay(1000);
  
  Serial.println("\n╔════════════════════════════════════════════════════════╗");
  Serial.println("║   🚗 CONTRÔLE VOITURE - ESP8266 + MQTT              ║");
  Serial.println("║   Carte: ESP12F Relay-X4 (4 relais intégrés)        ║");
  Serial.println("╚════════════════════════════════════════════════════════╝\n");
  
  // Initialisation des relais
  pinMode(RELAY_CONTACT, OUTPUT);
  pinMode(RELAY_ESSENCE, OUTPUT);
  pinMode(RELAY_START, OUTPUT);
  pinMode(RELAY_HORN, OUTPUT);
  
  // Tous les relais OFF au démarrage
  digitalWrite(RELAY_CONTACT, RELAY_OFF);
  digitalWrite(RELAY_ESSENCE, RELAY_OFF);
  digitalWrite(RELAY_START, RELAY_OFF);
  digitalWrite(RELAY_HORN, RELAY_OFF);
  
  // Connexions
  connectWiFi();
  mqttClient.setServer(MQTT_BROKER, MQTT_PORT);
  mqttClient.setCallback(mqttCallback);
  connectMQTT();
  
  Serial.println("\n✅ SYSTÈME PRÊT !");
  Serial.print("🔑 Vehicle ID: ");
  Serial.println(VEHICLE_ID);
  Serial.println("🟢 En attente des commandes...\n");
}

// ============================================
// LOOP PRINCIPAL
// ============================================
void loop() {
  // Vérification WiFi
  if (WiFi.status() != WL_CONNECTED) {
    connectWiFi();
    delay(1000);
  }
  
  // Vérification MQTT
  if (!mqttClient.connected()) {
    unsigned long now = millis();
    if (now - lastReconnectAttempt > 5000) {
      lastReconnectAttempt = now;
      connectMQTT();
    }
  } else {
    mqttClient.loop();
  }
  
  // Gestion des séquences
  handleStartSequence();
  handleCooldown();
  
  // Publication périodique du statut
  if (millis() - lastStatusPublish > 30000) {
    publishStatus();
  }
  
  delay(100);
}
